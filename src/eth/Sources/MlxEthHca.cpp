/*
 * MlxEthHca.cpp: HCA bring-up and teardown.
 *
 * Order, as in Linux mlx5: ENABLE_HCA, ISSI, boot pages, SET_HCA_CAP, init
 * pages, INIT_HCA. Teardown: TEARDOWN_HCA, take every page back, DISABLE_HCA.
 */
#include "MlxEthHca.hpp"

#include <string.h>
#include <time.h>

#include "MlxDriverKitCompat.h"
#include "MlxEthLayout.h"
#include "MlxP1Encoding.hpp"
#include "MlxRegs.hpp"

#define ETH_LOG(fmt, ...) IOLog("MlxEth: " fmt "\n", ##__VA_ARGS__)

enum { kPciCommandBusMaster = 0x0004, kCommandTimeoutMs = 10000, kInitializeTimeoutMs = 5000,
       kOpQueryVportCounter = 0x770, kCapEthernetOffloads = 1 };

/* ---- host object for Melon's core ---- */

kern_return_t
MlxPCIDriver::Exec(uint32_t opcode, const void *in, uint32_t inSize,
                   void *out, uint32_t outSize, uint32_t timeoutMs)
{
    return fCmd ? fCmd->Exec(opcode, in, inSize, out, outSize, timeoutMs) : kIOReturnNotReady;
}

void
MlxPCIDriver::EnterDmaQuarantine(uint32_t reason)
{
    if (__atomic_exchange_n(&fQuarantined, true, __ATOMIC_ACQ_REL)) return;
    fReason = reason;
    if (fPci) {
        uint16_t command = 0xffff;
        fPci->ConfigurationRead16(0x04, &command);
        if (command != 0xffff)
            fPci->ConfigurationWrite16(0x04, command & (uint16_t)~kPciCommandBusMaster);
    }
    ETH_LOG("DMA quarantine 0x%08x after opcode 0x%x: bus mastering off", reason, fTimedOutOpcode);
}

void
MlxPCIDriver::RetainDmaUntilReset(void *, void *, uint32_t reason)
{
    /* The caller drops its pointers and keeps the references, so the mapping
     * outlives it. The kernel reclaims it when this process exits, after
     * IOPCIDevice::Close has turned bus mastering off. */
    ETH_LOG("retaining a DMA mapping (0x%08x)", reason);
}

/* ---- HCA ---- */

void
MlxEthHca::Attach(IOPCIDevice *pci, uint8_t bar)
{
    fPci = pci;
    fBar = bar;
    fHost.Attach(pci, bar);
}

bool
MlxEthHca::DevicePresent()
{
    if (!fPci) return false;
    const uint32_t rev = mlxMMIORead32BE(fPci, fBar, offsetof(struct MlxInitSeg, fw_rev));
    return rev != 0 && rev != 0xffffffffu;
}

void
MlxEthHca::SetBusMaster(bool enable)
{
    uint16_t command = 0xffff;
    fPci->ConfigurationRead16(0x04, &command);
    if (command == 0xffff) return;
    const uint16_t wanted = enable ? command | kPciCommandBusMaster
                                   : command & (uint16_t)~kPciCommandBusMaster;
    if (wanted != command) fPci->ConfigurationWrite16(0x04, wanted);
}

kern_return_t
MlxEthHca::Stage(uint32_t stage, kern_return_t kr)
{
    fInfo.stage = stage;
    if (kr != kIOReturnSuccess) {
        fInfo.failed_stage = stage;
        fInfo.failed_status = (uint32_t)kr;
        fInfo.failed_opcode = fCmd ? fCmd->LastOpcode() : 0;
        fInfo.failed_syndrome = fCmd ? fCmd->LastSyndrome() : 0;
        fInfo.failed_fw_status = fCmd ? fCmd->LastFwStatus() : 0;
        fInfo.failed_delivery = fCmd ? fCmd->LastDeliveryStatus() : 0;
        ETH_LOG("stage %u failed: 0x%x opcode 0x%x fw_status %u syndrome 0x%x delivery %u", stage, kr,
                fInfo.failed_opcode, fInfo.failed_fw_status, fInfo.failed_syndrome, fInfo.failed_delivery);
    }
    return kr;
}

