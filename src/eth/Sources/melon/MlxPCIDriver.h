/*
 * MlxPCIDriver.h: the host object that MelonDMA's core sources expect.
 *
 * MlxCmd.cpp and MlxFwPages.cpp are compiled here unchanged from
 * ../dext/Sources/core. They include "MlxPCIDriver.h" and call a handful of
 * methods on it. In MlxRDMA.dext that is the generated driver class; here it
 * is this small class, so the Ethernet driver shares the command queue and
 * the page accounting without linking the RDMA driver.
 */
#ifndef MLXETH_MELON_HOST_H
#define MLXETH_MELON_HOST_H

#include <stdint.h>
#include <DriverKit/IOLib.h>
#include <PCIDriverKit/IOPCIDevice.h>

class MlxCmd;

class MlxPCIDriver {
public:
    void          Attach(IOPCIDevice *pci, uint8_t bar) { fPci = pci; fBar = bar; }
    void          SetCmd(MlxCmd *cmd) { fCmd = cmd; }

    IOPCIDevice  *GetPCI() const { return fPci; }
    uint8_t       GetBar0Index() const { return fBar; }

    kern_return_t Exec(uint32_t opcode, const void *in, uint32_t inSize,
                       void *out, uint32_t outSize, uint32_t timeoutMs);

    /* Set when firmware may still own host memory: a command timed out or its
     * delivery failed. Bus mastering goes off at once. Nothing is freed until
     * the function is reset or the process exits. */
    bool          DmaQuarantined() const { return __atomic_load_n(&fQuarantined, __ATOMIC_ACQUIRE); }
    void          EnterDmaQuarantine(uint32_t reason);
    void          RetainDmaUntilReset(void *memory, void *dma, uint32_t reason);
    uint32_t      QuarantineReason() const { return fReason; }

    void          NoteCommandTimeout(uint32_t opcode) { fTimedOutOpcode = opcode; }
    uint32_t      TimedOutOpcode() const { return fTimedOutOpcode; }

    /* Commands are polled: there is no command event to wait for. */
    uint64_t      CommandGeneration() const { return 0; }
    kern_return_t WaitCommandEvent(uint64_t, uint32_t, uint64_t *) { return kIOReturnNotReady; }
    kern_return_t ServicePageRequests() { return kIOReturnSuccess; }

private:
    IOPCIDevice  *fPci = NULL;
    MlxCmd       *fCmd = NULL;
    uint8_t       fBar = 0;
    bool          fQuarantined = false;
    uint32_t      fReason = 0;
    uint32_t      fTimedOutOpcode = 0;
};

#endif
