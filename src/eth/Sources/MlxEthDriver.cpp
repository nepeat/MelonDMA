/*
 * MlxEthDriver.cpp: PCI attachment and read-only probe.
 *
 * Start turns on memory decode in PCI configuration space, reads the
 * initialization segment and registers. It writes no device register.
 */
#include <string.h>
#include <time.h>

#include <DriverKit/IOLib.h>
#include <DriverKit/IOUserClient.h>
#include <DriverKit/IOInterruptDispatchSource.h>
#include <PCIDriverKit/PCIDriverKit.h>

#include "MlxDriverKitCompat.h"
#include "MlxRegs.hpp"
#include "MlxEthHca.hpp"
#include "MlxEthRings.hpp"
#include "MlxEthUCIO.h"
#include "MlxP1Encoding.hpp"

#define ETH_LOG(fmt, ...) IOLog("MlxEth: " fmt "\n", ##__VA_ARGS__)

enum {
    kPciVendorMellanox = 0x15b3,
    kPciDeviceBf2Cx6Dx = 0xa2d6,
    kPciCommandMemory  = 0x0002,
    kInitSegmentBytes  = sizeof(struct MlxInitSeg),
    kMaxClients        = 4,
    kVectorsWanted     = 9,
    kVectorIndices     = 32,
    kNoInterrupt       = 0xffffffff,
    kStopTimeoutMs     = 5000,
};

class MlxEthUserClient;
class MlxEthInterface;

struct MlxEthDriver_IVars {
    IOPCIDevice      *pci;
    uint8_t           barIndex;
    uint64_t          barSize;
    uint16_t          commandAtStart, deviceControlAtStart;
    uint8_t           pcieCap, msixCap;
    uint64_t          generation;
    IOLock           *lock;       /* device access and the client list */
    IOLock           *hcaLock;    /* bring-up, teardown and firmware commands */
    MlxEthHca        *hca;
    MlxEthRings      *rings;      /* set and cleared under hcaLock with no interface */
    MlxEthInterface  *interface;  /* under lock */
    uint32_t          interruptIndex;
    bool              interruptsConfigured;
    bool              stopping;
    MlxEthUserClient *clients[kMaxClients];
};

#include "MlxEthDriver.h"
#include "MlxEthUserClient.h"
#include "MlxEthInterface.h"

bool
MlxEthDriver::init()
{
    if (!super::init()) return false;
    ivars = IONewZero(MlxEthDriver_IVars, 1);
    if (!ivars) return false;
    ivars->lock = IOLockAlloc();
    ivars->hcaLock = IOLockAlloc();
    ivars->hca = new MlxEthHca();
    ivars->interruptIndex = kNoInterrupt;
    return ivars->lock && ivars->hcaLock && ivars->hca;
}

void
MlxEthDriver::free()
{
    if (ivars) {
        delete ivars->hca;
        if (ivars->hcaLock) IOLockFree(ivars->hcaLock);
        if (ivars->lock) IOLockFree(ivars->lock);
        IODelete(ivars, MlxEthDriver_IVars, 1);
    }
    super::free();
}

/* The list is bounded because a function in reset reads back all ones. */
static uint8_t
findCapability(IOPCIDevice *pci, uint8_t id)
{
    uint8_t ptr = 0;
    pci->ConfigurationRead8(0x34, &ptr);
    for (int i = 0; i < 48 && ptr >= 0x40 && ptr != 0xff; i++) {
        uint16_t header = 0xffff;
        pci->ConfigurationRead16(ptr, &header);
        if (header == 0xffff) return 0;
        if ((header & 0xff) == id) return ptr;
        ptr = (uint8_t)(header >> 8);
    }
    return 0;
}

