/*
 * MlxEthRings.cpp: queue objects and the data path.
 *
 * Every ring and buffer pool is one contiguous DMA mapping. A single
 * physical-address memory key covers them; the IOMMU limits what it reaches.
 */
#include "MlxEthRings.hpp"

#include <string.h>

#include "MlxDriverKitCompat.h"
#include "MlxEthLayout.h"
#include "MlxP1Encoding.hpp"
#include "MlxRegs.hpp"

#define ETH_LOG(fmt, ...) IOLog("MlxEth: " fmt "\n", ##__VA_ARGS__)

enum {
    kLogEq = 8, kLogRx = 10, kLogTxCq = 10, kLogRxCq = 11,
    kEqBytes = 64, kCqeBytes = 64, kSendStrideLog = 6, kReceiveStrideLog = 4,
    kUarPageBytes = 4096 << MLX_LOG_UAR_PAGE_SZ,
    kSignalEvery = 16,
    kStrideBytes = 1 << kSendStrideLog, kMaxSendStrides = 3,
    /* Control and Ethernet segments, headers, one data segment. */
    kMaxInlineHeader = kMaxSendStrides * kStrideBytes - 48 + 2,

    kSendRecordWord = 1,
    kRecordTxCq = 0, kRecordRxCq = 1, kRecordSq = 2, kRecordRq = 3,

    kWqCyclic = 1, kQueueReset = 0, kQueueReady = 1,
    kDestinationTir = 2, kActionForward = 4,
    kOpcodeNop = 0x00, kOpcodeSend = 0x0a, kOpcodeLargeSend = 0x0e, kSignalCompletion = 0x08,
    kCqeSend = 0x0, kCqeReceive = 0x2, kCqeSendError = 0xd, kCqeReceiveError = 0xe, kCqeInvalid = 0xf,
    kCqeIpOk = 0x02, kCqeTransportOk = 0x04,
    kSendIpChecksum = 0x40, kSendTransportChecksum = 0x80,
};

/* Every create command returns its object number in the same place, and every
 * plain destroy command takes it there. */
static_assert(L_ALLOC_UAR_INDEX == 0x48 && L_ALLOC_PD_PD == 0x48 && L_ALLOC_TD_TD == 0x48 &&
              L_MKEY_INDEX == 0x48 && L_CQ_NUMBER == 0x48 && L_TIS_NUMBER == 0x48 &&
              L_SQ_NUMBER == 0x48 && L_RQ_NUMBER == 0x48 && L_TIR_NUMBER == 0x48 &&
              L_FT_ID == 0x48 && L_FG_ID == 0x48 && L_DESTROY_OBJECT_ID == 0x48 &&
              L_EQ_NUMBER + W_EQ_NUMBER == 0x60, "object number position");

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v) { v = OSSwapHostToBigInt32(v); memcpy(p, &v, 4); }
static void put64(uint8_t *p, uint64_t v) { v = OSSwapHostToBigInt64(v); memcpy(p, &v, 8); }

/* ---- memory ---- */

kern_return_t
MlxEthRings::Allocate(MlxEthDma *d, uint64_t bytes)
{
    memset(d, 0, sizeof(*d));
    kern_return_t kr = mlxAllocDmaBuffer(bytes, 16384, kIOMemoryDirectionOutIn, &d->mem);
    if (kr != kIOReturnSuccess || !d->mem) return kr ? kr : kIOReturnNoMemory;
    IOAddressSegment segments[32];
    uint32_t count = 32;
    kr = mlxPrepareDma(fPci, d->mem, segments, &count, &d->dma);
    if (kr == kIOReturnSuccess && (count != 1 || segments[0].length < bytes || segments[0].address & 4095)) {
        ETH_LOG("DMA mapping of %llu bytes has %u segments", bytes, count);
        kr = kIOReturnNoSpace;
    }
    uint64_t address = 0, length = 0;
    if (kr == kIOReturnSuccess) kr = d->mem->Map(0, 0, 0, 0, &address, &length);
    if (kr == kIOReturnSuccess && length < bytes) kr = kIOReturnNoMemory;
    if (kr != kIOReturnSuccess) { Release(d); return kr; }
    d->cpu = (uint8_t *)(uintptr_t)address;
    d->iova = segments[0].address;
    d->bytes = bytes;
    memset(d->cpu, 0, bytes);
    return kIOReturnSuccess;
}