kern_return_t
MlxEthHca::Exec(uint32_t opcode, const void *in, uint32_t inSize, void *out, uint32_t outSize)
{
    const uint64_t start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    kern_return_t kr = fHost.Exec(opcode, in, inSize, out, outSize, kCommandTimeoutMs);
    const uint32_t us = (uint32_t)((clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start) / 1000);
    fInfo.commands++;
    if (us > fInfo.slowest_us) { fInfo.slowest_us = us; fInfo.slowest_opcode = opcode; }
    return kr;
}

kern_return_t
MlxEthHca::Simple(uint32_t opcode, uint8_t *out, uint32_t outSize)
{
    uint8_t in[16] = {};
    mlxSetBits(in, 0x00, 16, opcode);
    return Exec(opcode, in, sizeof(in), out, outSize);
}

kern_return_t
MlxEthHca::NegotiateIssi()
{
    uint8_t out[112] = {};
    kern_return_t kr = Simple(MLX_CMD_OP_QUERY_ISSI, out, sizeof(out));
    if (kr != kIOReturnSuccess) return kr;
    fInfo.issi_supported = (uint32_t)ETH_GET(out, QUERY_ISSI_SUPPORTED);
    if (!(fInfo.issi_supported & (1u << 1))) return kIOReturnUnsupported;
    uint8_t in[16] = {}, reply[16] = {};
    mlxSetBits(in, 0x00, 16, MLX_CMD_OP_SET_ISSI);
    ETH_SET(in, SET_ISSI_CURRENT, 1);
    kr = Exec(MLX_CMD_OP_SET_ISSI, in, sizeof(in), reply, sizeof(reply));
    if (kr == kIOReturnSuccess) fInfo.issi = 1;
    return kr;
}

kern_return_t
MlxEthHca::GivePages(uint16_t mode, uint32_t *count)
{
    uint32_t function = 0;
    kern_return_t kr = fPages->QueryStartupPagesFull(mode, count, &function);
    if (kr != kIOReturnSuccess) return kr;
    ETH_LOG("firmware wants %u %s pages for function id %u", *count,
            mode == 1 ? "boot" : "init", function);
    if (*count == 0) return kIOReturnSuccess;
    if ((int32_t)*count < 0) return kIOReturnUnsupported;
    return fPages->ProvidePagesContig(*count, (uint8_t)mode, function);
}

kern_return_t
MlxEthHca::QueryCap(uint16_t type, uint16_t mode, uint8_t *cap)
{
    uint8_t in[MLX_P1_QUERY_HCA_CAP_IN_BYTES];
    uint8_t *out = (uint8_t *)IOMallocZero(MLX_P1_QUERY_HCA_CAP_OUT_BYTES);
    if (!out) return kIOReturnNoMemory;
    mlxP1EncodeQueryHcaCap(in, sizeof(in), type, mode);
    kern_return_t kr = Exec(MLX_CMD_OP_QUERY_HCA_CAP, in, sizeof(in), out, MLX_P1_QUERY_HCA_CAP_OUT_BYTES);
    if (kr == kIOReturnSuccess) memcpy(cap, out + MLX_P1_CMD_HEADER_BYTES, MLX_P1_HCA_CAP_BYTES);
    IOFree(out, MLX_P1_QUERY_HCA_CAP_OUT_BYTES);
    return kr;
}

