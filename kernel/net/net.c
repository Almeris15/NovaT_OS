/* G14: minimal IPv4 stack over the e1000 driver.
 *
 * Supported: Ethernet II, ARP request/reply, IPv4 without options or
 * fragmentation, ICMP echo request/reply, and UDP with checksum validation.
 * Reception is polled; there is no socket layer or background receive task.
 */

#include <net/net.h>
#include <net/ipv6.h>
#include <drivers/e1000.h>
#include <drivers/serial.h>
#include <drivers/timer.h>
#include <lib/string.h>
#include <task/io_lock.h>

#define ETH_HDR_LEN   14
#define IPV4_HDR_LEN  20
#define UDP_HDR_LEN   8
#define ARP_PKT_LEN   28
#define ICMP_HDR_LEN  8

#define ETH_TYPE_IPV4 0x0800
#define ETH_TYPE_ARP  0x0806
#define ETH_TYPE_IPV6 0x86DD

#define IP_PROTO_ICMP 1
#define IP_PROTO_UDP  17

#define NET_ARP_ENTRIES 4
#define NET_UDP_SERVICES 4

#define NET_LOOPBACK_TEST_PORT 40000
#define NET_LOOPBACK_SOURCE_PORT 40001

typedef struct {
    uint32_t ip;
    uint8_t mac[NET_MAC_LEN];
    int valid;
} arp_entry_t;

typedef struct {
    uint16_t port;
    net_udp_handler_t handler;
} udp_service_t;

static net_info_t info;
static int net_initialized;
static int net_polling;

static arp_entry_t arp_cache[NET_ARP_ENTRIES];
static udp_service_t udp_services[NET_UDP_SERVICES];

static uint8_t tx_frame[NET_FRAME_MAX];
static uint8_t rx_frame[NET_FRAME_MAX];
static uint8_t udp_build[NET_FRAME_MAX];
static uint8_t icmp_build[NET_FRAME_MAX];

static uint16_t ip_ident;
static uint16_t ping_ident;
static uint16_t ping_seq;
static volatile int ping_reply;
static uint64_t ping_sent_ticks;
static uint64_t ping_rtt_ticks;

static uint64_t echo_count;
static uint8_t loopback_data[128];
static uint16_t loopback_len;
static int loopback_seen;