void
MlxEthRings::Release(MlxEthDma *d)
{
    if (d->dma || d->mem) {
        if (fHca->Host().DmaQuarantined()) {
            fHca->Host().RetainDmaUntilReset(d->mem, d->dma, 0x52494e47u); /* 'RING' */
        } else {
            if (d->dma) mlxCompleteDma(d->dma);
            if (d->mem) d->mem->release();
        }
    }
    memset(d, 0, sizeof(*d));
}

void
MlxEthRings::Pages(uint8_t *list, const MlxEthDma &d)
{
    for (uint64_t offset = 0; offset < d.bytes; offset += 4096, list += 8) put64(list, d.iova + offset);
}

/* ---- objects ---- */

kern_return_t
MlxEthRings::Run(uint32_t opcode, uint8_t *in, uint32_t inSize)
{
    uint8_t out[64] = {};
    mlxSetBits(in, 0, 16, opcode);
    kern_return_t kr = fHca->Exec(opcode, in, inSize, out, sizeof(out));
    if (kr != kIOReturnSuccess) ETH_LOG("command 0x%x failed: 0x%x", opcode, kr);
    return kr;
}

kern_return_t
MlxEthRings::Make(uint32_t opcode, uint8_t *in, uint32_t inSize, uint32_t destroyOpcode, uint32_t *id)
{
    if (fObjectCount == kMaxObjects) return kIOReturnNoSpace;
    uint8_t out[64] = {};
    mlxSetBits(in, 0, 16, opcode);
    kern_return_t kr = fHca->Exec(opcode, in, inSize, out, sizeof(out));
    if (kr != kIOReturnSuccess) { ETH_LOG("command 0x%x failed: 0x%x", opcode, kr); return kr; }
    *id = (uint32_t)mlxGetBits(out, L_DESTROY_OBJECT_ID, W_DESTROY_OBJECT_ID);
    fObjects[fObjectCount].destroyOpcode = destroyOpcode;
    fObjects[fObjectCount++].id = *id;
    return kIOReturnSuccess;
}

bool
MlxEthRings::Destroy()
{
    bool clean = true;
    while (fObjectCount) {
        const uint32_t opcode = fObjects[--fObjectCount].destroyOpcode, id = fObjects[fObjectCount].id;
        uint8_t in[64] = {};
        uint32_t size = 16;
        switch (opcode) {
        case MLX_CMD_OP_DELETE_FLOW_TABLE_ENTRY:
            size = S_delete_fte_in;
            ETH_SET(in, DELETE_FTE_TABLE_ID, fTable);
            ETH_SET(in, DELETE_FTE_INDEX, 0);
            break;
        case MLX_CMD_OP_DESTROY_FLOW_GROUP:
            size = S_destroy_flow_group_in;
            ETH_SET(in, DESTROY_FG_TABLE_ID, fTable);
            ETH_SET(in, DESTROY_FG_GROUP_ID, id);
            break;
        case MLX_CMD_OP_DESTROY_FLOW_TABLE:
            size = S_destroy_flow_table_in;
            ETH_SET(in, DESTROY_FT_TABLE_ID, id);
            break;
        default:
            ETH_SET(in, DESTROY_OBJECT_ID, id);
        }
        if (Run(opcode, in, size) != kIOReturnSuccess) clean = false;
    }
    return clean;
}

void
MlxEthRings::FreeMemory()
{
    MlxEthDma *all[] = { &fRecords, &fEqRing, &fSqRing, &fRqRing, &fTxBuffers, &fRxBuffers,
                         &fTxCq.ring, &fRxCq.ring };
    for (MlxEthDma *d : all) Release(d);
}