kern_return_t
MlxEthHca::SetCaps()
{
    uint8_t *max = (uint8_t *)IOMallocZero(MLX_P1_HCA_CAP_BYTES);
    uint8_t *in = (uint8_t *)IOMallocZero(MLX_P1_SET_HCA_CAP_IN_BYTES);
    kern_return_t kr = max && in ? kIOReturnSuccess : kIOReturnNoMemory;
    if (kr == kIOReturnSuccess) kr = QueryCap(MLX_P1_CAP_GENERAL, MLX_P1_CAP_MAX, max);
    if (kr == kIOReturnSuccess)
        kr = QueryCap(MLX_P1_CAP_GENERAL, MLX_P1_CAP_CURRENT, in + MLX_P1_CMD_HEADER_BYTES);
    if (kr == kIOReturnSuccess) {
        uint8_t *cap = in + MLX_P1_CMD_HEADER_BYTES;
        uint8_t out[16] = {};
        fInfo.sw_owner_id = ETH_GET(max, CAP_SW_OWNER_ID) != 0;
        mlxSetBits(in, 0x00, 16, MLX_CMD_OP_SET_HCA_CAP);
        mlxSetBits(in, 0x30, 16, MLX_P1_CAP_GENERAL << 1);
        ETH_SET(cap, CAP_CMDIF_CHECKSUM, 0);
        ETH_SET(cap, CAP_CACHE_LINE_128, ETH_GET(max, CAP_CACHE_LINE_128));
        ETH_SET(cap, CAP_UAR_4K, 0); /* one UAR per 16 KiB host page */
        ETH_SET(cap, CAP_LOG_UAR_PAGE_SZ, MLX_LOG_UAR_PAGE_SZ);
        kr = Exec(MLX_CMD_OP_SET_HCA_CAP, in, MLX_P1_SET_HCA_CAP_IN_BYTES, out, sizeof(out));
    }
    if (max) IOFree(max, MLX_P1_HCA_CAP_BYTES);
    if (in) IOFree(in, MLX_P1_SET_HCA_CAP_IN_BYTES);
    return kr;
}

kern_return_t
MlxEthHca::InitHca()
{
    uint8_t in[MLX_P1_INIT_HCA_IN_BYTES] = {}, out[16] = {};
    mlxSetBits(in, 0x00, 16, MLX_CMD_OP_INIT_HCA);
    if (fInfo.sw_owner_id) {
        /* Any value that is stable for this driver instance will do. */
        const uint64_t id = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        mlxSetBits(in, L_INIT_HCA_SW_OWNER_ID, 64, id);
        mlxSetBits(in, L_INIT_HCA_SW_OWNER_ID + 64, 64, ~id);
    }
    return Exec(MLX_CMD_OP_INIT_HCA, in, sizeof(in), out, sizeof(out));
}

/* By default the card hands a function its own multicast back. macOS expects
 * never to see its own frames; Linux turns this off too. */
kern_return_t
MlxEthHca::DisableLocalLoopback()
{
    uint8_t in[S_modify_nic_vport_context_in] = {}, out[16] = {};
    uint8_t *context = in + L_MODIFY_VPORT_CONTEXT / 8;
    mlxSetBits(in, 0x00, 16, MLX_CMD_OP_MODIFY_NIC_VPORT_CONTEXT);
    ETH_SET(in, MODIFY_VPORT_SELECT_UC_LOOPBACK, 1);
    ETH_SET(in, MODIFY_VPORT_SELECT_MC_LOOPBACK, 1);
    ETH_SET(context, VPORT_DISABLE_UC_LOOPBACK, 1);
    ETH_SET(context, VPORT_DISABLE_MC_LOOPBACK, 1);
    return Exec(MLX_CMD_OP_MODIFY_NIC_VPORT_CONTEXT, in, sizeof(in), out, sizeof(out));
}

kern_return_t
MlxEthHca::QueryIdentity()
{
    uint8_t in[16] = {};
    uint8_t adapter[272] = {};
    uint8_t vport[S_query_nic_vport_context_out] = {};
    uint8_t state[16] = {};
    kern_return_t kr = Simple(MLX_CMD_OP_QUERY_ADAPTER, adapter, sizeof(adapter));
    if (kr != kIOReturnSuccess) return kr;
    memcpy(fInfo.board_id, adapter + 0x100, 16);

    mlxSetBits(in, 0x00, 16, MLX_CMD_OP_QUERY_NIC_VPORT_CONTEXT);
    kr = Exec(MLX_CMD_OP_QUERY_NIC_VPORT_CONTEXT, in, sizeof(in), vport, sizeof(vport));
    if (kr != kIOReturnSuccess) return kr;
    const uint8_t *context = vport + L_QUERY_VPORT_CONTEXT / 8;
    fInfo.min_inline_mode = (uint8_t)ETH_GET(context, VPORT_MIN_INLINE);
    fInfo.vport_mtu = (uint16_t)ETH_GET(context, VPORT_MTU);
    /* A mac_address_layout: 16 reserved bits, then the address. */
    memcpy(fInfo.mac, context + L_VPORT_PERMANENT_ADDRESS / 8 + 2, 6);

    kr = Simple(MLX_CMD_OP_QUERY_VPORT_STATE, state, sizeof(state));
    if (kr != kIOReturnSuccess) return kr;
    fInfo.vport_admin_state = (uint8_t)ETH_GET(state, QUERY_VPORT_STATE_ADMIN);
    fInfo.vport_state = (uint8_t)ETH_GET(state, QUERY_VPORT_STATE_OPER);
    return kIOReturnSuccess;
}

