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
    kMlxEthUp,          /* command queue and HCA bring-up */
    kMlxEthDown,        /* HCA teardown */
    kMlxEthGetHca,      /* bring-up result and identity */
    kMlxEthGetCap,      /* one window of a capability page, while up */
    kMlxEthNetUp,       /* HCA if needed, queues and a network interface */
    kMlxEthNetDown,     /* removes the interface and its queues, not the HCA */
    kMlxEthGetNet,      /* interface name and counters */
    kMlxEthMethodCount
};

/* The card fills in and verifies checksums, and cuts large TCP sends into frames.
 * Large reads let it ask for 4096 bytes of host memory at a time. */
enum { MLXETH_OFFLOAD_CHECKSUM = 1, MLXETH_OFFLOAD_TSO = 2, MLXETH_LARGE_READS = 4 };

struct mlxeth_req {
    uint32_t abi;
    uint32_t offloads_off;      /* kMlxEthNetUp: features to leave off, for comparison */
    uint64_t generation;
};

struct mlxeth_status {
    uint32_t status;    /* IOReturn */
    uint32_t reserved;
};

enum { MLXETH_HCA_DOWN = 0, MLXETH_HCA_UP, MLXETH_HCA_QUARANTINED };

enum {
    MLXETH_STAGE_NONE = 0,
    MLXETH_STAGE_DEVICE,
    MLXETH_STAGE_CMDQ,
    MLXETH_STAGE_ENABLE,
    MLXETH_STAGE_ISSI,
    MLXETH_STAGE_BOOT_PAGES,
    MLXETH_STAGE_SET_CAPS,
    MLXETH_STAGE_INIT_PAGES,
    MLXETH_STAGE_INIT,
    MLXETH_STAGE_VPORT,
    MLXETH_STAGE_IDENTITY,
    MLXETH_STAGE_DONE
};

struct mlxeth_hca {
    uint32_t state, stage;
    uint32_t failed_stage, failed_status, failed_opcode, failed_syndrome;
    uint32_t failed_fw_status, failed_delivery;
    uint32_t issi, issi_supported;
    uint32_t boot_pages, init_pages, fw_owned_pages;
    uint32_t pages_requested, pages_returned;   /* last teardown */
    uint32_t commands, slowest_opcode, slowest_us;
    uint32_t quarantine_reason, sw_owner_id;
    char     board_id[16];                      /* PSID, not terminated */
    uint8_t  mac[6];
    uint16_t vport_mtu;
    uint8_t  min_inline_mode, vport_admin_state, vport_state, reserved;
};

#define MLXETH_CAP_WINDOW 1024u

struct mlxeth_cap_req {
    struct mlxeth_req h;
    uint16_t type;      /* MlxP1CapType and later mlx5 capability types */
    uint16_t mode;      /* 0 maximum, 1 current */
    uint32_t offset;    /* bytes, a multiple of the window */
};

struct mlxeth_cap {
    uint32_t status, fw_syndrome;
    uint8_t  data[MLXETH_CAP_WINDOW];
};

struct mlxeth_net_counters {
    uint64_t interrupts, events;
    uint64_t tx_packets, tx_bytes, tx_errors, tx_dropped, tx_full;
    uint64_t rx_packets, rx_bytes, rx_errors, rx_no_buffer;
    uint64_t vport_rx_unicast, vport_rx_multicast, vport_rx_broadcast, vport_rx_errors;
    uint64_t vport_tx_unicast, vport_tx_multicast, vport_tx_broadcast, vport_tx_errors;
    uint32_t last_error;        /* vendor syndrome << 8 | syndrome */
    uint32_t reserved;
    uint64_t tx_checksum, rx_checksum;  /* packets whose checksums the card handled */
    uint64_t tx_tso;            /* sends the card cut into frames */
    uint32_t offloads, reserved2;
};

struct mlxeth_net {
    uint32_t up, enabled, link, interrupt_index;
    char     name[16];
    struct mlxeth_net_counters counters;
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
