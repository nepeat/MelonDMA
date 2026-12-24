/* mlxethctl: command-line client for MlxEth.dext. */
#include <IOKit/IOKitLib.h>
#include <CoreFoundation/CoreFoundation.h>
#include <mach/mach_error.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "MlxEthUCIO.h"

static int probe(io_connect_t c, struct mlxeth_probe *p)
{
    size_t n = sizeof(*p);
    kern_return_t kr = IOConnectCallStructMethod(c, kMlxEthProbe, NULL, 0, p, &n);
    if (kr || n != sizeof(*p) || p->abi != MLXETH_ABI) {
        fprintf(stderr, "probe failed: 0x%x %s\n", kr, mach_error_string(kr));
        return -1;
    }
    return 0;
}

static void print_probe(const struct mlxeth_probe *p)
{
    printf("function %u  %04x:%04x sub %04x:%04x rev %u  BAR0 %llu MiB\n", p->function,
           p->vendor_id, p->device_id, p->subsystem_vendor_id, p->subsystem_id,
           p->revision_id, p->bar_size >> 20);
    printf("  pci command       0x%04x at start, 0x%04x now; link x%u gen%u; MSI-X %u vectors, control 0x%04x; read request %u bytes\n",
           p->pci_command_at_start, p->pci_command, (p->link_status >> 4) & 0x3f,
           p->link_status & 0xf, (p->msix_control & 0x7ff) + 1u, p->msix_control,
           128u << (p->device_control >> 12 & 7));
    printf("  firmware          %u.%u.%04u\n", p->fw_rev & 0xffff, p->fw_rev >> 16, p->cmdif_fw_sub & 0xffff);
    printf("  command interface rev %u, queue log_size %u log_stride %u, address %08x:%08x\n",
           p->cmdif_fw_sub >> 16, (p->cmdq_addr_l_sz >> 4) & 0xf, p->cmdq_addr_l_sz & 0xf,
           p->cmdq_addr_h, p->cmdq_addr_l_sz & 0xfffff000u);
    printf("  initializing      %u (raw 0x%08x), nic_interface %u supported 0x%x, embedded_cpu %u\n",
           p->initializing >> 31, p->initializing, (p->cmdq_addr_l_sz >> 8) & 3,
           (p->initializing >> 24) & 7, (p->initializing >> 23) & 1);
    printf("  health            syndrome 0x%02x ext 0x%04x severity 0x%08x counter 0x%08x\n",
           (p->health_synd >> 16) & 0xff, p->health_synd & 0xffff, p->health_severity, p->health_counter);
    printf("  health buffer     fw_ver 0x%08x hw_id 0x%08x time %u exit_ptr 0x%08x callra 0x%08x\n",
           p->health_fw_ver, p->health_hw_id, p->health_time, p->assert_exit_ptr, p->assert_callra);
    printf("  timeouts          cmd_exec 0x%08x cmd_q_init 0x%08x\n", p->cmd_exec_to, p->cmd_q_init_to);
    double mhz = p->timer_host_ns ? (double)(p->timer1 - p->timer0) * 1000.0 / (double)p->timer_host_ns : 0;
    printf("  internal timer    0x%llx then 0x%llx, about %.1f MHz\n", p->timer0, p->timer1, mhz);
}

static const char *stage_name(uint32_t s)
{
    static const char *names[] = { "none", "device check", "command queue", "ENABLE_HCA", "ISSI",
        "boot pages", "SET_HCA_CAP", "init pages", "INIT_HCA", "loopback off", "identity queries", "done" };
    return s < sizeof(names) / sizeof(names[0]) ? names[s] : "?";
}

static uint32_t offloads_off;

static int status_call(io_connect_t c, uint32_t selector, uint64_t generation, const char *what)
{
    struct mlxeth_req r = { MLXETH_ABI, offloads_off, generation };
    struct mlxeth_status st = { 0, 0 };
    size_t n = sizeof(st);
    kern_return_t kr = IOConnectCallStructMethod(c, selector, &r, sizeof(r), &st, &n);
    printf("  %s: %s (call 0x%x, status 0x%x)\n", what, !kr && !st.status ? "ok" : "FAILED", kr, st.status);
    return kr || st.status;
}