kern_return_t
MlxEthHca::QueryOffloads()
{
    uint8_t *cap = (uint8_t *)IOMallocZero(MLX_P1_HCA_CAP_BYTES);
    if (!cap) return kIOReturnNoMemory;
    kern_return_t kr = QueryCap(kCapEthernetOffloads, MLX_P1_CAP_CURRENT, cap);
    fOffloads = 0;
    if (kr == kIOReturnSuccess && ETH_GET(cap, ETH_CAP_CHECKSUM)) {
        fOffloads = MLXETH_OFFLOAD_CHECKSUM;
        if (ETH_GET(cap, ETH_CAP_LOG_MAX_LSO) >= 16) fOffloads |= MLXETH_OFFLOAD_TSO;
    }
    IOFree(cap, MLX_P1_HCA_CAP_BYTES);
    return kr;
}

kern_return_t
MlxEthHca::Up()
{
    if (fHost.DmaQuarantined()) return kIOReturnNotReady;
    if (IsUp()) return kIOReturnSuccess;
    memset(&fInfo, 0, sizeof(fInfo));
    if (!DevicePresent()) return Stage(MLXETH_STAGE_DEVICE, kIOReturnNotReady);
    /* Firmware sets this for a moment after a reset and after DISABLE_HCA. */
    for (uint32_t waited = 0; mlxMMIORead32BE(fPci, fBar, offsetof(struct MlxInitSeg, initializing)) >> 31;
         waited += 10) {
        if (waited >= kInitializeTimeoutMs) return Stage(MLXETH_STAGE_DEVICE, kIOReturnTimeout);
        IOSleep(10);
    }

    SetBusMaster(true);
    fCmd = new MlxCmd();
    fPages = new MlxFwPages();
    kern_return_t kr = fCmd && fPages ? fCmd->Init(&fHost) : kIOReturnNoMemory;
    if (kr == kIOReturnSuccess) { fHost.SetCmd(fCmd); kr = fPages->Init(&fHost); }
    kr = Stage(MLXETH_STAGE_CMDQ, kr);

    uint8_t out[16] = {};
    if (kr == kIOReturnSuccess) {
        kr = Stage(MLXETH_STAGE_ENABLE, Simple(MLX_CMD_OP_ENABLE_HCA, out, sizeof(out)));
        fEnabled = kr == kIOReturnSuccess;
    }
    if (kr == kIOReturnSuccess) kr = Stage(MLXETH_STAGE_ISSI, NegotiateIssi());
    if (kr == kIOReturnSuccess) kr = Stage(MLXETH_STAGE_BOOT_PAGES, GivePages(1, &fInfo.boot_pages));
    if (kr == kIOReturnSuccess) kr = Stage(MLXETH_STAGE_SET_CAPS, SetCaps());
    if (kr == kIOReturnSuccess) kr = Stage(MLXETH_STAGE_INIT_PAGES, GivePages(2, &fInfo.init_pages));
    if (kr == kIOReturnSuccess) {
        kr = Stage(MLXETH_STAGE_INIT, InitHca());
        fInitialized = kr == kIOReturnSuccess;
    }
    if (kr == kIOReturnSuccess) kr = Stage(MLXETH_STAGE_VPORT, DisableLocalLoopback());
    if (kr == kIOReturnSuccess) kr = Stage(MLXETH_STAGE_IDENTITY, QueryIdentity());
    if (kr == kIOReturnSuccess) kr = Stage(MLXETH_STAGE_IDENTITY, QueryOffloads());
    if (kr != kIOReturnSuccess) {
        (void)Down();
        return kr;
    }
    fInfo.stage = MLXETH_STAGE_DONE;
    fInfo.state = MLXETH_HCA_UP;
    ETH_LOG("HCA up: %u boot and %u init pages, %u commands, slowest 0x%x at %u us",
            fInfo.boot_pages, fInfo.init_pages, fInfo.commands, fInfo.slowest_opcode, fInfo.slowest_us);
    return kIOReturnSuccess;
}