kern_return_t
IMPL(MlxEthDriver, Start)
{
    kern_return_t kr = Start(provider, SUPERDISPATCH);
    if (kr != kIOReturnSuccess) return kr;

    IOPCIDevice *pci = OSDynamicCast(IOPCIDevice, provider);
    if (!pci) { (void)Stop(provider, SUPERDISPATCH); return kIOReturnNoDevice; }
    kr = pci->Open(this, 0);
    if (kr != kIOReturnSuccess) {
        ETH_LOG("PCI open failed: 0x%x", kr);
        (void)Stop(provider, SUPERDISPATCH);
        return kr;
    }

    uint32_t id = 0;
    uint8_t barType = 0;
    pci->ConfigurationRead32(0x00, &id);
    kr = pci->GetBARInfo(0, &ivars->barIndex, &ivars->barSize, &barType);
    if (kr != kIOReturnSuccess || (id & 0xffff) != kPciVendorMellanox ||
        (id >> 16) != kPciDeviceBf2Cx6Dx || ivars->barSize < kInitSegmentBytes) {
        ETH_LOG("refusing device %08x: BAR0 status 0x%x size 0x%llx", id, kr, ivars->barSize);
        pci->Close(this, 0);
        (void)Stop(provider, SUPERDISPATCH);
        return kIOReturnNoDevice;
    }

    pci->ConfigurationRead16(0x04, &ivars->commandAtStart);
    if (!(ivars->commandAtStart & kPciCommandMemory))
        pci->ConfigurationWrite16(0x04, ivars->commandAtStart | kPciCommandMemory);
    ivars->pcieCap = findCapability(pci, 0x10);
    ivars->msixCap = findCapability(pci, 0x11);
    if (ivars->pcieCap) pci->ConfigurationRead16(ivars->pcieCap + 0x08, &ivars->deviceControlAtStart);
    ivars->generation = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    ivars->pci = pci;
    ivars->hca->Attach(pci, ivars->barIndex);

    struct mlxeth_probe p;
    kr = Probe(&p);
    ETH_LOG("function %u: probe 0x%x fw %u.%u.%04u cmdif %u cmdq 0x%08x init 0x%08x health 0x%08x",
            p.function, kr, p.fw_rev & 0xffff, p.fw_rev >> 16, p.cmdif_fw_sub & 0xffff,
            p.cmdif_fw_sub >> 16, p.cmdq_addr_l_sz, p.initializing, p.health_synd);
    return RegisterService();
}

kern_return_t
IMPL(MlxEthDriver, Stop)
{
    MlxEthUserClient *clients[kMaxClients];
    IOLockLock(ivars->lock);
    ivars->stopping = true;
    memcpy(clients, ivars->clients, sizeof(clients));
    memset(ivars->clients, 0, sizeof(ivars->clients));
    IOLockUnlock(ivars->lock);
    for (unsigned i = 0; i < kMaxClients; i++)
        if (clients[i]) { clients[i]->Detach(); clients[i]->release(); }

    /* Close turns off memory decode and bus mastering, so firmware has to give
     * its pages back first. */
    (void)HcaDown();

    IOLockLock(ivars->lock);
    IOPCIDevice *pci = ivars->pci;
    ivars->pci = NULL;
    IOLockUnlock(ivars->lock);
    if (pci) pci->Close(this, 0);
    ETH_LOG("stopped");
    return Stop(provider, SUPERDISPATCH);
}

kern_return_t
MlxEthDriver::NewUserClient_Impl(uint32_t type, IOUserClient **userClient)
{
    if (!userClient) return kIOReturnBadArgument;
    *userClient = NULL;
    if (type != 0) return kIOReturnUnsupported;
    IOService *service = NULL;
    kern_return_t kr = Create(this, "MlxEthUserClientProperties", &service);
    if (kr != kIOReturnSuccess || !service) return kr ? kr : kIOReturnError;
    MlxEthUserClient *client = OSDynamicCast(MlxEthUserClient, service);
    if (!client) { service->release(); return kIOReturnError; }

    bool placed = false;
    IOLockLock(ivars->lock);
    for (unsigned i = 0; i < kMaxClients && !ivars->stopping && !placed; i++)
        if (!ivars->clients[i]) { ivars->clients[i] = client; client->retain(); placed = true; }
    IOLockUnlock(ivars->lock);
    if (!placed) { service->release(); return kIOReturnNoResources; }
    *userClient = client;
    return kIOReturnSuccess;
}

void
MlxEthDriver::ClientGone(MlxEthUserClient *client)
{
    bool found = false;
    IOLockLock(ivars->lock);
    for (unsigned i = 0; i < kMaxClients; i++)
        if (ivars->clients[i] == client) { ivars->clients[i] = NULL; found = true; }
    IOLockUnlock(ivars->lock);
    if (found) client->release();
}

uint64_t
MlxEthDriver::Generation()
{
    return ivars->generation;
}

kern_return_t
MlxEthDriver::Detach()
{
    ETH_LOG("detach requested");
    return Terminate(0);
}