static int print_hca(io_connect_t c, uint64_t generation)
{
    struct mlxeth_req r = { MLXETH_ABI, 0, generation };
    struct mlxeth_hca h;
    size_t n = sizeof(h);
    kern_return_t kr = IOConnectCallStructMethod(c, kMlxEthGetHca, &r, sizeof(r), &h, &n);
    if (kr) { fprintf(stderr, "  hca query failed: 0x%x\n", kr); return 1; }
    static const char *states[] = { "down", "up", "QUARANTINED" };
    printf("  HCA %s, last stage: %s\n", h.state < 3 ? states[h.state] : "?", stage_name(h.stage));
    if (h.failed_stage)
        printf("  failed at %s: 0x%x, opcode 0x%x fw_status %u syndrome 0x%x delivery %u\n",
               stage_name(h.failed_stage), h.failed_status, h.failed_opcode, h.failed_fw_status,
               h.failed_syndrome, h.failed_delivery);
    if (h.quarantine_reason) printf("  quarantine reason 0x%08x\n", h.quarantine_reason);
    printf("  ISSI %u (supported 0x%x), sw_owner_id %u\n", h.issi, h.issi_supported, h.sw_owner_id);
    printf("  pages: %u boot, %u init, %u with firmware now; last teardown %u of %u returned\n",
           h.boot_pages, h.init_pages, h.fw_owned_pages, h.pages_returned, h.pages_requested);
    printf("  commands %u, slowest 0x%x at %u us\n", h.commands, h.slowest_opcode, h.slowest_us);
    if (h.board_id[0])
        printf("  board %.16s, MAC %02x:%02x:%02x:%02x:%02x:%02x, vport MTU %u, inline mode %u, "
               "vport admin %u oper %u\n", h.board_id, h.mac[0], h.mac[1], h.mac[2], h.mac[3],
               h.mac[4], h.mac[5], h.vport_mtu, h.min_inline_mode, h.vport_admin_state, h.vport_state);
    return h.state == MLXETH_HCA_QUARANTINED;
}

static uint64_t bits(const uint8_t *b, uint32_t off, uint32_t width)
{
    uint64_t v = 0;
    for (uint32_t i = off; i < off + width; i++) v = v << 1 | ((b[i / 8] >> (7 - i % 8)) & 1);
    return v;
}

struct field { const char *name; uint32_t off, width; };

static const struct field general_fields[] = {
    { "vhca_id", 0x30, 16 }, { "log_max_qp_sz", 0x88, 8 }, { "log_max_qp", 0x9b, 5 },
    { "log_max_cq_sz", 0xc8, 8 }, { "log_max_cq", 0xdb, 5 }, { "log_max_eq_sz", 0xe0, 8 },
    { "log_max_mkey", 0xea, 6 }, { "fast_teardown", 0xfb, 1 }, { "log_max_eq", 0xfc, 4 },
    { "force_teardown", 0x110, 1 }, { "release_all_pages", 0x145, 1 }, { "cache_line_128byte", 0x164, 1 },
    { "vport_group_manager", 0x1a0, 1 }, { "nic_flow_table", 0x1a6, 1 }, { "eswitch_manager", 0x1a7, 1 },
    { "port_type", 0x1b6, 2 }, { "num_ports", 0x1b8, 8 }, { "cqe_version", 0x1fc, 4 },
    { "eth_net_offloads", 0x21b, 1 }, { "roce", 0x21c, 1 }, { "uar_4k", 0x240, 1 }, { "uar_sz", 0x24a, 6 },
    { "log_pg_sz", 0x258, 8 }, { "bf", 0x260, 1 }, { "log_bf_reg_size", 0x26b, 5 },
    { "max_wqe_sz_sq", 0x290, 16 }, { "max_wqe_sz_rq", 0x2b0, 16 },
    { "log_max_transport_domain", 0x323, 5 }, { "log_max_pd", 0x32b, 5 },
    { "log_max_rq", 0x363, 5 }, { "log_max_sq", 0x36b, 5 }, { "log_max_tir", 0x373, 5 },
    { "log_max_tis", 0x37b, 5 }, { "log_max_wq_sz", 0x3db, 5 }, { "log_min_stride_sz_rq", 0x3ab, 5 },
    { "log_min_stride_sz_sq", 0x3bb, 5 }, { "disable_local_lb_uc", 0x3e1, 1 },
    { "log_max_current_mc_list", 0x3f3, 5 }, { "log_max_current_uc_list", 0x3fb, 5 },
    { "sq_ts_format", 0x440, 2 }, { "rq_ts_format", 0x442, 2 }, { "steering_format_version", 0x444, 4 },
    { "max_num_eqs", 0x470, 16 }, { "log_uar_page_sz", 0x490, 16 },
    { "device_frequency_khz", 0x4e0, 32 }, { "sw_owner_id", 0x61e, 1 }, { NULL, 0, 0 } };