kern_return_t
MlxEthHca::Down()
{
    if (!fCmd) return kIOReturnSuccess;
    kern_return_t result = kIOReturnSuccess;
    uint8_t out[16] = {};

    if (!fHost.DmaQuarantined() && !DevicePresent()) fHost.EnterDmaQuarantine(0x474f4e45u); /* 'GONE' */

    if (!fHost.DmaQuarantined() && fInitialized) {
        result = Simple(MLX_CMD_OP_TEARDOWN_HCA, out, sizeof(out));
        ETH_LOG("TEARDOWN_HCA: 0x%x", result);
    }
    uint32_t requested = 0, returned = 0;
    if (!fHost.DmaQuarantined() && fPages) {
        kern_return_t kr = fPages->ReclaimAll(&requested, &returned);
        if (kr != kIOReturnSuccess) {
            if (result == kIOReturnSuccess) result = kr;
            fHost.EnterDmaQuarantine(0x50414745u); /* 'PAGE' */
        }
    }
    fInfo.pages_requested = requested;
    fInfo.pages_returned = returned;
    if (!fHost.DmaQuarantined() && fEnabled) {
        kern_return_t kr = Simple(MLX_CMD_OP_DISABLE_HCA, out, sizeof(out));
        ETH_LOG("DISABLE_HCA: 0x%x", kr);
        if (result == kIOReturnSuccess) result = kr;
    }
    if (fPci) SetBusMaster(false);

    if (fHost.DmaQuarantined()) {
        if (fPages) fPages->EnterQuarantine();
        fPages = NULL; /* deliberately leaked: firmware may still own its pages */
        fInfo.state = MLXETH_HCA_QUARANTINED;
        if (result == kIOReturnSuccess) result = kIOReturnNotReady;
    } else {
        fInfo.state = MLXETH_HCA_DOWN;
    }
    delete fPages;
    fPages = NULL;
    fHost.SetCmd(NULL);
    delete fCmd;
    fCmd = NULL;
    fEnabled = fInitialized = false;
    ETH_LOG("HCA down: 0x%x, %u of %u pages returned", result, returned, requested);
    return result;
}

void
MlxEthHca::PageRequest(uint16_t function, int32_t pages)
{
    kern_return_t kr = fPages ? fPages->HandleRuntimePageRequest(function, pages) : kIOReturnNotReady;
    ETH_LOG("firmware asked for %d pages for function id %u: 0x%x", pages, function, kr);
}

kern_return_t
MlxEthHca::QueryVport(uint8_t *link, struct mlxeth_net_counters *counters)
{
    uint8_t state[16] = {};
    kern_return_t kr = Simple(MLX_CMD_OP_QUERY_VPORT_STATE, state, sizeof(state));
    if (kr != kIOReturnSuccess) return kr;
    *link = (uint8_t)ETH_GET(state, QUERY_VPORT_STATE_OPER);
    if (!counters) return kr;

    uint8_t in[S_query_vport_counter_in] = {}, out[S_query_vport_counter_out] = {};
    mlxSetBits(in, 0, 16, kOpQueryVportCounter);
    kr = Exec(kOpQueryVportCounter, in, sizeof(in), out, sizeof(out));
    if (kr != kIOReturnSuccess) return kr;
    counters->vport_rx_unicast = ETH_GET(out, COUNTER_RX_UNICAST);
    counters->vport_rx_multicast = ETH_GET(out, COUNTER_RX_MULTICAST);
    counters->vport_rx_broadcast = ETH_GET(out, COUNTER_RX_BROADCAST);
    counters->vport_rx_errors = ETH_GET(out, COUNTER_RX_ERRORS);
    counters->vport_tx_unicast = ETH_GET(out, COUNTER_TX_UNICAST);
    counters->vport_tx_multicast = ETH_GET(out, COUNTER_TX_MULTICAST);
    counters->vport_tx_broadcast = ETH_GET(out, COUNTER_TX_BROADCAST);
    counters->vport_tx_errors = ETH_GET(out, COUNTER_TX_ERRORS);
    return kr;
}

void
MlxEthHca::GetInfo(struct mlxeth_hca *out)
{
    *out = fInfo;
    out->quarantine_reason = fHost.QuarantineReason();
    out->fw_owned_pages = fPages ? fPages->GetFirmwareOwned() : 0;
}
