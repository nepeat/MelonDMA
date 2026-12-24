/*
 * MlxEthInterface.cpp: moves packets between macOS and MlxEthRings.
 *
 * The data path runs on one serial queue, so the rings need no lock. Sent
 * packets are copied into the send ring and handed back at once; received
 * frames are copied into packets macOS has queued.
 */
#include <string.h>

#include <DriverKit/IOLib.h>
#include <DriverKit/IODispatchQueue.h>
#include <DriverKit/OSAction.h>
#include <PCIDriverKit/IOPCIDevice.h>
#include <NetworkingDriverKit/NetworkingDriverKit.h>

#include "MlxEthRings.hpp"
#include "MlxEthUCIO.h"

#define ETH_LOG(fmt, ...) IOLog("MlxEth: " fmt "\n", ##__VA_ARGS__)

/* IFNET_CSUM_TCPIPV6 and IFNET_CSUM_UDPIPV6, which NetworkingDriverKit has no names for. */
enum { kAssistChecksumTcp6 = 0x20, kAssistChecksumUdp6 = 0x40 };

/* Large sends stay a little under a 64 KiB buffer, to leave room for headers. */
enum { kPoolPackets = 4096, kLargePoolPackets = 1024, kLargestSend = MlxEthRings::kMaxSendBytes - 256, kQueueDepth = 1024, kBatch = 64, kMtu = 1500, kReceiveBudget = 256,
       kMedia = kIOUserNetworkMediaEthernetAuto | kIOUserNetworkMediaOptionFullDuplex };

static const uint32_t kTransportChecksums = kIOUserNetworkPacketTxCsumTCPIPV4 | kIOUserNetworkPacketTxCsumUDPIPV4 |
                                            kIOUserNetworkPacketTxCsumTCPIPV6 | kIOUserNetworkPacketTxCsumUDPIPV6;

class MlxEthDriver;

struct MlxEthInterface_IVars {
    MlxEthDriver                   *driver;
    MlxEthRings                    *rings;      /* data queue only; NULL once stopping */
    IODispatchQueue                *data;
    IOInterruptDispatchSource      *interrupt;
    OSAction                       *interruptAction, *txAction;
    IOUserNetworkPacketBufferPool  *txPool, *rxPool;
    IOUserNetworkTxSubmissionQueue *txSubmit;
    IOUserNetworkTxCompletionQueue *txComplete;
    IOUserNetworkRxSubmissionQueue *rxSubmit;
    IOUserNetworkRxCompletionQueue *rxComplete;
    IODataQueueDispatchSource      *txSource;
    IOUserNetworkPacket            *rxBatch[kBatch];
    uint32_t                        rxCount;
    uint32_t                        interruptIndex;
    uint8_t                         link;
    bool                            enabled;
    uint32_t                        txBufferBytes;
    bool                            checksum, tso;
    bool                            loggedTx, loggedRx;
};

#include "MlxEthDriver.h"
#include "MlxEthInterface.h"

bool
MlxEthInterface::init()
{
    if (!super::init()) return false;
    ivars = IONewZero(MlxEthInterface_IVars, 1);
    return ivars != NULL;
}

void
MlxEthInterface::free()
{
    if (ivars) {
        OSSafeReleaseNULL(ivars->txSource);
        OSSafeReleaseNULL(ivars->txAction);
        OSSafeReleaseNULL(ivars->interruptAction);
        OSSafeReleaseNULL(ivars->interrupt);
        OSSafeReleaseNULL(ivars->txSubmit);
        OSSafeReleaseNULL(ivars->txComplete);
        OSSafeReleaseNULL(ivars->rxSubmit);
        OSSafeReleaseNULL(ivars->rxComplete);
        OSSafeReleaseNULL(ivars->txPool);
        OSSafeReleaseNULL(ivars->rxPool);
        OSSafeReleaseNULL(ivars->data);
        IODelete(ivars, MlxEthInterface_IVars, 1);
    }
    super::free();
}