kern_return_t
MlxEthRings::MakeKey()
{
    uint8_t in[S_create_mkey_in] = {};
    ETH_SET(in, MKEY_ACCESS_MODE, 0); /* physical address */
    ETH_SET(in, MKEY_LOCAL_WRITE, 1);
    ETH_SET(in, MKEY_LOCAL_READ, 1);
    ETH_SET(in, MKEY_QPN, 0xffffff);
    ETH_SET(in, MKEY_LENGTH64, 1);
    ETH_SET(in, MKEY_PD, fPd);
    uint32_t index = 0;
    kern_return_t kr = Make(MLX_CMD_OP_CREATE_MKEY, in, sizeof(in), MLX_CMD_OP_DESTROY_MKEY, &index);
    fKey = index << 8;
    return kr;
}

kern_return_t
MlxEthRings::MakeEq(uint32_t vector)
{
    kern_return_t kr = Allocate(&fEqRing, kEqBytes << kLogEq);
    if (kr != kIOReturnSuccess) return kr;
    for (uint32_t i = 0; i < 1u << kLogEq; i++) fEqRing.cpu[i * kEqBytes + 63] = 1;
    uint8_t in[1024] = {};
    uint64_t events[4] = {};
    mlxP1SetEvent(events, MLX_EVENT_TYPE_PAGE_REQUEST);
    mlxP1SetEvent(events, MLX_EVENT_TYPE_PORT_STATE_CHANGE);
    mlxP1SetEvent(events, MLX_EVENT_TYPE_NIC_VPORT_CHANGE);
    mlxP1SetEvent(events, MLX_EVENT_TYPE_CQ_ERROR);
    ETH_SET(in, EQ_LOG_SIZE, kLogEq);
    ETH_SET(in, EQ_UAR_PAGE, fUar);
    ETH_SET(in, EQ_INTR, vector);
    for (uint32_t i = 0; i < 4; i++) mlxSetBits(in, L_EQ_EVENT_BITMASK + i * 64, 64, events[i]);
    Pages(in + L_EQ_PAS / 8, fEqRing);
    return Make(MLX_CMD_OP_CREATE_EQ, in, L_EQ_PAS / 8 + (uint32_t)(fEqRing.bytes / 512),
                MLX_CMD_OP_DESTROY_EQ, &fEq);
}

kern_return_t
MlxEthRings::MakeCq(Cq *cq, uint32_t logSize, uint32_t doorbell)
{
    kern_return_t kr = Allocate(&cq->ring, (uint64_t)kCqeBytes << logSize);
    if (kr != kIOReturnSuccess) return kr;
    for (uint32_t i = 0; i < 1u << logSize; i++) cq->ring.cpu[i * kCqeBytes + 63] = kCqeInvalid << 4 | 1;
    cq->logSize = logSize;
    cq->doorbell = doorbell;
    uint8_t in[1024] = {};
    ETH_SET(in, CQ_LOG_SIZE, logSize);
    ETH_SET(in, CQ_UAR_PAGE, fUar);
    ETH_SET(in, CQ_EQN, fEq);
    ETH_SET(in, CQ_DBR_ADDR, RecordAddress(doorbell));
    Pages(in + L_CQ_PAS / 8, cq->ring);
    return Make(MLX_CMD_OP_CREATE_CQ, in, L_CQ_PAS / 8 + (uint32_t)(cq->ring.bytes / 512),
                MLX_CMD_OP_DESTROY_CQ, &cq->number);
}

static void
fillWq(uint8_t *wq, uint32_t pd, uint32_t uar, uint64_t record, uint32_t logStride, uint32_t logSize)
{
    ETH_SET(wq, WQ_TYPE, kWqCyclic);
    ETH_SET(wq, WQ_PD, pd);
    ETH_SET(wq, WQ_UAR_PAGE, uar);
    ETH_SET(wq, WQ_DBR_ADDR, record);
    ETH_SET(wq, WQ_LOG_STRIDE, logStride);
    ETH_SET(wq, WQ_LOG_SIZE, logSize);
}

