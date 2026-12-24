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
#include <PCIDriverKit/IOPCIDevice.h>

#include "MlxDriverKitCompat.h"
#include "MlxRegs.hpp"
#include "MlxEthHca.hpp"
#include "MlxEthUCIO.h"
#include "MlxP1Encoding.hpp"

#define ETH_LOG(fmt, ...) IOLog("MlxEth: " fmt "\n", ##__VA_ARGS__)

enum {
    kPciVendorMellanox = 0x15b3,
    kPciDeviceBf2Cx6Dx = 0xa2d6,
    kPciCommandMemory  = 0x0002,
    kInitSegmentBytes  = sizeof(struct MlxInitSeg),
    kMaxClients        = 4,
};

class MlxEthUserClient;

struct MlxEthDriver_IVars {
    IOPCIDevice      *pci;
    uint8_t           barIndex;
    uint64_t          barSize;
    uint16_t          commandAtStart;
    uint8_t           pcieCap, msixCap;
    uint64_t          generation;
    IOLock           *lock;       /* device access and the client list */
    IOLock           *hcaLock;    /* bring-up, teardown and firmware commands */
    MlxEthHca        *hca;
    bool              stopping;
    MlxEthUserClient *clients[kMaxClients];
};

#include "MlxEthDriver.h"
#include "MlxEthUserClient.h"

bool
MlxEthDriver::init()
{
    if (!super::init()) return false;
    ivars = IONewZero(MlxEthDriver_IVars, 1);
    if (!ivars) return false;
    ivars->lock = IOLockAlloc();
    ivars->hcaLock = IOLockAlloc();
    ivars->hca = new MlxEthHca();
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
    IOLockLock(ivars->hcaLock);
    (void)ivars->hca->Down();
    IOLockUnlock(ivars->hcaLock);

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

kern_return_t
MlxEthDriver::HcaUp()
{
    IOLockLock(ivars->hcaLock);
    kern_return_t kr = ivars->stopping ? kIOReturnNotAttached : ivars->hca->Up();
    IOLockUnlock(ivars->hcaLock);
    return kr;
}

kern_return_t
MlxEthDriver::HcaDown()
{
    IOLockLock(ivars->hcaLock);
    kern_return_t kr = ivars->hca->Down();
    IOLockUnlock(ivars->hcaLock);
    return kr;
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