kern_return_t
IMPL(MlxEthInterface, Start)
{
    kern_return_t kr = Start(provider, SUPERDISPATCH);
    if (kr != kIOReturnSuccess) { ETH_LOG("interface: super start 0x%x", kr); return kr; }
    const char *step = "driver";
    IOUserNetworkPacketQueue *queues[4];
    IOUserNetworkPacketBufferPoolOptions options = {};
    ether_addr_t mac;
    IOPCIDevice *pci = NULL;
    MlxEthRings *rings = NULL;
    const uint32_t media = kMedia;

    ivars->driver = OSDynamicCast(MlxEthDriver, provider);
    if (!ivars->driver || !ivars->driver->GetNetResources(&pci, &rings, &ivars->interruptIndex, mac.octet)) {
        kr = kIOReturnNotReady;
        goto fail;
    }
    ivars->checksum = rings->Offloads() & MLXETH_OFFLOAD_CHECKSUM;
    ivars->tso = rings->Offloads() & MLXETH_OFFLOAD_TSO;
    ivars->txBufferBytes = ivars->tso ? MlxEthRings::kMaxSendBytes : MlxEthRings::kBufferBytes;

#define STEP(name, call) do { step = name; kr = (call); if (kr != kIOReturnSuccess) goto fail; } while (0)
    STEP("queue", IODispatchQueue::Create("EthData", 0, 0, &ivars->data));
    STEP("set queue", SetDispatchQueue("EthData", ivars->data));

    options.packetCount = kPoolPackets;
    options.bufferCount = kPoolPackets;
    options.bufferSize = MlxEthRings::kBufferBytes;
    options.maxBuffersPerPacket = 1;
    options.poolFlags = PoolFlagMapToDext;
    options.dmaSpecification.maxAddressBits = 64;
    STEP("receive pool", IOUserNetworkPacketBufferPool::CreateWithOptions(this, "MlxEthRx", &options, &ivars->rxPool));
    if (ivars->tso) options.packetCount = options.bufferCount = kLargePoolPackets;
    options.bufferSize = ivars->txBufferBytes;
    STEP("send pool", IOUserNetworkPacketBufferPool::CreateWithOptions(this, "MlxEthTx", &options, &ivars->txPool));
    STEP("tx submission", IOUserNetworkTxSubmissionQueue::Create(ivars->txPool, this, kQueueDepth, 0, ivars->data, &ivars->txSubmit));
    STEP("tx completion", IOUserNetworkTxCompletionQueue::Create(ivars->txPool, this, kQueueDepth, 0, ivars->data, &ivars->txComplete));
    STEP("rx submission", IOUserNetworkRxSubmissionQueue::Create(ivars->rxPool, this, kQueueDepth, 0, ivars->data, &ivars->rxSubmit));
    STEP("rx completion", IOUserNetworkRxCompletionQueue::Create(ivars->rxPool, this, kQueueDepth, 0, ivars->data, &ivars->rxComplete));

    STEP("tx source", ivars->txSubmit->CopyDataQueue(&ivars->txSource));
    STEP("tx action", CreateActionTxAvailable(0, &ivars->txAction));
    STEP("tx handler", ivars->txSource->SetDataAvailableHandler(ivars->txAction));

    STEP("interrupt source", IOInterruptDispatchSource::Create(pci, ivars->interruptIndex, ivars->data, &ivars->interrupt));
    STEP("interrupt action", CreateActionInterruptOccurred(0, &ivars->interruptAction));
    STEP("interrupt handler", ivars->interrupt->SetHandler(ivars->interruptAction));

    queues[0] = ivars->txSubmit;
    queues[1] = ivars->txComplete;
    queues[2] = ivars->rxSubmit;
    queues[3] = ivars->rxComplete;
    STEP("media", ReportAvailableMediaTypes(&media, 1));
    STEP("register interface", registerEthernetInterface(mac, queues, 4, ivars->txPool, ivars->rxPool));
    STEP("register service", RegisterService());

    ivars->rings = rings;
    STEP("enable interrupt", ivars->interrupt->SetEnable(true));
    ivars->data->DispatchAsync(^{ ReportLink(); Service(); });
#undef STEP
    ivars->driver->InterfaceStarted(this);
    ETH_LOG("interface started");
    return kIOReturnSuccess;

fail:
    ETH_LOG("interface: %s failed: 0x%x", step, kr);
    ivars->rings = NULL;
    (void)Stop(provider, SUPERDISPATCH);
    return kr;
}

kern_return_t
IMPL(MlxEthInterface, Stop)
{
    __atomic_store_n(&ivars->enabled, false, __ATOMIC_RELEASE);
    if (ivars->data) ivars->data->DispatchSync(^{ ivars->rings = NULL; });
    MlxEthDriver *driver = ivars->driver;
    if (!ivars->interrupt) {
        kern_return_t kr = Stop(provider, SUPERDISPATCH);
        if (driver) driver->InterfaceStopped(this);
        return kr;
    }
    /* Cancelling is asynchronous: finish once no handler can run again. */
    retain();
    provider->retain();
    kern_return_t kr = ivars->interrupt->Cancel(^{
        (void)Stop(provider, SUPERDISPATCH);
        ETH_LOG("interface stopped");
        driver->InterfaceStopped(this);
        provider->release();
        release();
    });
    if (kr != kIOReturnSuccess) {
        ETH_LOG("interrupt cancel failed: 0x%x", kr);
        (void)Stop(provider, SUPERDISPATCH);
        driver->InterfaceStopped(this);
        provider->release();
        release();
    }
    return kIOReturnSuccess;
}