static uint16_t read_be16(const void* ptr) {
    const uint8_t* p = (const uint8_t*)ptr;
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t read_be32(const void* ptr) {
    const uint8_t* p = (const uint8_t*)ptr;
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void write_be16(void* ptr, uint16_t value) {
    uint8_t* p = (uint8_t*)ptr;
    p[0] = (uint8_t)(value >> 8);
    p[1] = (uint8_t)(value & 0xFF);
}

static void write_be32(void* ptr, uint32_t value) {
    uint8_t* p = (uint8_t*)ptr;
    p[0] = (uint8_t)(value >> 24);
    p[1] = (uint8_t)(value >> 16);
    p[2] = (uint8_t)(value >> 8);
    p[3] = (uint8_t)(value & 0xFF);
}

/* Internet checksum helpers. Words are assembled in network (big-endian)
 * order and carry-folded; csum_verify() succeeds when the result is 0xFFFF. */
static uint32_t csum_partial(uint32_t sum, const void* data, uint32_t len) {
    const uint8_t* p = (const uint8_t*)data;
    while (len >= 2) {
        sum += ((uint32_t)p[0] << 8) | p[1];
        p += 2;
        len -= 2;
    }
    if (len != 0) sum += (uint32_t)p[0] << 8;
    return sum;
}

static uint16_t csum_fold(uint32_t sum) {
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)sum;
}

static uint16_t csum_finish(uint32_t sum) {
    return (uint16_t)~csum_fold(sum);
}

static int csum_verify(const void* data, uint32_t len) {
    return csum_fold(csum_partial(0, data, len)) == 0xFFFF;
}

static uint32_t udp_pseudo_sum(uint32_t src_ip, uint32_t dst_ip, uint16_t len) {
    uint32_t sum = 0;
    sum += (src_ip >> 16) & 0xFFFF;
    sum += src_ip & 0xFFFF;
    sum += (dst_ip >> 16) & 0xFFFF;
    sum += dst_ip & 0xFFFF;
    sum += IP_PROTO_UDP;
    sum += len;
    return sum;
}

static int ip_is_local(uint32_t ip) {
    return ip == info.ip || (ip >> 24) == 127;
}

static uint32_t next_hop(uint32_t dst_ip) {
    if ((dst_ip & info.netmask) == (info.ip & info.netmask)) return dst_ip;
    return info.gateway;
}

static int arp_lookup(uint32_t ip, uint8_t mac_out[NET_MAC_LEN]) {
    for (int i = 0; i < NET_ARP_ENTRIES; i++) {
        if (arp_cache[i].valid && arp_cache[i].ip == ip) {
            if (mac_out) memcpy(mac_out, arp_cache[i].mac, NET_MAC_LEN);
            return 0;
        }
    }
    return -1;
}

static void arp_store(uint32_t ip, const uint8_t mac[NET_MAC_LEN]) {
    int slot = -1;
    for (int i = 0; i < NET_ARP_ENTRIES; i++) {
        if (arp_cache[i].valid && arp_cache[i].ip == ip) {
            slot = i;
            break;
        }
        if (!arp_cache[i].valid && slot < 0) slot = i;
    }
    if (slot < 0) slot = 0;
    arp_cache[slot].ip = ip;
    memcpy(arp_cache[slot].mac, mac, NET_MAC_LEN);
    arp_cache[slot].valid = 1;
}

static void net_deliver_udp(const uint8_t* src_mac, uint32_t src_ip,
                            uint16_t src_port, uint16_t dst_port,
                            const uint8_t* data, uint16_t len) {
    for (int i = 0; i < NET_UDP_SERVICES; i++) {
        if (udp_services[i].handler && udp_services[i].port == dst_port) {
            udp_services[i].handler(src_ip, src_port, dst_port, src_mac, data,
                                    len);
            return;
        }
    }
}

static int net_send_ipv4_to_mac(const uint8_t dst_mac[NET_MAC_LEN],
                                uint32_t src_ip, uint32_t dst_ip,
                                uint8_t protocol, const uint8_t* payload,
                                uint16_t payload_len) {
    if (!dst_mac || payload_len > NET_MTU - IPV4_HDR_LEN) return -1;

    uint8_t* frame = tx_frame;
    memcpy(frame, dst_mac, NET_MAC_LEN);
    memcpy(frame + NET_MAC_LEN, info.mac, NET_MAC_LEN);
    write_be16(frame + 12, ETH_TYPE_IPV4);

    uint8_t* ip = frame + ETH_HDR_LEN;
    ip[0] = 0x45;
    ip[1] = 0;
    write_be16(ip + 2, (uint16_t)(IPV4_HDR_LEN + payload_len));
    write_be16(ip + 4, ++ip_ident);
    write_be16(ip + 6, 0x4000); /* Don't fragment. */
    ip[8] = 64;
    ip[9] = protocol;
    write_be16(ip + 10, 0);
    write_be32(ip + 12, src_ip);
    write_be32(ip + 16, dst_ip);
    memcpy(ip + IPV4_HDR_LEN, payload, payload_len);
    write_be16(ip + 10, csum_finish(csum_partial(0, ip, IPV4_HDR_LEN)));

    __asm__ __volatile__("mfence" ::: "memory");
    return e1000_send(frame, (uint16_t)(ETH_HDR_LEN + IPV4_HDR_LEN + payload_len));
}

static int net_send_udp_to_mac(const uint8_t dst_mac[NET_MAC_LEN],
                               uint32_t dst_ip, uint16_t dst_port,
                               uint16_t src_port, const void* payload,
                               uint16_t len) {
    if (len > NET_MTU - IPV4_HDR_LEN - UDP_HDR_LEN) return -1;

    if (!dst_mac) {
        if (!ip_is_local(dst_ip)) return -1;
        net_deliver_udp(0, info.ip, src_port, dst_port,
                        (const uint8_t*)payload, len);
        return 0;
    }

    uint8_t* udp = udp_build;
    write_be16(udp + 0, src_port);
    write_be16(udp + 2, dst_port);
    write_be16(udp + 4, (uint16_t)(UDP_HDR_LEN + len));
    write_be16(udp + 6, 0);
    memcpy(udp + UDP_HDR_LEN, payload, len);

    uint32_t sum = udp_pseudo_sum(info.ip, dst_ip, (uint16_t)(UDP_HDR_LEN + len));
    sum = csum_partial(sum, udp, (uint32_t)UDP_HDR_LEN + len);
    uint16_t checksum = csum_finish(sum);
    if (checksum == 0) checksum = 0xFFFF;
    write_be16(udp + 6, checksum);

    return net_send_ipv4_to_mac(dst_mac, info.ip, dst_ip, IP_PROTO_UDP, udp,
                                (uint16_t)(UDP_HDR_LEN + len));
}

static void net_send_arp_reply(const uint8_t dst_mac[NET_MAC_LEN],
                               uint32_t dst_ip) {
    uint8_t* frame = tx_frame;
    memcpy(frame, dst_mac, NET_MAC_LEN);
    memcpy(frame + NET_MAC_LEN, info.mac, NET_MAC_LEN);
    write_be16(frame + 12, ETH_TYPE_ARP);

    uint8_t* arp = frame + ETH_HDR_LEN;
    write_be16(arp + 0, 1);
    write_be16(arp + 2, ETH_TYPE_IPV4);
    arp[4] = NET_MAC_LEN;
    arp[5] = 4;
    write_be16(arp + 6, 2); /* Reply. */
    memcpy(arp + 8, info.mac, NET_MAC_LEN);
    write_be32(arp + 14, info.ip);
    memcpy(arp + 18, dst_mac, NET_MAC_LEN);
    write_be32(arp + 24, dst_ip);

    __asm__ __volatile__("mfence" ::: "memory");
    if (e1000_send(frame, ETH_HDR_LEN + ARP_PKT_LEN) == 0) info.arp_replies++;
}

static void net_handle_arp(const uint8_t* frame, uint16_t len) {
    if (len < ETH_HDR_LEN + ARP_PKT_LEN) return;
    const uint8_t* arp = frame + ETH_HDR_LEN;
    if (read_be16(arp + 0) != 1 || read_be16(arp + 2) != ETH_TYPE_IPV4 ||
        arp[4] != NET_MAC_LEN || arp[5] != 4) {
        return;
    }

    uint16_t op = read_be16(arp + 6);
    const uint8_t* sender_mac = arp + 8;
    uint32_t sender_ip = read_be32(arp + 14);
    uint32_t target_ip = read_be32(arp + 24);
    arp_store(sender_ip, sender_mac);

    if (op == 1) {
        info.arp_requests++;
        if (target_ip == info.ip) net_send_arp_reply(sender_mac, sender_ip);
    } else if (op == 2) {
        info.arp_replies++;
    }
}

static void net_handle_icmp(const uint8_t* src_mac, uint32_t src_ip,
                            uint32_t dst_ip, const uint8_t* icmp,
                            uint16_t len) {
    if (len < ICMP_HDR_LEN || !csum_verify(icmp, len)) return;

    uint8_t type = icmp[0];
    if (type == 8) {
        info.icmp_requests++;
        if (dst_ip != info.ip) return;

        memcpy(icmp_build, icmp, len);
        icmp_build[0] = 0; /* Echo reply. */
        icmp_build[1] = 0;
        write_be16(icmp_build + 2, 0);
        write_be16(icmp_build + 2, csum_finish(csum_partial(0, icmp_build, len)));
        net_send_ipv4_to_mac(src_mac, info.ip, src_ip, IP_PROTO_ICMP, icmp_build,
                             len);
    } else if (type == 0) {
        info.icmp_replies++;
        if (read_be16(icmp + 4) == ping_ident &&
            read_be16(icmp + 6) == ping_seq) {
            ping_rtt_ticks = timer_get_ticks() - ping_sent_ticks;
            ping_reply = 1;
        }
    }
}

static void net_handle_ipv4(const uint8_t* frame, uint16_t len) {
    if (len < ETH_HDR_LEN + IPV4_HDR_LEN) return;

    const uint8_t* ip = frame + ETH_HDR_LEN;
    uint16_t ip_len = len - ETH_HDR_LEN;
    if ((ip[0] >> 4) != 4) return;
    uint16_t ihl = (uint16_t)(ip[0] & 0x0F) * 4;
    if (ihl < IPV4_HDR_LEN || ihl > ip_len) return;

    uint16_t total = read_be16(ip + 2);
    if (total < ihl || total > ip_len) return;
    if (!csum_verify(ip, ihl)) return;

    uint16_t flags_frag = read_be16(ip + 6);
    if (flags_frag & 0x3FFF) return; /* No fragmentation/reassembly. */

    uint32_t dst_ip = read_be32(ip + 16);
    if (dst_ip != info.ip && dst_ip != 0xFFFFFFFFu) return;

    uint32_t src_ip = read_be32(ip + 12);
    const uint8_t* payload = ip + ihl;
    uint16_t payload_len = (uint16_t)(total - ihl);

    if (ip[9] == IP_PROTO_ICMP) {
        net_handle_icmp(frame + NET_MAC_LEN, src_ip, dst_ip, payload,
                        payload_len);
    } else if (ip[9] == IP_PROTO_UDP) {
        if (payload_len < UDP_HDR_LEN) return;
        uint16_t udp_len = read_be16(payload + 4);
        if (udp_len < UDP_HDR_LEN || udp_len > payload_len) return;

        uint16_t checksum = read_be16(payload + 6);
        if (checksum != 0) {
            uint32_t sum = udp_pseudo_sum(src_ip, dst_ip, udp_len);
            sum = csum_partial(sum, payload, udp_len);
            if (csum_fold(sum) != 0xFFFF) return;
        }

        info.udp_datagrams++;
        uint16_t src_port = read_be16(payload + 0);
        uint16_t dst_port = read_be16(payload + 2);
        net_deliver_udp(frame + NET_MAC_LEN, src_ip, src_port, dst_port,
                        payload + UDP_HDR_LEN,
                        (uint16_t)(udp_len - UDP_HDR_LEN));
    }
}

static void net_handle_frame(const uint8_t* frame, uint16_t len) {
    if (len < ETH_HDR_LEN) return;
    uint16_t type = read_be16(frame + 12);
    if (type == ETH_TYPE_ARP) {
        net_handle_arp(frame, len);
    } else if (type == ETH_TYPE_IPV4) {
        net_handle_ipv4(frame, len);
    } else if (type == ETH_TYPE_IPV6) {
        net6_handle_frame(frame, len);
    }
}

void net_poll(void) {
    if (!net_initialized || !info.present || net_polling) return;
    net_lock();
    if (!net_initialized || !info.present || net_polling) {
        net_unlock();
        return;
    }
    net_polling = 1;
    for (int i = 0; i < 64; i++) {
        uint16_t len = 0;
        int rc = e1000_receive(rx_frame, sizeof(rx_frame), &len);
        if (rc <= 0) break;
        net_handle_frame(rx_frame, len);
    }
    net_polling = 0;
    info.rx_packets = e1000_rx_frames();
    info.tx_packets = e1000_tx_frames();
    info.rx_errors = e1000_rx_errors();
    info.tx_errors = e1000_tx_errors();
    net_unlock();
}

int net_arp_resolve(uint32_t ip, uint8_t mac_out[NET_MAC_LEN],
                    uint32_t timeout_ms) {
    if (!net_initialized || !info.present) return -1;
    net_lock();
    if (arp_lookup(ip, mac_out) == 0) {
        net_unlock();
        return 0;
    }

    uint8_t* frame = tx_frame;
    memset(frame, 0xFF, NET_MAC_LEN);
    memcpy(frame + NET_MAC_LEN, info.mac, NET_MAC_LEN);
    write_be16(frame + 12, ETH_TYPE_ARP);

    uint8_t* arp = frame + ETH_HDR_LEN;
    write_be16(arp + 0, 1);
    write_be16(arp + 2, ETH_TYPE_IPV4);
    arp[4] = NET_MAC_LEN;
    arp[5] = 4;
    write_be16(arp + 6, 1); /* Request. */
    memcpy(arp + 8, info.mac, NET_MAC_LEN);
    write_be32(arp + 14, info.ip);
    memset(arp + 18, 0, NET_MAC_LEN);
    write_be32(arp + 24, ip);

    __asm__ __volatile__("mfence" ::: "memory");
    if (e1000_send(frame, ETH_HDR_LEN + ARP_PKT_LEN) != 0) {
        net_unlock();
        return -1;
    }
    net_unlock();

    uint64_t deadline = timer_get_ticks() + (timeout_ms + 9) / 10 + 1;
    while (timer_get_ticks() <= deadline) {
        net_poll();
        net_lock();
        int found = arp_lookup(ip, mac_out) == 0;
        net_unlock();
        if (found) return 0;
        timer_sleep_ms(1);
    }
    return -1;
}

int net_send_udp(uint32_t dst_ip, uint16_t dst_port, uint16_t src_port,
                 const void* payload, uint16_t len) {
    if (!net_initialized || !info.present) return -1;

    if (ip_is_local(dst_ip)) {
        net_lock();
        net_deliver_udp(0, info.ip, src_port, dst_port,
                        (const uint8_t*)payload, len);
        net_unlock();
        return 0;
    }

    uint8_t mac[NET_MAC_LEN];
    if (net_arp_resolve(next_hop(dst_ip), mac, 2000) != 0) return -1;
    net_lock();
    int rc = net_send_udp_to_mac(mac, dst_ip, dst_port, src_port, payload, len);
    net_unlock();
    return rc;
}

int net_ping(uint32_t dst_ip, uint32_t timeout_ms, uint32_t* rtt_ms) {
    if (!net_initialized || !info.present) return -1;

    uint8_t mac[NET_MAC_LEN];
    if (net_arp_resolve(next_hop(dst_ip), mac, timeout_ms) != 0) return -1;

    uint8_t* icmp = icmp_build;
    uint16_t icmp_len = ICMP_HDR_LEN + 32;
    uint32_t ident, seq;
    net_lock();
    ping_ident++;
    ping_seq++;
    ident = ping_ident;
    seq = ping_seq;
    ping_reply = 0;
    ping_rtt_ticks = 0;
    icmp[0] = 8;
    icmp[1] = 0;
    write_be16(icmp + 2, 0);
    write_be16(icmp + 4, (uint16_t)ident);
    write_be16(icmp + 6, (uint16_t)seq);
    for (uint16_t i = 0; i < 32; i++) icmp[ICMP_HDR_LEN + i] = (uint8_t)i;
    write_be16(icmp + 2, csum_finish(csum_partial(0, icmp, icmp_len)));

    ping_sent_ticks = timer_get_ticks();
    uint64_t sent_ticks = ping_sent_ticks;
    if (net_send_ipv4_to_mac(mac, info.ip, dst_ip, IP_PROTO_ICMP, icmp,
                             icmp_len) != 0) {
        net_unlock();
        return -1;
    }
    net_unlock();

    uint64_t deadline = sent_ticks + (timeout_ms + 9) / 10 + 1;
    while (timer_get_ticks() <= deadline) {
        net_poll();
        net_lock();
        if (ping_reply) {
            uint32_t rtt = (uint32_t)(ping_rtt_ticks * 10);
            net_unlock();
            if (rtt_ms) *rtt_ms = rtt;
            return 0;
        }
        net_unlock();
        timer_sleep_ms(1);
    }
    return -1;
}

int net_udp_register(uint16_t port, net_udp_handler_t handler) {
    if (!handler) return -1;
    net_lock();
    for (int i = 0; i < NET_UDP_SERVICES; i++) {
        if (udp_services[i].handler && udp_services[i].port == port) {
            udp_services[i].handler = handler;
            net_unlock();
            return 0;
        }
    }
    for (int i = 0; i < NET_UDP_SERVICES; i++) {
        if (!udp_services[i].handler) {
            udp_services[i].port = port;
            udp_services[i].handler = handler;
            net_unlock();
            return 0;
        }
    }
    net_unlock();
    return -1;
}

int net_udp_unregister(uint16_t port) {
    net_lock();
    for (int i = 0; i < NET_UDP_SERVICES; i++) {
        if (udp_services[i].handler && udp_services[i].port == port) {
            udp_services[i].handler = 0;
            udp_services[i].port = 0;
            net_unlock();
            return 0;
        }
    }
    net_unlock();
    return -1;
}

static void net_echo_handler(uint32_t src_ip, uint16_t src_port,
                             uint16_t dst_port, const uint8_t src_mac[6],
                             const void* data, uint16_t len) {
    net_send_udp_to_mac(src_mac, src_ip, src_port, dst_port, data, len);
    echo_count++;
}

uint64_t net_udp_echo_count(void) {
    net_lock();
    uint64_t v = echo_count;
    net_unlock();
    return v;
}

static void net_loopback_handler(uint32_t src_ip, uint16_t src_port,
                                 uint16_t dst_port, const uint8_t src_mac[6],
                                 const void* data, uint16_t len) {
    (void)src_ip;
    (void)src_port;
    (void)dst_port;
    (void)src_mac;
    if (len > sizeof(loopback_data)) len = sizeof(loopback_data);
    memcpy(loopback_data, data, len);
    loopback_len = len;
    loopback_seen = 1;
}

int net_loopback_check(void) {
    if (!net_initialized || !info.present) return -1;
    if (net_udp_register(NET_LOOPBACK_TEST_PORT, net_loopback_handler) != 0) {
        return -1;
    }

    static const uint8_t message[8] = { 'l', 'o', 'o', 'p', 'b', 'a', 'c', 'k' };
    net_lock();
    loopback_seen = 0;
    loopback_len = 0;
    net_unlock();
    int rc = net_send_udp(info.ip, NET_LOOPBACK_TEST_PORT,
                          NET_LOOPBACK_SOURCE_PORT, message, sizeof(message));
    net_udp_unregister(NET_LOOPBACK_TEST_PORT);

    net_lock();
    int seen = loopback_seen;
    uint16_t size = loopback_len;
    uint8_t copy[128];
    if (size > sizeof(copy)) size = sizeof(copy);
    memcpy(copy, loopback_data, size);
    net_unlock();
    if (rc != 0 || !seen || size != sizeof(message)) return -1;
    return memcmp(copy, message, sizeof(message)) == 0 ? 0 : -1;
}

int net_init(void) {
    net_lock();
    if (net_initialized) {
        int present = info.present;
        net_unlock();
        return present ? 0 : -1;
    }
    net_initialized = 1;

    memset(&info, 0, sizeof(info));
    info.ip = NET_DEFAULT_IP;
    info.netmask = NET_DEFAULT_NETMASK;
    info.gateway = NET_DEFAULT_GATEWAY;

    if (e1000_init() != 0) {
        info.present = 0;
        info.link_up = 0;
        net_unlock();
        return -1;
    }

    const uint8_t* mac = e1000_mac();
    if (!mac) {
        info.present = 0;
        net_unlock();
        return -1;
    }
    memcpy(info.mac, mac, NET_MAC_LEN);
    info.present = 1;
    info.link_up = e1000_link_up();
    net6_init();

    net_udp_register(NET_UDP_ECHO_PORT, net_echo_handler);

    char ip_text[16];
    char mask_text[16];
    char gw_text[16];
    net_format_ipv4(info.ip, ip_text, sizeof(ip_text));
    net_format_ipv4(info.netmask, mask_text, sizeof(mask_text));
    net_format_ipv4(info.gateway, gw_text, sizeof(gw_text));
    serial_printf("[net] static config ip=%s mask=%s gateway=%s\n",
                  ip_text, mask_text, gw_text);
    char ip6_text[48];
    char gw6_text[48];
    net6_format_address(net6_address(), ip6_text, sizeof(ip6_text));
    net6_format_address(net6_gateway(), gw6_text, sizeof(gw6_text));
    serial_printf("[net] static IPv6 address=%s/64 gateway=%s\n",
                  ip6_text, gw6_text);
    net_unlock();
    return 0;
}

int net_present(void) {
    net_lock();
    int present = info.present;
    net_unlock();
    return present;
}

const net_info_t* net_info(void) {
    net_lock();
    info.link_up = info.present ? e1000_link_up() : 0;
    info.rx_packets = e1000_rx_frames();
    info.tx_packets = e1000_tx_frames();
    info.rx_errors = e1000_rx_errors();
    info.tx_errors = e1000_tx_errors();
    net_unlock();
    return &info;
}

int net_parse_ipv4(const char* text, uint32_t* out) {
    if (!text || !out) return -1;

    uint32_t parts[4];
    int part = 0;
    uint32_t value = 0;
    int digits = 0;

    for (const char* p = text; ; p++) {
        char c = *p;
        if (c >= '0' && c <= '9') {
            value = value * 10 + (uint32_t)(c - '0');
            if (++digits > 3 || value > 255) return -1;
        } else if (c == '.' || c == '\0') {
            if (digits == 0 || part > 3) return -1;
            parts[part++] = value;
            value = 0;
            digits = 0;
            if (c == '\0') break;
        } else {
            return -1;
        }
    }

    if (part != 4) return -1;
    *out = NET_IP(parts[0], parts[1], parts[2], parts[3]);
    return 0;
}

void net_format_ipv4(uint32_t ip, char* buffer, size_t size) {
    if (!buffer || size == 0) return;
    snprintf(buffer, size, "%u.%u.%u.%u",
             (unsigned)((ip >> 24) & 0xFF),
             (unsigned)((ip >> 16) & 0xFF),
             (unsigned)((ip >> 8) & 0xFF),
             (unsigned)(ip & 0xFF));
}
