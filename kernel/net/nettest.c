/* G14: VM networking self-test.
 *
 * Runs as a kernel task after the scheduler starts so timer sleeps depend on
 * real interrupt delivery. The gate requires NIC detection, loopback delivery,
 * ARP resolution, an ICMP echo to the QEMU gateway, and a UDP echo from the
 * host (QEMU user-mode hostfwd to guest port 7).
 */

#include <net/nettest.h>

#ifndef NET_TEST
#define NET_TEST 0
#endif

#if NET_TEST

#include <net/net.h>
#include <net/ipv6.h>
#include <drivers/timer.h>
#include <drivers/serial.h>
#include <lib/string.h>
#include <stdint.h>

#define UDP_WAIT_SECONDS 30

static int failures;

static void check(const char* name, int ok) {
    serial_printf("[vm-network-test] %s %s\n", name, ok ? "PASS" : "FAIL");
    if (!ok) failures++;
}

void vm_network_selftest_task(void) {
    const net_info_t* nic = net_info();
    check("nic", nic->present && nic->link_up);

    if (!nic->present) {
        serial_puts("[vm-network-test] FAIL (no supported NIC)\n");
        for (;;) timer_sleep_ms(1000);
    }

    serial_printf("[vm-network-test] mac=%02x:%02x:%02x:%02x:%02x:%02x\n",
                  nic->mac[0], nic->mac[1], nic->mac[2], nic->mac[3],
                  nic->mac[4], nic->mac[5]);

    check("loopback", net_loopback_check() == 0);

    uint8_t gateway_mac[NET_MAC_LEN];
    int arp_ok = net_arp_resolve(net_info()->gateway, gateway_mac, 3000) == 0;
    check("arp", arp_ok);
    if (arp_ok) {
        serial_printf("[vm-network-test] gateway mac=%02x:%02x:%02x:%02x:%02x:%02x\n",
                      gateway_mac[0], gateway_mac[1], gateway_mac[2],
                      gateway_mac[3], gateway_mac[4], gateway_mac[5]);
    }

    uint32_t rtt = 0;
    int ping_ok = net_ping(net_info()->gateway, 3000, &rtt) == 0;
    check("icmp", ping_ok);
    if (ping_ok) {
        serial_printf("[vm-network-test] rtt=%u ms\n", (unsigned)rtt);
    }

    uint8_t parsed6[NET6_ADDR_LEN];
    int ipv6_config_ok = net6_ready() &&
        net6_parse_address("fec0::15", parsed6) == 0 &&
        memcmp(parsed6, net6_address(), NET6_ADDR_LEN) == 0;
    check("ipv6-config", ipv6_config_ok);

    /* The host harness sends a UDP datagram to QEMU's hostfwd port; the kernel
     * echoes it back from the built-in port-7 service. */
    uint64_t before = net_udp_echo_count();
    serial_puts("[vm-network-test] udp echo ready\n");
    uint64_t deadline = timer_get_ticks() + (uint64_t)UDP_WAIT_SECONDS * 100;
    while (timer_get_ticks() < deadline) {
        net_poll();
        if (net_udp_echo_count() > before) break;
        timer_sleep_ms(5);
    }
    check("udp", net_udp_echo_count() > before);

    serial_printf("[vm-network-test] %s\n", failures == 0 ? "PASS" : "FAIL");
    for (;;) {
        net_poll();
        timer_sleep_ms(100);
    }
}

#else

void vm_network_selftest_task(void) {
}

#endif