/* ---- data queue ---- */

void
MlxEthInterface::DrainTx()
{
    MlxEthRings *rings = ivars->rings;
    if (!rings || !__atomic_load_n(&ivars->enabled, __ATOMIC_ACQUIRE)) return;
    IOUserNetworkPacket *packets[kBatch];
    for (;;) {
        const uint32_t space = rings->TxSpace();
        if (!space) { rings->counters.tx_full++; break; }
        const uint32_t count = ivars->txSubmit->DequeuePackets(packets, space < kBatch ? space : kBatch);
        if (!count) break;
        for (uint32_t i = 0; i < count; i++) {
            const uint64_t address = packets[i]->getDataVirtualAddress();
            const uint32_t offset = (uint32_t)packets[i]->getDataOff();
            const uint32_t length = packets[i]->getDataLength();
            const uint32_t flags = ivars->checksum ? packets[i]->getTxCsumFlags() : 0;
            const uint32_t checksums = flags & kTransportChecksums ? MlxEthRings::kChecksumTransport :
                                       flags & kIOUserNetworkPacketTxCsumIPHdr ? MlxEthRings::kChecksumIp : 0;
            uint16_t mss = 0;
            IOUserNetworkPacketTSOFlags tsoFlags = 0;
            if (ivars->tso && (packets[i]->getTSOInfo(&mss, &tsoFlags) != kIOReturnSuccess || !tsoFlags)) mss = 0;
            if (!ivars->loggedTx && mss) {
                ivars->loggedTx = true;
                ETH_LOG("first large send: flags 0x%x 0x%x mss %u offset %u length %u", flags, tsoFlags, mss, offset, length);
            }
            const bool sent = address && offset + length <= ivars->txBufferBytes &&
                              rings->TxPost((const uint8_t *)(uintptr_t)address + offset, length, checksums, mss);
            if (!sent) rings->counters.tx_dropped++;
            packets[i]->setCompletionStatus(sent ? kIOReturnSuccess : kIOReturnIOError);
        }
        rings->TxKick();
        (void)ivars->txComplete->EnqueuePackets(packets, count);
    }
}

static void
flushReceived(MlxEthInterface_IVars *ivars)
{
    if (!ivars->rxCount) return;
    const uint32_t accepted = ivars->rxComplete->EnqueuePackets(ivars->rxBatch, ivars->rxCount);
    if (!ivars->loggedRx) {
        ivars->loggedRx = true;
        ETH_LOG("first receive: %u of %u packets accepted", accepted, ivars->rxCount);
    }
    ivars->rxCount = 0;
}

static void
received(void *context, const uint8_t *frame, uint32_t length, bool checksumValid)
{
    MlxEthInterface_IVars *ivars = (MlxEthInterface_IVars *)context;
    if (!__atomic_load_n(&ivars->enabled, __ATOMIC_ACQUIRE)) return;
    IOUserNetworkPacket *packet = NULL;
    if (ivars->rxSubmit->DequeuePacket(&packet) != kIOReturnSuccess || !packet) {
        ivars->rings->counters.rx_no_buffer++;
        return;
    }
    const uint64_t address = packet->getDataVirtualAddress();
    if (address) memcpy((void *)(uintptr_t)address, frame, length);
    (void)packet->setDataOffAndLen(0, address ? length : 0);
    (void)packet->setLinkHeaderLength(sizeof(struct ether_header));
    if (checksumValid && ivars->checksum)
        (void)packet->setRxChecksumInfo(kIOUserNetworkPacketRxCsumIPChecked | kIOUserNetworkPacketRxCsumIPValid |
                                        kIOUserNetworkPacketRxCsumDataValid | kIOUserNetworkPacketRxCsumPseudoHdr, 0xffff);
    ivars->rxBatch[ivars->rxCount++] = packet;
    if (ivars->rxCount == kBatch) flushReceived(ivars);
}

void
MlxEthInterface::Service()
{
    MlxEthRings *rings = ivars->rings;
    if (!rings) return;
    bool linkChanged = false;
    for (int pass = 0; pass < 8; pass++) {
        uint32_t work = rings->PollEvents(&linkChanged);
        work += rings->PollTx();
        work += rings->PollRx(kReceiveBudget, received, ivars);
        flushReceived(ivars);
        if (!work) break;
    }
    DrainTx();
    rings->Arm();
    if (linkChanged) ReportLink();
}

