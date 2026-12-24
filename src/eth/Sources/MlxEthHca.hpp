/*
 * MlxEthHca.hpp: brings one ConnectX-6 Dx function up to INIT_HCA and back
 * down. The caller serializes every method.
 */
#ifndef MLXETH_HCA_HPP
#define MLXETH_HCA_HPP

#include <stdint.h>
#include <PCIDriverKit/IOPCIDevice.h>

#include "MlxPCIDriver.h"
#include "MlxCmd.hpp"
#include "MlxFwPages.hpp"
#include "MlxEthUCIO.h"

class MlxEthHca {
public:
    void          Attach(IOPCIDevice *pci, uint8_t bar);

    /* On failure Up undoes the steps that worked, so the state is down again
     * unless the function is quarantined. */
    kern_return_t Up();
    kern_return_t Down();
    bool          IsUp() const { return fInfo.state == MLXETH_HCA_UP; }

    void          GetInfo(struct mlxeth_hca *out);
    kern_return_t QueryCap(uint16_t type, uint16_t mode, uint8_t *cap);

    /* Runs a command and records its result for GetInfo. */
    kern_return_t Exec(uint32_t opcode, const void *in, uint32_t inSize,
                       void *out, uint32_t outSize);

    /* Firmware asks for pages with an event while the HCA is up. */
    void          PageRequest(uint16_t function, int32_t pages);

    kern_return_t QueryVport(uint8_t *state, struct mlxeth_net_counters *counters);

    /* The card fills in and verifies IP, TCP and UDP checksums. */
    bool          ChecksumOffload() const { return fChecksum; }

    const struct mlxeth_hca &Info() const { return fInfo; }
    MlxPCIDriver &Host() { return fHost; }

private:
    kern_return_t Simple(uint32_t opcode, uint8_t *out, uint32_t outSize);
    kern_return_t NegotiateIssi();
    kern_return_t GivePages(uint16_t mode, uint32_t *count);
    kern_return_t SetCaps();
    kern_return_t InitHca();
    kern_return_t DisableLocalLoopback();
    kern_return_t QueryIdentity();
    kern_return_t QueryOffloads();
    kern_return_t Stage(uint32_t stage, kern_return_t kr);
    bool          DevicePresent();
    void          SetBusMaster(bool enable);

    MlxPCIDriver      fHost;
    IOPCIDevice      *fPci = NULL;
    uint8_t           fBar = 0;
    MlxCmd           *fCmd = NULL;
    MlxFwPages       *fPages = NULL;
    bool              fEnabled = false;
    bool              fInitialized = false;
    bool              fChecksum = false;
    struct mlxeth_hca fInfo = {};
};

#endif