kern_return_t
MlxEthRings::MakeSend()
{
    kern_return_t kr = Allocate(&fSqRing, 1u << (kLogTx + kSendStrideLog));
    if (kr == kIOReturnSuccess) kr = Allocate(&fTxBuffers, 1u << kLogTxBuffer);
    if (kr != kIOReturnSuccess) return kr;

    uint8_t tis[S_create_tis_in] = {};
    ETH_SET(tis, TIS_TRANSPORT_DOMAIN, fTd);
    kr = Make(MLX_CMD_OP_CREATE_TIS, tis, sizeof(tis), MLX_CMD_OP_DESTROY_TIS, &fTis);
    if (kr != kIOReturnSuccess) return kr;

    uint8_t in[1024] = {};
    ETH_SET(in, SQ_FLUSH_IN_ERROR, 1);
    ETH_SET(in, SQ_MIN_INLINE, fHca->Info().min_inline_mode);
    ETH_SET(in, SQ_STATE, kQueueReset);
    ETH_SET(in, SQ_CQN, fTxCq.number);
    ETH_SET(in, SQ_TIS_LIST_SIZE, 1);
    ETH_SET(in, SQ_TIS_0, fTis);
    uint8_t *wq = in + L_SQ_WQ / 8;
    fillWq(wq, fPd, fUar, RecordAddress(kRecordSq), kSendStrideLog, kLogTx);
    Pages(wq + L_WQ_PAS / 8, fSqRing);
    kr = Make(MLX_CMD_OP_CREATE_SQ, in, S_create_sq_in + (uint32_t)(fSqRing.bytes / 512),
              MLX_CMD_OP_DESTROY_SQ, &fSq);
    if (kr != kIOReturnSuccess) return kr;

    uint8_t modify[S_modify_sq_in] = {};
    ETH_SET(modify, MODIFY_SQ_FROM_STATE, kQueueReset);
    ETH_SET(modify, MODIFY_SQ_NUMBER, fSq);
    ETH_SET(modify, MODIFY_SQ_STATE, kQueueReady);
    return Run(MLX_CMD_OP_MODIFY_SQ, modify, sizeof(modify));
}

kern_return_t
MlxEthRings::MakeReceive()
{
    kern_return_t kr = Allocate(&fRqRing, 1u << (kLogRx + kReceiveStrideLog));
    if (kr == kIOReturnSuccess) kr = Allocate(&fRxBuffers, (uint64_t)kBufferBytes << kLogRx);
    if (kr != kIOReturnSuccess) return kr;
    for (uint32_t i = 0; i < 1u << kLogRx; i++) {
        uint8_t *segment = fRqRing.cpu + (i << kReceiveStrideLog);
        put32(segment, kBufferBytes);
        put32(segment + 4, fKey);
        put64(segment + 8, fRxBuffers.iova + (uint64_t)i * kBufferBytes);
    }

    uint8_t in[1024] = {};
    ETH_SET(in, RQ_VSD, 1); /* keep VLAN tags in the frame */
    ETH_SET(in, RQ_FLUSH_IN_ERROR, 1);
    ETH_SET(in, RQ_STATE, kQueueReset);
    ETH_SET(in, RQ_CQN, fRxCq.number);
    uint8_t *wq = in + L_RQ_WQ / 8;
    fillWq(wq, fPd, 0, RecordAddress(kRecordRq), kReceiveStrideLog, kLogRx);
    Pages(wq + L_WQ_PAS / 8, fRqRing);
    kr = Make(MLX_CMD_OP_CREATE_RQ, in, S_create_rq_in + (uint32_t)(fRqRing.bytes / 512),
              MLX_CMD_OP_DESTROY_RQ, &fRq);
    if (kr != kIOReturnSuccess) return kr;

    uint8_t modify[S_modify_rq_in] = {};
    ETH_SET(modify, MODIFY_RQ_FROM_STATE, kQueueReset);
    ETH_SET(modify, MODIFY_RQ_NUMBER, fRq);
    ETH_SET(modify, MODIFY_RQ_STATE, kQueueReady);
    kr = Run(MLX_CMD_OP_MODIFY_RQ, modify, sizeof(modify));
    if (kr != kIOReturnSuccess) return kr;

    uint8_t tir[S_create_tir_in] = {};
    ETH_SET(tir, TIR_INLINE_RQN, fRq);
    ETH_SET(tir, TIR_TRANSPORT_DOMAIN, fTd);
    return Make(MLX_CMD_OP_CREATE_TIR, tir, sizeof(tir), MLX_CMD_OP_DESTROY_TIR, &fTir);
}

