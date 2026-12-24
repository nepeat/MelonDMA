/* mlxethctl: command-line client for MlxEth.dext. */
#include <IOKit/IOKitLib.h>
#include <CoreFoundation/CoreFoundation.h>
#include <mach/mach_error.h>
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
    printf("  pci command       0x%04x at start, 0x%04x now; link x%u gen%u; MSI-X %u vectors, control 0x%04x\n",
           p->pci_command_at_start, p->pci_command, (p->link_status >> 4) & 0x3f,
           p->link_status & 0xf, (p->msix_control & 0x7ff) + 1u, p->msix_control);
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

int main(int argc, char **argv)
{
    const char *cmd = argc > 1 ? argv[1] : "probe";
    int want = -1;
    if (argc > 3 && !strcmp(argv[2], "-f")) want = atoi(argv[3]);
    if (strcmp(cmd, "probe") && strcmp(cmd, "detach")) {
        fprintf(stderr, "usage: mlxethctl [probe|detach] [-f function]\n");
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
        else {
            struct mlxeth_req r = { MLXETH_ABI, 0, p.generation };
            struct mlxeth_status st = { 0, 0 };
            size_t n = sizeof(st);
            kr = IOConnectCallStructMethod(c, kMlxEthDetach, &r, sizeof(r), &st, &n);
            printf("function %u detach: call 0x%x status 0x%x\n", p.function, kr, st.status);
        }
        IOServiceClose(c);
    }
    IOObjectRelease(it);
    if (!seen) { fprintf(stderr, "no MlxEth driver found\n"); return 1; }
    return bad;
}