static const struct field ethernet_fields[] = {
    { "csum_cap", 0x00, 1 }, { "vlan_cap", 0x01, 1 }, { "max_lso_cap", 0x0b, 5 },
    { "wqe_inline_mode", 0x12, 2 }, { "swp", 0x20, 1 }, { NULL, 0, 0 } };
/* flow_table_nic_cap: properties of the receive table start at 0x200 */
static const struct field flow_fields[] = {
    { "nic_rx.ft_support", 0x200, 1 }, { "nic_rx.modify_root", 0x204, 1 },
    { "nic_rx.log_max_ft_size", 0x222, 6 }, { "nic_rx.max_ft_level", 0x238, 8 },
    { "nic_rx.log_max_ft_num", 0x278, 8 }, { "nic_rx.log_max_destination", 0x298, 8 },
    { "nic_rx.log_max_flow", 0x2b8, 8 }, { NULL, 0, 0 } };

static int print_caps(io_connect_t c, uint64_t generation, bool raw)
{
    static const struct { const char *name; uint16_t type; const struct field *fields; } pages[] = {
        { "general", 0, general_fields }, { "ethernet offloads", 1, ethernet_fields },
        { "flow table", 7, flow_fields } };
    for (unsigned p = 0; p < 3; p++) {
        uint8_t cap[2][MLXETH_CAP_WINDOW];
        for (uint16_t mode = 0; mode < 2; mode++) {
            struct mlxeth_cap_req r = { { MLXETH_ABI, 0, generation }, pages[p].type, mode, 0 };
            struct mlxeth_cap o;
            size_t n = sizeof(o);
            kern_return_t kr = IOConnectCallStructMethod(c, kMlxEthGetCap, &r, sizeof(r), &o, &n);
            if (kr || o.status) {
                fprintf(stderr, "  %s capabilities failed: 0x%x 0x%x\n", pages[p].name, kr, o.status);
                return 1;
            }
            memcpy(cap[mode], o.data, sizeof(o.data));
        }
        printf("  %s capabilities (current / maximum)\n", pages[p].name);
        for (const struct field *f = pages[p].fields; f->name; f++)
            printf("    %-26s %llu / %llu\n", f->name, bits(cap[1], f->off, f->width),
                   bits(cap[0], f->off, f->width));
        for (unsigned i = 0; raw && i < 256; i += 16) {
            printf("    %03x:", i);
            for (unsigned j = 0; j < 16; j++) printf(" %02x", cap[1][i + j]);
            printf("\n");
        }
    }
    return 0;
}

static int print_net(io_connect_t c, uint64_t generation)
{
    struct mlxeth_req r = { MLXETH_ABI, 0, generation };
    struct mlxeth_net s = {0};
    size_t n = sizeof(s);
    kern_return_t kr = IOConnectCallStructMethod(c, kMlxEthGetNet, &r, sizeof(r), &s, &n);
    if (kr) { fprintf(stderr, "  net query failed: 0x%x\n", kr); return 1; }
    const struct mlxeth_net_counters *k = &s.counters;
    if (!s.up) { printf("  no network interface\n"); return 0; }
    printf("  interface %.16s: %s, link %s, interrupt index %u\n", s.name[0] ? s.name : "(unnamed)",
           s.enabled ? "enabled" : "disabled", s.link ? "up" : "down", s.interrupt_index);
    printf("  interrupts %llu, events %llu\n", k->interrupts, k->events);
    printf("  sent %llu packets %llu bytes, %llu errors, %llu dropped, ring full %llu times\n",
           k->tx_packets, k->tx_bytes, k->tx_errors, k->tx_dropped, k->tx_full);
    printf("  received %llu packets %llu bytes, %llu errors, %llu without a buffer\n",
           k->rx_packets, k->rx_bytes, k->rx_errors, k->rx_no_buffer);
    printf("  offloads: checksum %s, TSO %s; checksums done by the card: %llu sent, %llu received; %llu large sends\n",
           k->offloads & MLXETH_OFFLOAD_CHECKSUM ? "on" : "off", k->offloads & MLXETH_OFFLOAD_TSO ? "on" : "off",
           k->tx_checksum, k->rx_checksum, k->tx_tso);
    printf("  card counted in  %llu unicast %llu multicast %llu broadcast %llu errors\n",
           k->vport_rx_unicast, k->vport_rx_multicast, k->vport_rx_broadcast, k->vport_rx_errors);
    printf("  card counted out %llu unicast %llu multicast %llu broadcast %llu errors\n",
           k->vport_tx_unicast, k->vport_tx_multicast, k->vport_tx_broadcast, k->vport_tx_errors);
    if (k->last_error) printf("  last completion error: vendor 0x%02x syndrome 0x%02x\n",
                              k->last_error >> 8 & 0xff, k->last_error & 0xff);
    return 0;
}

