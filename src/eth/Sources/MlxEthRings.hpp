/*
 * MlxEthRings.hpp: one send queue, one receive queue and the event queue they
 * share. Packets are copied through buffers this class owns, so the device
 * never holds an address of a packet that belongs to macOS.
 *
 * Create, Destroy and FreeMemory run with the data path stopped. Every other
 * method belongs to the data path and must run on one dispatch queue.
 */
#ifndef MLXETH_RINGS_HPP
#define MLXETH_RINGS_HPP

#include <stdint.h>
#include <DriverKit/IOBufferMemoryDescriptor.h>
#include <DriverKit/IODMACommand.h>
#include <PCIDriverKit/IOPCIDevice.h>

#include "MlxEthHca.hpp"
#include "MlxEthUCIO.h"

struct MlxEthDma {
    IOBufferMemoryDescriptor *mem;
    IODMACommand             *dma;
    uint8_t                  *cpu;
    uint64_t                  iova;
    uint64_t                  bytes;
};

class MlxEthRings {
public:
    enum { kBufferBytes = 2048, kMinFrameBytes = 60, kMaxSendBytes = 65536 };
    /* For TxPost: checksums the card has to fill in. */
    enum { kChecksumIp = 1, kChecksumTransport = 2 };
    typedef void (*Receive)(void *context, const uint8_t *frame, uint32_t length, bool checksumValid);

    kern_return_t Create(MlxEthHca *hca, IOPCIDevice *pci, uint8_t bar, uint32_t vector, uint32_t offloadsOff);

    /* False when firmware did not confirm a destroy. The caller then has to
     * tear the HCA down before FreeMemory. */
    bool          Destroy();
    void          FreeMemory();

    uint32_t      Offloads() const { return counters.offloads; }

    /* How many frames of any size and kind can be posted now. */
    uint32_t      TxSpace() const;

    /* With a nonzero mss the frame is one large TCP send of up to
     * kMaxSendBytes, which the card cuts into segments of mss bytes. */
    bool          TxPost(const uint8_t *frame, uint32_t length, uint32_t checksums, uint32_t mss);
    void          TxKick();
    uint32_t      PollTx();
    uint32_t      PollRx(uint32_t budget, Receive receive, void *context);

    /* Returns the number of events and sets *linkChanged on a port event. */
    uint32_t      PollEvents(bool *linkChanged);
    void          Arm();

    struct mlxeth_net_counters counters = {};

private:
    struct Cq {
        MlxEthDma ring;
        uint32_t  number, consumer, logSize, armSequence, doorbell;
    };
    enum { kMaxObjects = 20, kLogTx = 10, kLogTxBuffer = 22 };
    struct TxSlot { uint32_t strides, bufferEnd; };

    kern_return_t Allocate(MlxEthDma *d, uint64_t bytes);
    void          Release(MlxEthDma *d);
    kern_return_t Make(uint32_t opcode, uint8_t *in, uint32_t inSize, uint32_t destroyOpcode, uint32_t *id);
    kern_return_t Run(uint32_t opcode, uint8_t *in, uint32_t inSize);
    kern_return_t MakeKey();
    kern_return_t MakeEq(uint32_t vector);
    kern_return_t MakeCq(Cq *cq, uint32_t logSize, uint32_t doorbell);
    kern_return_t MakeSend();
    kern_return_t MakeReceive();
    kern_return_t MakeSteering();
    void          Pages(uint8_t *list, const MlxEthDma &d);
    uint8_t      *NextCqe(Cq *cq);
    void          SetCqConsumer(Cq *cq);
    void          ArmCq(Cq *cq);
    void          CqeError(const char *side, const uint8_t *cqe);
    volatile uint32_t *Record(uint32_t slot) { return (volatile uint32_t *)(fRecords.cpu + slot * 64); }
    uint64_t      RecordAddress(uint32_t slot) const { return fRecords.iova + slot * 64; }
    void          WriteUar64(uint32_t offset, const uint32_t words[2]);

    MlxEthHca   *fHca = NULL;
    IOPCIDevice *fPci = NULL;
    uint8_t      fBar = 0;

    struct { uint32_t destroyOpcode, id; } fObjects[kMaxObjects] = {};
    uint32_t     fObjectCount = 0;

    MlxEthDma    fRecords = {}, fEqRing = {}, fSqRing = {}, fRqRing = {}, fTxBuffers = {}, fRxBuffers = {};
    Cq           fTxCq = {}, fRxCq = {};
    uint32_t     fUar = 0, fPd = 0, fTd = 0, fKey = 0;
    uint32_t     fEq = 0, fEqConsumer = 0;
    uint32_t     fSq = 0, fTis = 0, fRq = 0, fTir = 0, fTable = 0, fGroup = 0;
    /* The producer and consumer count 64-byte strides; a send takes one to
     * three. Its bytes sit in one piece in fTxBuffers, used as a ring. */
    TxSlot       fTxSlots[1 << kLogTx] = {};
    uint32_t     fTxProducer = 0, fTxConsumer = 0, fTxRung = 0, fTxLast = 0, fTxUnsignaled = 0;
    uint32_t     fTxBufferHead = 0, fTxBufferTail = 0;
    uint32_t     fRxProducer = 0;
};

#endif