void
MlxEthInterface::ReportLink()
{
    if (!ivars->rings) return;
    uint8_t link = 0;
    if (ivars->driver->QueryLink(&link) != kIOReturnSuccess) return;
    ivars->link = link;
    kern_return_t kr = reportLinkStatus(link ? kIOUserNetworkLinkStatusActive : kIOUserNetworkLinkStatusInactive, kMedia);
    ETH_LOG("link %s: 0x%x", link ? "up" : "down", kr);
}

void
IMPL(MlxEthInterface, TxAvailable)
{
    DrainTx();
}

void
IMPL(MlxEthInterface, InterruptOccurred)
{
    if (ivars->rings) ivars->rings->counters.interrupts++;
    Service();
}

/* ---- control ---- */

kern_return_t
IMPL(MlxEthInterface, SetInterfaceEnable)
{
    kern_return_t kr = kIOReturnSuccess;
    if (!isEnable) __atomic_store_n(&ivars->enabled, false, __ATOMIC_RELEASE);
    IOUserNetworkPacketQueue *queues[4] = { ivars->txSubmit, ivars->txComplete, ivars->rxSubmit, ivars->rxComplete };
    for (IOUserNetworkPacketQueue *queue : queues) {
        kern_return_t one = queue->SetEnable(isEnable);
        if (one != kIOReturnSuccess) kr = one;
    }
    if (isEnable) {
        __atomic_store_n(&ivars->enabled, true, __ATOMIC_RELEASE);
        ivars->data->DispatchAsync(^{ ReportLink(); DrainTx(); });
    }
    ETH_LOG("interface %s: 0x%x", isEnable ? "enabled" : "disabled", kr);
    return kr;
}

/* The steering table already delivers every frame that reaches this function. */
kern_return_t
IMPL(MlxEthInterface, SetPromiscuousModeEnable) { return kIOReturnSuccess; }

kern_return_t
IMPL(MlxEthInterface, SetMulticastAddresses) { return kIOReturnSuccess; }

kern_return_t
IMPL(MlxEthInterface, SetAllMulticastModeEnable) { return kIOReturnSuccess; }

kern_return_t
IMPL(MlxEthInterface, SelectMediaType) { return kIOReturnSuccess; }

kern_return_t
IMPL(MlxEthInterface, SetWakeOnMagicPacketEnable) { return enable ? kIOReturnUnsupported : kIOReturnSuccess; }

kern_return_t
IMPL(MlxEthInterface, SetMTU) { return mtu <= kMtu ? kIOReturnSuccess : kIOReturnUnsupported; }

kern_return_t
IMPL(MlxEthInterface, GetMaxTransferUnit) { *mtu = kMtu; return kIOReturnSuccess; }

kern_return_t
IMPL(MlxEthInterface, SetHardwareAssists)
{
    ETH_LOG("macOS chose hardware assists 0x%x", hardwareAssists);
    return kIOReturnSuccess;
}

kern_return_t
IMPL(MlxEthInterface, GetHardwareAssists)
{
    *hardwareAssists = ivars->checksum ? kIOUserNetworkHWAssistTxChecksumIPHdr | kIOUserNetworkHWAssistTxChecksumTCP |
                                         kIOUserNetworkHWAssistTxChecksumUDP | kAssistChecksumTcp6 | kAssistChecksumUdp6 |
                                         kIOUserNetworkHWAssistRxChecksum : 0;
    if (ivars->tso) *hardwareAssists |= kIOUserNetworkHWAssistTSO4 | kIOUserNetworkHWAssistTSO6;
    return kIOReturnSuccess;
}

IOReturn
MlxEthInterface::getTSOOptions(IOUserNetworkTSOOptions *options)
{
    if (!ivars->tso) return kIOReturnUnsupported;
    memset(options, 0, sizeof(*options));
    options->tso_mtu4 = options->tso_mtu6 = kLargestSend;
    return kIOReturnSuccess;
}

void
MlxEthInterface::GetNet(struct mlxeth_net *out)
{
    out->up = 1;
    out->enabled = __atomic_load_n(&ivars->enabled, __ATOMIC_ACQUIRE);
    out->link = ivars->link;
    out->interrupt_index = ivars->interruptIndex;
    const char *name = getBSDName();
    if (name) strlcpy(out->name, name, sizeof(out->name));
}