/* One root table with one entry that sends every frame to the receive queue.
 * The card's switch has already chosen what reaches this function. */
kern_return_t
MlxEthRings::MakeSteering()
{
    uint8_t table[S_create_flow_table_in] = {};
    kern_return_t kr = Make(MLX_CMD_OP_CREATE_FLOW_TABLE, table, sizeof(table),
                            MLX_CMD_OP_DESTROY_FLOW_TABLE, &fTable);
    if (kr != kIOReturnSuccess) return kr;

    uint8_t group[S_create_flow_group_in] = {};
    ETH_SET(group, FG_TABLE_ID, fTable);
    kr = Make(MLX_CMD_OP_CREATE_FLOW_GROUP, group, sizeof(group), MLX_CMD_OP_DESTROY_FLOW_GROUP, &fGroup);
    if (kr != kIOReturnSuccess) return kr;

    uint8_t entry[S_set_fte_in + S_dest_format_struct] = {};
    ETH_SET(entry, FTE_TABLE_ID, fTable);
    ETH_SET(entry, FTE_GROUP_ID, fGroup);
    ETH_SET(entry, FTE_ACTION, kActionForward);
    ETH_SET(entry, FTE_DEST_COUNT, 1);
    uint8_t *destination = entry + L_FTE_DEST / 8;
    ETH_SET(destination, DEST_TYPE, kDestinationTir);
    ETH_SET(destination, DEST_ID, fTir);
    uint32_t unused = 0;
    kr = Make(MLX_CMD_OP_SET_FLOW_TABLE_ENTRY, entry, sizeof(entry), MLX_CMD_OP_DELETE_FLOW_TABLE_ENTRY, &unused);
    if (kr != kIOReturnSuccess) return kr;

    uint8_t root[S_set_flow_table_root_in] = {};
    ETH_SET(root, FT_ROOT_TABLE_ID, fTable);
    return Run(MLX_CMD_OP_SET_FLOW_TABLE_ROOT, root, sizeof(root));
}

kern_return_t
MlxEthRings::Create(MlxEthHca *hca, IOPCIDevice *pci, uint8_t bar, uint32_t vector, uint32_t offloadsOff)
{
    fHca = hca;
    if (offloadsOff & MLXETH_OFFLOAD_CHECKSUM) offloadsOff |= MLXETH_OFFLOAD_TSO; /* TSO needs checksums */
    counters.offloads = hca->Offloads() & ~offloadsOff;
    fPci = pci;
    fBar = bar;
    uint8_t in[3][16] = {};
    kern_return_t kr = Allocate(&fRecords, 16384);
    if (kr == kIOReturnSuccess) kr = Make(MLX_CMD_OP_ALLOC_UAR, in[0], 16, MLX_CMD_OP_FREE_UAR, &fUar);
    if (kr == kIOReturnSuccess) kr = Make(MLX_CMD_OP_ALLOC_PD, in[1], 16, MLX_CMD_OP_DEALLOC_PD, &fPd);
    if (kr == kIOReturnSuccess)
        kr = Make(MLX_CMD_OP_ALLOC_TRANSPORT_DOMAIN, in[2], 16, MLX_CMD_OP_DEALLOC_TRANSPORT_DOMAIN, &fTd);
    if (kr == kIOReturnSuccess) kr = MakeKey();
    if (kr == kIOReturnSuccess) kr = MakeEq(vector);
    if (kr == kIOReturnSuccess) kr = MakeCq(&fTxCq, kLogTxCq, kRecordTxCq);
    if (kr == kIOReturnSuccess) kr = MakeCq(&fRxCq, kLogRxCq, kRecordRxCq);
    if (kr == kIOReturnSuccess) kr = MakeSend();
    if (kr == kIOReturnSuccess) kr = MakeReceive();
    if (kr == kIOReturnSuccess) {
        fRxProducer = 1u << kLogRx;
        mlxMemoryBarrier();
        Record(kRecordRq)[0] = OSSwapHostToBigInt32(fRxProducer & 0xffff);
        kr = MakeSteering();
    }
    ETH_LOG("rings: 0x%x uar %u eq %u cq %u/%u sq %u rq %u tir %u table %u", kr, fUar, fEq,
            fTxCq.number, fRxCq.number, fSq, fRq, fTir, fTable);
    return kr;
}

