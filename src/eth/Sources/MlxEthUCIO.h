/*
 * MlxEthUCIO.h: user-client ABI shared by MlxEth.dext and mlxethctl.
 *
 * Fixed-width fields only. Every request starts with mlxeth_req; the
 * generation changes each time the driver starts.
 */
#ifndef MLXETH_UCIO_H
#define MLXETH_UCIO_H

#include <stdint.h>

#define MLXETH_ABI 1u

enum {
    kMlxEthProbe = 0,   /* read-only: PCI config and initialization segment */
    kMlxEthDetach,      /* terminate this driver instance */
    kMlxEthMethodCount
};

struct mlxeth_req {
    uint32_t abi;
    uint32_t reserved;
    uint64_t generation;
};

struct mlxeth_status {
    uint32_t status;    /* IOReturn */
    uint32_t reserved;
};

struct mlxeth_probe {
    uint32_t abi;
    uint32_t reserved0;
    uint64_t generation;
    /* PCI configuration space */
    uint16_t vendor_id, device_id, subsystem_vendor_id, subsystem_id;
    uint8_t  revision_id, bus, device, function;
    uint16_t pci_command_at_start, pci_command;
    uint16_t link_status, device_control;
    uint16_t msix_control, reserved1;
    uint64_t bar_size;
    /* Initialization segment, host byte order */
    uint32_t fw_rev;             /* minor << 16 | major */
    uint32_t cmdif_fw_sub;       /* command interface revision << 16 | subminor */
    uint32_t cmdq_addr_h, cmdq_addr_l_sz;
    uint32_t initializing;
    uint32_t assert_var[6];
    uint32_t assert_exit_ptr, assert_callra;
    uint32_t health_time, health_fw_ver, health_hw_id;
    uint32_t health_severity;    /* raw word at +0x238 */
    uint32_t health_synd;        /* raw word at +0x23c */
    uint32_t cmd_exec_to, cmd_q_init_to;
    uint32_t health_counter;
    uint64_t timer0, timer1;     /* internal timer, read twice */
    uint64_t timer_host_ns;      /* host time between the two reads */
};

#endif