int main(int argc, char **argv)
{
    static const char *commands[] = { "probe", "hca", "up", "caps", "rawcaps", "down", "netup", "net", "netdown", "detach", NULL };
    const char *cmd = argc > 1 ? argv[1] : "probe";
    int want = -1, known = 0;
    if (argc > 3 && !strcmp(argv[2], "-f")) want = atoi(argv[3]);
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--no-checksum")) offloads_off |= MLXETH_OFFLOAD_CHECKSUM;
        if (!strcmp(argv[i], "--no-tso")) offloads_off |= MLXETH_OFFLOAD_TSO;
        if (!strcmp(argv[i], "--no-large-reads")) offloads_off |= MLXETH_LARGE_READS;
    }
    for (int i = 0; commands[i]; i++) known |= !strcmp(cmd, commands[i]);
    if (!known) {
        fprintf(stderr, "usage: mlxethctl probe|hca|up|caps|rawcaps|down|netup|net|netdown|detach [-f function]\n"
                        "  probe, hca  read only\n"
                        "  up          command queue, ENABLE_HCA, pages, INIT_HCA\n"
                        "  caps        query capabilities (needs up)\n"
                        "  down        TEARDOWN_HCA, pages back, DISABLE_HCA\n"
                        "  netup       up if needed, then queues and a network interface\n"
                        "              --no-checksum or --no-tso leaves an offload off; no checksum means no TSO\n"
                        "              --no-large-reads keeps the PCIe read request size macOS chose\n"
                        "  net         interface name and counters\n"
                        "  netdown     remove the interface and its queues\n"
                        "  detach      stop this driver instance so a new version can load\n");
        return 2;
    }
    CFMutableDictionaryRef match = IOServiceMatching("IOUserService");
    CFMutableDictionaryRef props = CFDictionaryCreateMutable(NULL, 0,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFDictionarySetValue(props, CFSTR("IOUserClass"), CFSTR("MlxEthDriver"));
    CFDictionarySetValue(match, CFSTR(kIOPropertyMatchKey), props);
    CFRelease(props);
    io_iterator_t it = 0;
    kern_return_t kr = IOServiceGetMatchingServices(kIOMainPortDefault, match, &it);
    if (kr) { fprintf(stderr, "matching failed: 0x%x\n", kr); return 1; }
    int seen = 0, bad = 0;
    for (io_service_t s; (s = IOIteratorNext(it)); IOObjectRelease(s)) {
        io_connect_t c = 0;
        kr = IOServiceOpen(s, mach_task_self(), 0, &c);
        if (kr) { fprintf(stderr, "open failed: 0x%x %s\n", kr, mach_error_string(kr)); bad = 1; continue; }
        struct mlxeth_probe p;
        if (probe(c, &p)) { bad = 1; IOServiceClose(c); continue; }
        if (want >= 0 && p.function != want) { IOServiceClose(c); continue; }
        seen++;
        if (!strcmp(cmd, "probe")) print_probe(&p);
        else printf("function %u\n", p.function);
        if (!strcmp(cmd, "detach")) bad |= status_call(c, kMlxEthDetach, p.generation, "detach");
        if (!strcmp(cmd, "up")) bad |= status_call(c, kMlxEthUp, p.generation, "up");
        if (!strcmp(cmd, "down")) bad |= status_call(c, kMlxEthDown, p.generation, "down");
        if (!strcmp(cmd, "netup")) bad |= status_call(c, kMlxEthNetUp, p.generation, "netup");
        if (!strcmp(cmd, "netdown")) bad |= status_call(c, kMlxEthNetDown, p.generation, "netdown");
        if (!strcmp(cmd, "net") || !strcmp(cmd, "netup")) bad |= print_net(c, p.generation);
        if (!strcmp(cmd, "up") || !strcmp(cmd, "down") || !strcmp(cmd, "hca"))
            bad |= print_hca(c, p.generation);
        if (!strcmp(cmd, "caps") || !strcmp(cmd, "rawcaps"))
            bad |= print_caps(c, p.generation, !strcmp(cmd, "rawcaps"));
        IOServiceClose(c);
    }
    IOObjectRelease(it);
    if (!seen) { fprintf(stderr, "no MlxEth driver found\n"); return 1; }
    return bad;
}