/* ---- data path ---- */

void
MlxEthRings::WriteUar64(uint32_t offset, const uint32_t words[2])
{
    uint64_t value = 0;
    memcpy(&value, words, sizeof(value));
    mlxMemoryBarrier();
    fPci->MemoryWrite64(fBar, (uint64_t)fUar * kUarPageBytes + offset, value);
}

uint32_t
MlxEthRings::TxSpace() const
{
    /* Up to two strides and one largest frame are lost where a ring wraps. */
    const uint32_t strides = (1u << kLogTx) - (fTxProducer - fTxConsumer);
    const uint32_t bytes = (1u << kLogTxBuffer) - (fTxBufferHead - fTxBufferTail);
    if (strides < 2 * kMaxSendStrides || bytes < 2 * kMaxSendBytes) return 0;
    const uint32_t byStrides = (strides - 2) / kMaxSendStrides, byBytes = bytes / kMaxSendBytes - 1;
    return byStrides < byBytes ? byStrides : byBytes;
}

/* Bytes before the TCP payload, or 0 when the frame is not plain TCP. */
static uint32_t
tcpHeaderBytes(const uint8_t *frame, uint32_t length)
{
    if (length < 54) return 0;
    uint32_t tcp = 0;
    if (be16(frame + 12) == 0x0800 && frame[23] == 6) tcp = 14 + (frame[14] & 0xfu) * 4;
    if (be16(frame + 12) == 0x86dd && frame[20] == 6) tcp = 54;
    return tcp && tcp + 20 <= length ? tcp + (frame[tcp + 12] >> 4) * 4u : 0;
}

