#ifndef NET_NET_H
#define NET_NET_H

#include <stdint.h>
#include <stddef.h>

/*
 * G14 minimal IPv4 networking.
 *
 * Scope: one e1000 adapter, static configuration, Ethernet/ARP, IPv4, ICMP
 * echo, and UDP. There is no TCP, DHCP, DNS, IPv6, fragmentation/reassembly,
 * socket ABI, or background receive task; callers drive reception with
 * net_poll(). This is a kernel diagnostic path, not a general network stack.
 */

#define NET_IP(a, b, c, d) \
    (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | \
     ((uint32_t)(c) << 8) | (uint32_t)(d))

#define NET_MAC_LEN       6
#define NET_MTU           1500
#define NET_FRAME_MAX     2048
#define NET_UDP_ECHO_PORT 7

/* Static profile matching QEMU user-mode networking (`-netdev user`). */
#define NET_DEFAULT_IP      NET_IP(10, 0, 2, 15)
#define NET_DEFAULT_NETMASK NET_IP(255, 255, 255, 0)
#define NET_DEFAULT_GATEWAY NET_IP(10, 0, 2, 2)

/* UDP service callback. `src_mac` is NULL for looped-back datagrams. */
typedef void (*net_udp_handler_t)(uint32_t src_ip, uint16_t src_port,
                                  uint16_t dst_port, const uint8_t src_mac[6],
                                  const void* data, uint16_t len);

typedef struct {
    int present;
    int link_up;
    uint8_t mac[NET_MAC_LEN];
    uint32_t ip;
    uint32_t netmask;
    uint32_t gateway;
    uint64_t rx_packets;
    uint64_t tx_packets;
    uint64_t rx_errors;
    uint64_t tx_errors;
    uint64_t arp_requests;
    uint64_t arp_replies;
    uint64_t icmp_requests;
    uint64_t icmp_replies;
    uint64_t udp_datagrams;
} net_info_t;

/* Probe and configure the adapter. Optional: returns 0 when networking is
 * usable, -1 when no supported NIC exists. Never blocks boot. */
int net_init(void);

int net_present(void);
const net_info_t* net_info(void);

/* Drain the receive ring and dispatch packets. Callers that expect traffic
 * (ping, test tasks, shell commands) must call this, typically in a loop with
 * timer_sleep_ms(). */
void net_poll(void);

int net_udp_register(uint16_t port, net_udp_handler_t handler);
int net_udp_unregister(uint16_t port);

/* ARP-resolve `ip` (or its gateway) and send one UDP datagram. Loopback or
 * local destinations are delivered directly without touching the hardware. */
int net_send_udp(uint32_t dst_ip, uint16_t dst_port, uint16_t src_port,
                 const void* payload, uint16_t len);

/* Resolve an IPv4 address to a MAC address. */
int net_arp_resolve(uint32_t ip, uint8_t mac_out[NET_MAC_LEN],
                    uint32_t timeout_ms);

/* Send one ICMP echo request and wait for the matching reply.
 * Returns 0 and stores the round-trip time in milliseconds on success. */
int net_ping(uint32_t dst_ip, uint32_t timeout_ms, uint32_t* rtt_ms);

/* Local UDP loopback check used by the gate. */
int net_loopback_check(void);

/* Number of UDP datagrams echoed by the built-in port-7 service. */
uint64_t net_udp_echo_count(void);

/* Parse/format dotted-quad addresses for the shell. */
int net_parse_ipv4(const char* text, uint32_t* out);
void net_format_ipv4(uint32_t ip, char* buffer, size_t size);

#endif