/* Vectors are allocated once per device and before firmware starts, because
 * firmware looks at the MSI-X enable bit when it initializes. */
static void
configureInterrupts(MlxEthDriver_IVars *ivars)
{
    if (ivars->interruptsConfigured) return;
    ivars->interruptsConfigured = true;
    kern_return_t kr = ivars->pci->ConfigureInterrupts(kIOInterruptTypePCIMessagedX, 1, kVectorsWanted, 0);
    for (uint32_t i = 0; i < kVectorIndices; i++) {
        uint64_t type = 0;
        if (IOInterruptDispatchSource::GetInterruptType(ivars->pci, i, &type) == kIOReturnSuccess &&
            type & kIOInterruptTypePCIMessagedX) {
            ivars->interruptIndex = i;
            break;
        }
    }
    ETH_LOG("MSI-X: 0x%x, first index %d", kr, (int)ivars->interruptIndex);
}

static kern_return_t
hcaUpLocked(MlxEthDriver_IVars *ivars)
{
    if (ivars->stopping || !ivars->pci) return kIOReturnNotAttached;
    configureInterrupts(ivars);
    return ivars->hca->Up();
}

kern_return_t
MlxEthDriver::HcaUp()
{
    IOLockLock(ivars->hcaLock);
    kern_return_t kr = hcaUpLocked(ivars);
    IOLockUnlock(ivars->hcaLock);
    return kr;
}

/* Takes the interface down and waits for its last handler. */
static kern_return_t
stopInterface(MlxEthDriver_IVars *ivars)
{
    IOLockLock(ivars->lock);
    MlxEthInterface *interface = ivars->interface;
    if (interface) interface->retain();
    IOLockUnlock(ivars->lock);
    if (!interface) return kIOReturnSuccess;
    kern_return_t kr = interface->Terminate(0);
    interface->release();
    for (uint32_t waited = 0; waited < kStopTimeoutMs; waited += 10) {
        IOLockLock(ivars->lock);
        const bool gone = !ivars->interface;
        IOLockUnlock(ivars->lock);
        if (gone) return kIOReturnSuccess;
        IOSleep(10);
    }
    ETH_LOG("the interface did not stop: terminate 0x%x", kr);
    return kIOReturnTimeout;
}

/* macOS sets the card's largest read to 512 bytes. Only that field is written,
 * and a function reset puts the macOS value back. */
static void
setLargeReads(MlxEthDriver_IVars *ivars, bool large)
{
    enum { kReadRequestField = 0x7000, kReadRequest4096 = 0x5000 };
    if (!ivars->pcieCap || !ivars->pci) return;
    uint16_t control = 0xffff;
    ivars->pci->ConfigurationRead16(ivars->pcieCap + 0x08, &control);
    if (control == 0xffff) return;
    const uint16_t field = large ? kReadRequest4096 : ivars->deviceControlAtStart & kReadRequestField;
    ivars->pci->ConfigurationWrite16(ivars->pcieCap + 0x08, (uint16_t)((control & ~kReadRequestField) | field));
}

/* Frees the queues. If firmware refuses a destroy, TEARDOWN_HCA has to run
 * before their memory can go. */
static kern_return_t
destroyRings(MlxEthDriver_IVars *ivars)
{
    if (!ivars->rings) return kIOReturnSuccess;
    const bool clean = ivars->rings->Destroy();
    kern_return_t kr = clean ? kIOReturnSuccess : ivars->hca->Down();
    ivars->rings->FreeMemory();
    delete ivars->rings;
    ivars->rings = NULL;
    ETH_LOG("rings destroyed%s", clean ? "" : " by HCA teardown");
    return clean ? kr : kIOReturnIOError;
}

kern_return_t
MlxEthDriver::HcaDown()
{
    IOLockLock(ivars->hcaLock);
    kern_return_t kr = stopInterface(ivars);
    /* A data path that may still run must not lose its queues. Turning bus
     * mastering off leaves the device harmless instead. */
    if (kr != kIOReturnSuccess) ivars->hca->Host().EnterDmaQuarantine(0x4e455455u); /* 'NETU' */
    else kr = destroyRings(ivars);
    kern_return_t down = ivars->hca->Down();
    setLargeReads(ivars, false);
    IOLockUnlock(ivars->hcaLock);
    return kr != kIOReturnSuccess ? kr : down;
}