bool
MlxEthRings::TxPost(const uint8_t *frame, uint32_t length, uint32_t checksums, uint32_t mss)
{
    if (!length) return false;
    uint32_t header = 0;
    if (mss) {
        header = tcpHeaderBytes(frame, length);
        if (!header || header > kMaxInlineHeader || header >= length || length > kMaxSendBytes) return false;
        if (length - header <= mss) header = mss = 0;
        checksums = kChecksumTransport;
    }
    if (!mss && length > kBufferBytes) return false;

    /* Segments of 16 bytes: control, Ethernet (it holds the first two bytes of
     * an inline header), the rest of the header, data. */
    const uint32_t dataSegment = 32 + (header ? (header - 2 + 15) & ~15u : 0);
    const uint32_t strides = (dataSegment + 16 + kStrideBytes - 1) / kStrideBytes;
    const uint32_t payload = length - header;
    const uint32_t wire = !mss && payload < kMinFrameBytes ? (uint32_t)kMinFrameBytes : payload;

    /* A send that would run past the end of either ring starts over at its beginning. */
    const uint32_t toEnd = (1u << kLogTx) - (fTxProducer & ((1u << kLogTx) - 1));
    const uint32_t pad = toEnd < strides ? toEnd : 0;
    uint32_t offset = fTxBufferHead & ((1u << kLogTxBuffer) - 1);
    const uint32_t skip = offset + wire > 1u << kLogTxBuffer ? (1u << kLogTxBuffer) - offset : 0;
    const uint32_t bytes = (wire + 63) & ~63u;
    if (fTxProducer - fTxConsumer + pad + strides > 1u << kLogTx ||
        fTxBufferHead - fTxBufferTail + skip + bytes > 1u << kLogTxBuffer) return false;
    for (uint32_t i = 0; i < pad; i++) {
        uint8_t *wqe = fSqRing.cpu + ((fTxProducer & ((1u << kLogTx) - 1)) << kSendStrideLog);
        memset(wqe, 0, 16);
        put32(wqe, (fTxProducer & 0xffff) << 8 | kOpcodeNop);
        put32(wqe + 4, fSq << 8 | 1);
        fTxProducer++;
    }

    if (skip) offset = 0;
    memcpy(fTxBuffers.cpu + offset, frame + header, payload);
    if (wire > payload) memset(fTxBuffers.cpu + offset + payload, 0, wire - payload);
    fTxBufferHead += skip + bytes;

    const uint32_t slot = fTxProducer & ((1u << kLogTx) - 1);
    uint8_t *wqe = fSqRing.cpu + (slot << kSendStrideLog);
    memset(wqe, 0, strides << kSendStrideLog);
    put32(wqe, (fTxProducer & 0xffff) << 8 | (mss ? kOpcodeLargeSend : kOpcodeSend));
    put32(wqe + 4, fSq << 8 | (dataSegment / 16 + 1));
    if (++fTxUnsignaled == kSignalEvery) { wqe[11] = kSignalCompletion; fTxUnsignaled = 0; }
    if (checksums) {
        wqe[20] = checksums & kChecksumTransport ? kSendIpChecksum | kSendTransportChecksum : kSendIpChecksum;
        counters.tx_checksum++;
    }
    if (mss) {
        put16(wqe + 22, (uint16_t)mss);
        put16(wqe + 28, (uint16_t)header);
        memcpy(wqe + 30, frame, header);
        counters.tx_tso++;
    }
    put32(wqe + dataSegment, wire);
    put32(wqe + dataSegment + 4, fKey);
    put64(wqe + dataSegment + 8, fTxBuffers.iova + offset);
    fTxSlots[slot].strides = strides;
    fTxSlots[slot].bufferEnd = fTxBufferHead;
    fTxLast = fTxProducer;
    fTxProducer += strides;
    counters.tx_packets++;
    counters.tx_bytes += length;
    return true;
}

void
MlxEthRings::TxKick()
{
    if (fTxRung == fTxProducer) return;
    uint8_t *last = fSqRing.cpu + ((fTxLast & ((1u << kLogTx) - 1)) << kSendStrideLog);
    last[11] = kSignalCompletion;
    fTxUnsignaled = 0;
    mlxMemoryBarrier();
    Record(kRecordSq)[kSendRecordWord] = OSSwapHostToBigInt32(fTxProducer & 0xffff);
    uint32_t words[2];
    memcpy(words, last, sizeof(words));
    WriteUar64(MLX_BF_OFFSET, words);
    fTxRung = fTxProducer;
}

uint8_t *
MlxEthRings::NextCqe(Cq *cq)
{
    uint8_t *cqe = cq->ring.cpu + (cq->consumer & ((1u << cq->logSize) - 1)) * kCqeBytes;
    const uint8_t owner = *(volatile uint8_t *)(cqe + 63);
    if (owner >> 4 == kCqeInvalid || (owner & 1) != ((cq->consumer >> cq->logSize) & 1)) return NULL;
    mlxDmaReadBarrier();
    cq->consumer++;
    return cqe;
}

void
MlxEthRings::SetCqConsumer(Cq *cq)
{
    Record(cq->doorbell)[0] = OSSwapHostToBigInt32(cq->consumer & 0xffffff);
}

void
MlxEthRings::CqeError(const char *side, const uint8_t *cqe)
{
    counters.last_error = (uint32_t)cqe[54] << 8 | cqe[55];
    ETH_LOG("%s completion error: vendor 0x%02x syndrome 0x%02x wqe %u", side, cqe[54], cqe[55], be16(cqe + 60));
}