kern_return_t
MlxEthDriver::NetUp(uint32_t offloadsOff)
{
    IOLockLock(ivars->hcaLock);
    kern_return_t kr = ivars->rings ? kIOReturnSuccess : hcaUpLocked(ivars);
    if (kr == kIOReturnSuccess && ivars->interruptIndex == kNoInterrupt) kr = kIOReturnNoInterrupt;
    if (kr == kIOReturnSuccess && !ivars->rings) {
        setLargeReads(ivars, !(offloadsOff & MLXETH_LARGE_READS));
        ivars->rings = new MlxEthRings();
        kr = ivars->rings ? ivars->rings->Create(ivars->hca, ivars->pci, ivars->barIndex, 0, offloadsOff) : kIOReturnNoMemory;
        if (kr == kIOReturnSuccess) {
            IOService *service = NULL;
            kr = Create(this, "MlxEthInterfaceProperties", &service);
            ETH_LOG("interface create: 0x%x", kr);
            if (service) service->release();
            IOLockLock(ivars->lock);
            const bool started = ivars->interface != NULL;
            IOLockUnlock(ivars->lock);
            if (kr == kIOReturnSuccess && !started) kr = kIOReturnNotReady;
        }
        if (kr != kIOReturnSuccess && stopInterface(ivars) == kIOReturnSuccess) (void)destroyRings(ivars);
    }
    IOLockUnlock(ivars->hcaLock);
    return kr;
}

kern_return_t
MlxEthDriver::NetDown()
{
    IOLockLock(ivars->hcaLock);
    kern_return_t kr = stopInterface(ivars);
    if (kr == kIOReturnSuccess) kr = destroyRings(ivars);
    IOLockUnlock(ivars->hcaLock);
    return kr;
}

void
MlxEthDriver::GetNet(struct mlxeth_net *out)
{
    IOLockLock(ivars->hcaLock);
    IOLockLock(ivars->lock);
    MlxEthInterface *interface = ivars->interface;
    if (interface) interface->retain();
    IOLockUnlock(ivars->lock);
    if (interface) { interface->GetNet(out); interface->release(); }
    if (ivars->rings) {
        uint8_t link = 0;
        out->counters = ivars->rings->counters;
        (void)ivars->hca->QueryVport(&link, &out->counters);
    }
    IOLockUnlock(ivars->hcaLock);
}

/* NetUp holds hcaLock while the interface starts, so these take no lock. */
bool
MlxEthDriver::GetNetResources(IOPCIDevice **pci, MlxEthRings **rings, uint32_t *interruptIndex, uint8_t *mac)
{
    if (!ivars->rings || !ivars->pci) return false;
    *pci = ivars->pci;
    *rings = ivars->rings;
    *interruptIndex = ivars->interruptIndex;
    memcpy(mac, ivars->hca->Info().mac, 6);
    return true;
}

kern_return_t
MlxEthDriver::QueryLink(uint8_t *link)
{
    return ivars->hca->QueryVport(link, NULL);
}

void
MlxEthDriver::InterfaceStarted(MlxEthInterface *interface)
{
    IOLockLock(ivars->lock);
    interface->retain();
    ivars->interface = interface;
    IOLockUnlock(ivars->lock);
}

void
MlxEthDriver::InterfaceStopped(MlxEthInterface *interface)
{
    IOLockLock(ivars->lock);
    const bool found = ivars->interface == interface;
    if (found) ivars->interface = NULL;
    IOLockUnlock(ivars->lock);
    if (found) interface->release();
}

void
MlxEthDriver::GetHca(struct mlxeth_hca *out)
{
    IOLockLock(ivars->hcaLock);
    ivars->hca->GetInfo(out);
    IOLockUnlock(ivars->hcaLock);
}

void
MlxEthDriver::GetCap(const struct mlxeth_cap_req *req, struct mlxeth_cap *out)
{
    if (req->type > 0x7f || req->mode > 1 || req->offset % MLXETH_CAP_WINDOW ||
        req->offset >= MLX_P1_HCA_CAP_BYTES) {
        out->status = (uint32_t)kIOReturnBadArgument;
        return;
    }
    uint8_t *cap = (uint8_t *)IOMallocZero(MLX_P1_HCA_CAP_BYTES);
    if (!cap) { out->status = (uint32_t)kIOReturnNoMemory; return; }
    IOLockLock(ivars->hcaLock);
    kern_return_t kr = ivars->hca->IsUp() ? ivars->hca->QueryCap(req->type, req->mode, cap)
                                          : kIOReturnNotReady;
    IOLockUnlock(ivars->hcaLock);
    out->status = (uint32_t)kr;
    memcpy(out->data, cap + req->offset, MLXETH_CAP_WINDOW);
    IOFree(cap, MLX_P1_HCA_CAP_BYTES);
}

static uint64_t
readTimer(IOPCIDevice *pci, uint8_t bar)
{
    uint32_t hi = 0, lo = 0, again = 0;
    for (int i = 0; i < 4; i++) {
        hi = mlxMMIORead32BE(pci, bar, offsetof(struct MlxInitSeg, internal_timer_h));
        lo = mlxMMIORead32BE(pci, bar, offsetof(struct MlxInitSeg, internal_timer_l));
        again = mlxMMIORead32BE(pci, bar, offsetof(struct MlxInitSeg, internal_timer_h));
        if (hi == again) break;
    }
    return ((uint64_t)hi << 32) | lo;
}

kern_return_t
MlxEthDriver::Probe(struct mlxeth_probe *out)
{
    memset(out, 0, sizeof(*out));
    out->abi = MLXETH_ABI;
    out->generation = ivars->generation;
    IOLockLock(ivars->lock);
    IOPCIDevice *pci = ivars->pci;
    if (!pci) { IOLockUnlock(ivars->lock); return kIOReturnNotAttached; }

    uint32_t id = 0, sub = 0, rev = 0;
    pci->ConfigurationRead32(0x00, &id);
    pci->ConfigurationRead32(0x2c, &sub);
    pci->ConfigurationRead32(0x08, &rev);
    out->vendor_id = (uint16_t)id;
    out->device_id = (uint16_t)(id >> 16);
    out->subsystem_vendor_id = (uint16_t)sub;
    out->subsystem_id = (uint16_t)(sub >> 16);
    out->revision_id = (uint8_t)rev;
    (void)pci->GetBusDeviceFunction(&out->bus, &out->device, &out->function);
    out->pci_command_at_start = ivars->commandAtStart;
    pci->ConfigurationRead16(0x04, &out->pci_command);
    if (ivars->pcieCap) {
        pci->ConfigurationRead16(ivars->pcieCap + 0x08, &out->device_control);
        pci->ConfigurationRead16(ivars->pcieCap + 0x12, &out->link_status);
    }
    if (ivars->msixCap) pci->ConfigurationRead16(ivars->msixCap + 0x02, &out->msix_control);
    out->bar_size = ivars->barSize;

    const uint8_t bar = ivars->barIndex;
#define SEG(field) mlxMMIORead32BE(pci, bar, offsetof(struct MlxInitSeg, field))
    out->fw_rev = SEG(fw_rev);
    out->cmdif_fw_sub = SEG(cmdif_rev_fw_sub);
    out->cmdq_addr_h = SEG(cmdq_addr_h);
    out->cmdq_addr_l_sz = SEG(cmdq_addr_l_sz);
    out->initializing = SEG(initializing);
    for (unsigned i = 0; i < 6; i++)
        out->assert_var[i] = mlxMMIORead32BE(pci, bar,
            offsetof(struct MlxInitSeg, health.assert_var) + i * 4);
    out->assert_exit_ptr = SEG(health.assert_exit_ptr);
    out->assert_callra = SEG(health.assert_callra);
    out->health_time = SEG(health.time);
    out->health_fw_ver = SEG(health.fw_ver);
    out->health_hw_id = SEG(health.hw_id);
    out->health_severity = SEG(health.rfr_severity);
    out->health_synd = SEG(health.irisc_index);
    out->cmd_exec_to = SEG(cmd_exec_to);
    out->cmd_q_init_to = SEG(cmd_q_init_to);
    out->health_counter = SEG(health_counter);
#undef SEG
    out->timer0 = readTimer(pci, bar);
    uint64_t t0 = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    IOSleep(20);
    out->timer1 = readTimer(pci, bar);
    out->timer_host_ns = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t0;
    IOLockUnlock(ivars->lock);
    return out->fw_rev == 0xffffffffu || out->fw_rev == 0 ? kIOReturnNotReady : kIOReturnSuccess;
}