uint32_t
MlxEthRings::PollTx()
{
    uint32_t done = 0;
    while (uint8_t *cqe = NextCqe(&fTxCq)) {
        if (cqe[63] >> 4 != kCqeSend) { counters.tx_errors++; CqeError("send", cqe); }
        const uint16_t index = be16(cqe + 60);
        const TxSlot &slot = fTxSlots[index & ((1u << kLogTx) - 1)];
        fTxConsumer += (uint16_t)(index - (uint16_t)fTxConsumer) + slot.strides;
        fTxBufferTail = slot.bufferEnd;
        done++;
    }
    if (done) SetCqConsumer(&fTxCq);
    return done;
}

uint32_t
MlxEthRings::PollRx(uint32_t budget, Receive receive, void *context)
{
    uint32_t done = 0;
    while (done < budget) {
        uint8_t *cqe = NextCqe(&fRxCq);
        if (!cqe) break;
        done++;
        if (cqe[63] >> 4 != kCqeReceive) { counters.rx_errors++; CqeError("receive", cqe); continue; }
        const uint32_t length = be32(cqe + 44);
        const uint32_t slot = be16(cqe + 60) & ((1u << kLogRx) - 1);
        if (length > kBufferBytes) { counters.rx_errors++; continue; }
        counters.rx_packets++;
        counters.rx_bytes += length;
        /* Bits 6:4 of the header type are zero when there is no TCP or UDP. */
        const bool valid = (cqe[28] & kCqeIpOk) && (cqe[28] & kCqeTransportOk) && (cqe[29] >> 4 & 7);
        counters.rx_checksum += valid;
        receive(context, fRxBuffers.cpu + (uint64_t)slot * kBufferBytes, length, valid);
    }
    if (done) {
        /* The descriptors never change, so reposting is only a new count. */
        SetCqConsumer(&fRxCq);
        fRxProducer += done;
        mlxMemoryBarrier();
        Record(kRecordRq)[0] = OSSwapHostToBigInt32(fRxProducer & 0xffff);
    }
    return done;
}

uint32_t
MlxEthRings::PollEvents(bool *linkChanged)
{
    uint32_t done = 0;
    while (done < 1u << kLogEq) {
        const uint8_t *eqe = fEqRing.cpu + (fEqConsumer & ((1u << kLogEq) - 1)) * kEqBytes;
        if ((*(volatile const uint8_t *)(eqe + 63) & 1) != ((fEqConsumer >> kLogEq) & 1)) break;
        mlxDmaReadBarrier();
        fEqConsumer++;
        done++;
        switch (eqe[1]) {
        case MLX_EVENT_TYPE_COMPLETION: {
            const uint32_t number = be32(eqe + 56) & 0xffffff;
            if (number == fTxCq.number) fTxCq.armSequence++;
            if (number == fRxCq.number) fRxCq.armSequence++;
            break;
        }
        case MLX_EVENT_TYPE_PAGE_REQUEST:
            fHca->PageRequest(be16(eqe + 34), (int32_t)be32(eqe + 36));
            break;
        case MLX_EVENT_TYPE_PORT_STATE_CHANGE:
        case MLX_EVENT_TYPE_NIC_VPORT_CHANGE:
            *linkChanged = true;
            break;
        default:
            ETH_LOG("event 0x%02x subtype 0x%02x data 0x%08x", eqe[1], eqe[3], be32(eqe + 32));
        }
    }
    counters.events += done;
    return done;
}

void
MlxEthRings::ArmCq(Cq *cq)
{
    const uint32_t word = OSSwapHostToBigInt32((cq->armSequence & 3) << 28 | (cq->consumer & 0xffffff));
    Record(cq->doorbell)[1] = word;
    const uint32_t words[2] = { word, OSSwapHostToBigInt32(cq->number) };
    WriteUar64(MLX_CQ_DOORBELL, words);
}

/* Arming with the consumer index makes the device raise an event at once when
 * something arrived after the last poll. */
void
MlxEthRings::Arm()
{
    ArmCq(&fTxCq);
    ArmCq(&fRxCq);
    mlxMemoryBarrier();
    mlxMMIOWrite32BE(fPci, fBar, (uint64_t)fUar * kUarPageBytes + MLX_EQ_DOORBELL,
                     (fEqConsumer & 0xffffff) | fEq << 24);
}
