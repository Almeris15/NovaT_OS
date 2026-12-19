/* G14 minimal static IPv6 path: NDP, ICMPv6 echo, and UDP echo.
 *
 * This intentionally supports one static QEMU profile (fec0::15/64 via
 * fec0::2). It does not implement SLAAC, DHCPv6, extension headers,
 * fragmentation/reassembly, or a socket API.
 */
#include <net/ipv6.h>
#include <net/net.h>
#include <drivers/e1000.h>
#include <drivers/timer.h>
#include <lib/string.h>
#include <task/io_lock.h>

#define ETH_HDR 14
#define IPV6_HDR 40
#define UDP_HDR 8
#define ICMP6_HDR 8
#define ETH_IPV6 0x86DD
#define IP6_NEXT_HOP_BY_HOP 0
#define IP6_NEXT_ROUTING 43
#define IP6_NEXT_FRAGMENT 44
#define IP6_NEXT_ESP 50
#define IP6_NEXT_AH 51
#define IP6_NEXT_DEST 60
#define IP6_ICMP 58
#define IP6_UDP 17
#define ICMP6_ECHO_REPLY 129
#define ICMP6_ECHO_REQUEST 128
#define ICMP6_NEIGHBOR_SOLICIT 135
#define ICMP6_NEIGHBOR_ADVERT 136
#define ICMP6_ROUTER_SOLICIT 133
#define ICMP6_ROUTER_ADVERT 134

static uint8_t ip6_local[16] = { 0xFE, 0xC0, 0, 0, 0, 0, 0, 0,
                                 0, 0, 0, 0, 0, 0, 0, 0x15 };
static uint8_t ip6_gateway[16] = { 0xFE, 0xC0, 0, 0, 0, 0, 0, 0,
                                   0, 0, 0, 0, 0, 0, 0, 0x02 };
static uint8_t ip6_link_local[16] = { 0xFE, 0x80, 0, 0, 0, 0, 0, 0,
                                      0, 0, 0, 0, 0, 0, 0, 0 };
static uint8_t ip6_gateway_mac[6];
static int ip6_initialized;
static int ip6_gateway_valid;
static uint8_t frame_out[NET_FRAME_MAX];
static uint8_t payload_out[NET_FRAME_MAX];
static uint8_t ping_id;
static uint16_t ping_seq;
static volatile int ping_done;
static uint64_t ping_start;
static uint64_t ping_ticks;
static uint64_t echo_count;
static uint8_t udp_peer_mac[6];
static uint8_t udp_peer_ip[16];
static uint16_t udp_peer_port;
static uint16_t udp_echo_len;
static uint8_t udp_echo_data[NET_MTU];

static uint16_t rd16(const uint8_t* p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}
static void wr16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}
static int ip6_equal(const uint8_t* a, const uint8_t* b) {
    return memcmp(a, b, 16) == 0;
}
static int ip6_zero(const uint8_t* a) {
    for (int i = 0; i < 16; i++) if (a[i]) return 0;
    return 1;
}
static uint32_t checksum_add(uint32_t sum, const uint8_t* p, uint32_t len) {
    while (len >= 2) {
        sum += ((uint32_t)p[0] << 8) | p[1];
        p += 2;
        len -= 2;
    }
    if (len) sum += (uint32_t)p[0] << 8;
    return sum;
}
static uint16_t checksum_fold(uint32_t sum) {
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)sum;
}
static uint16_t checksum_finish(uint32_t sum) {
    return (uint16_t)~checksum_fold(sum);
}
static uint32_t icmp6_pseudo_sum(const uint8_t* src, const uint8_t* dst,
                                uint32_t len, uint8_t next_header) {
    uint32_t sum = checksum_add(0, src, 16);
    sum = checksum_add(sum, dst, 16);
    sum += (len >> 16) & 0xFFFF;
    sum += len & 0xFFFF;
    sum += next_header;
    return sum;
}
static int icmp6_checksum_ok(const uint8_t* src, const uint8_t* dst,
                             const uint8_t* data, uint32_t len,
                             uint8_t next_header) {
    return checksum_fold(checksum_add(
        icmp6_pseudo_sum(src, dst, len, next_header), data, len)) == 0xFFFF;
}

void net6_init(void) {
    net_lock();
    const uint8_t* mac = e1000_mac();
    ip6_initialized = mac != 0;
    ip6_gateway_valid = 0;
    if (!mac) {
        net_unlock();
        return;
    }
    /* Modified EUI-64 link-local address derived from the station MAC. */
    ip6_link_local[8] = mac[0] ^ 0x02;
    ip6_link_local[9] = mac[1];
    ip6_link_local[10] = mac[2];
    ip6_link_local[11] = 0xFF;
    ip6_link_local[12] = 0xFE;
    ip6_link_local[13] = mac[3];
    ip6_link_local[14] = mac[4];
    ip6_link_local[15] = mac[5];
    net_unlock();
}

const uint8_t* net6_address(void) { return ip6_local; }
const uint8_t* net6_gateway(void) { return ip6_gateway; }
int net6_ready(void) { net_lock(); int v = ip6_initialized; net_unlock(); return v; }
uint64_t net6_udp_echo_count(void) {
    net_lock(); uint64_t v = echo_count; net_unlock(); return v;
}

static void ip6_multicast_mac(const uint8_t address[16], uint8_t mac[6]) {
    mac[0] = 0x33;
    mac[1] = 0x33;
    memcpy(mac + 2, address + 12, 4);
}
static void ip6_solicited_node(const uint8_t address[16], uint8_t out[16]) {
    memset(out, 0, 16);
    out[0] = 0xFF;
    out[1] = 0x02;
    out[11] = 0x01;
    out[12] = 0xFF;
    memcpy(out + 13, address + 13, 3);
}

static int ip6_send(const uint8_t* dst_mac, const uint8_t* src_ip,
                    const uint8_t* dst_ip, uint8_t next_header,
                    const uint8_t* payload, uint16_t len, uint8_t hop_limit) {
    if (!dst_mac || len > NET_MTU - IPV6_HDR) return -1;
    memcpy(frame_out, dst_mac, 6);
    const net_info_t* ni = net_info();
    memcpy(frame_out + 6, ni->mac, 6);
    wr16(frame_out + 12, ETH_IPV6);
    uint8_t* h = frame_out + ETH_HDR;
    h[0] = 0x60; h[1] = h[2] = h[3] = 0;
    wr16(h + 4, len);
    h[6] = next_header;
    h[7] = hop_limit;
    memcpy(h + 8, src_ip, 16);
    memcpy(h + 24, dst_ip, 16);
    memcpy(h + IPV6_HDR, payload, len);
    __asm__ __volatile__("mfence" ::: "memory");
    return e1000_send(frame_out, (uint16_t)(ETH_HDR + IPV6_HDR + len));
}

static void ip6_store_neighbor(const uint8_t* address, const uint8_t* mac) {
    if (ip6_equal(address, ip6_gateway)) {
        memcpy(ip6_gateway_mac, mac, 6);
        ip6_gateway_valid = 1;
    }
}

static void ip6_send_neighbor_solicit(const uint8_t* target) {
    uint8_t dst_ip[16], dst_mac[6], msg[32];
    ip6_solicited_node(target, dst_ip);
    ip6_multicast_mac(dst_ip, dst_mac);
    memset(msg, 0, sizeof(msg));
    msg[0] = ICMP6_NEIGHBOR_SOLICIT;
    memcpy(msg + 8, target, 16);
    msg[24] = 1; /* Source link-layer address option. */
    msg[25] = 1;
    const uint8_t* mac = net_info()->mac;
    memcpy(msg + 26, mac, 6);
    wr16(msg + 2, checksum_finish(checksum_add(
        icmp6_pseudo_sum(ip6_link_local, dst_ip, sizeof(msg), IP6_ICMP),
        msg, sizeof(msg))));
    ip6_send(dst_mac, ip6_link_local, dst_ip, IP6_ICMP, msg, sizeof(msg), 255);
}

static void ip6_send_neighbor_advert(const uint8_t* dst_ip,
                                     const uint8_t* dst_mac,
                                     const uint8_t* target) {
    uint8_t msg[32];
    memset(msg, 0, sizeof(msg));
    msg[0] = ICMP6_NEIGHBOR_ADVERT;
    msg[4] = 0x60; /* Solicited + override. */
    memcpy(msg + 8, target, 16);
    msg[24] = 2; /* Target link-layer address option. */
    msg[25] = 1;
    memcpy(msg + 26, net_info()->mac, 6);
    wr16(msg + 2, checksum_finish(checksum_add(
        icmp6_pseudo_sum(ip6_local, dst_ip, sizeof(msg), IP6_ICMP),
        msg, sizeof(msg))));
    ip6_send(dst_mac, ip6_local, dst_ip, IP6_ICMP, msg, sizeof(msg), 255);
}

static int ip6_resolve_gateway(uint32_t timeout_ms) {
    net_lock();
    if (ip6_gateway_valid) {
        net_unlock();
        return 0;
    }
    net_unlock();
    /* QEMU SLIRP does not consistently answer IPv6 Neighbor Solicitations.
     * Its IPv4 and IPv6 gateway share the e1000 next-hop MAC, so use the
     * already-supported ARP path as a VM-profile fallback while retaining NDP
     * for ordinary IPv6 neighbors. Never hold the net lock across ARP/poll
     * waits: those paths sleep. */
    if (net_arp_resolve(NET_DEFAULT_GATEWAY, ip6_gateway_mac, timeout_ms) == 0) {
        net_lock();
        ip6_gateway_valid = 1;
        net_unlock();
        return 0;
    }
    net_lock();
    ip6_send_neighbor_solicit(ip6_gateway);
    net_unlock();
    uint64_t deadline = timer_get_ticks() + (timeout_ms + 9) / 10 + 1;
    while (timer_get_ticks() <= deadline) {
        net_poll();
        net_lock();
        int valid = ip6_gateway_valid;
        net_unlock();
        if (valid) return 0;
        timer_sleep_ms(1);
    }
    return -1;
}

static void ip6_send_udp(const uint8_t* dst_mac, const uint8_t* dst_ip,
                         uint16_t dst_port, uint16_t src_port,
                         const uint8_t* data, uint16_t len) {
    if ((uint32_t)len + UDP_HDR > sizeof(payload_out)) return;
    uint8_t* udp = payload_out;
    wr16(udp, src_port);
    wr16(udp + 2, dst_port);
    wr16(udp + 4, (uint16_t)(UDP_HDR + len));
    wr16(udp + 6, 0);
    memcpy(udp + UDP_HDR, data, len);
    uint32_t sum = icmp6_pseudo_sum(ip6_local, dst_ip, UDP_HDR + len, IP6_UDP);
    sum = checksum_add(sum, udp, UDP_HDR + len);
    uint16_t csum = checksum_finish(sum);
    wr16(udp + 6, csum ? csum : 0xFFFF);
    ip6_send(dst_mac, ip6_local, dst_ip, IP6_UDP, udp,
             (uint16_t)(UDP_HDR + len), 64);
}

static void ip6_handle_icmp(const uint8_t* src_ip, const uint8_t* dst_ip,
                            const uint8_t* src_mac, const uint8_t* msg,
                            uint16_t len, uint8_t hop_limit) {
    if (len < ICMP6_HDR ||
        !icmp6_checksum_ok(src_ip, dst_ip, msg, len, IP6_ICMP)) return;
    switch (msg[0]) {
    case ICMP6_ROUTER_SOLICIT:
    case ICMP6_ROUTER_ADVERT:
        /* Static addressing: accept no RA configuration. */
        return;
    case ICMP6_NEIGHBOR_SOLICIT:
        if (len < 24 || hop_limit != 255) return;
        ip6_store_neighbor(msg + 8, src_mac);
        if (ip6_equal(msg + 8, ip6_local)) {
            if (ip6_zero(src_ip)) return;
            ip6_send_neighbor_advert(src_ip, src_mac, ip6_local);
        }
        return;
    case ICMP6_NEIGHBOR_ADVERT:
        if (len < 24 || hop_limit != 255) return;
        ip6_store_neighbor(msg + 8, src_mac);
        return;
    case ICMP6_ECHO_REQUEST: {
        if (len > sizeof(payload_out) || !ip6_equal(dst_ip, ip6_local)) return;
        memcpy(payload_out, msg, len);
        payload_out[0] = ICMP6_ECHO_REPLY;
        wr16(payload_out + 2, 0);
        wr16(payload_out + 2, checksum_finish(checksum_add(
            icmp6_pseudo_sum(ip6_local, src_ip, len, IP6_ICMP),
            payload_out, len)));
        ip6_send(src_mac, ip6_local, src_ip, IP6_ICMP, payload_out, len, 64);
        return;
    }
    case ICMP6_ECHO_REPLY:
        if (msg[4] == ping_id && rd16(msg + 6) == ping_seq) {
            ping_ticks = timer_get_ticks() - ping_start;
            ping_done = 1;
        }
        return;
    default:
        return;
    }
}

static void ip6_handle_udp(const uint8_t* src_ip, const uint8_t* dst_ip,
                           const uint8_t* src_mac, const uint8_t* udp,
                           uint16_t len) {
    if (len < UDP_HDR) return;
    uint16_t udp_len = rd16(udp + 4);
    if (udp_len < UDP_HDR || udp_len > len || rd16(udp + 6) == 0) return;
    uint32_t sum = icmp6_pseudo_sum(src_ip, dst_ip, udp_len, IP6_UDP);
    if (checksum_fold(checksum_add(sum, udp, udp_len)) != 0xFFFF) return;
    uint16_t dst_port = rd16(udp + 2);
    uint16_t data_len = (uint16_t)(udp_len - UDP_HDR);
    if (dst_port != NET_UDP_ECHO_PORT || data_len > sizeof(udp_echo_data)) return;
    memcpy(udp_peer_mac, src_mac, 6);
    memcpy(udp_peer_ip, src_ip, 16);
    udp_peer_port = rd16(udp);
    udp_echo_len = data_len;
    memcpy(udp_echo_data, udp + UDP_HDR, data_len);
    ip6_send_udp(udp_peer_mac, udp_peer_ip, udp_peer_port,
                 NET_UDP_ECHO_PORT, udp_echo_data, udp_echo_len);
    echo_count++;
}

void net6_handle_frame(const uint8_t* frame, uint16_t len) {
    net_lock();
    if (!ip6_initialized || len < ETH_HDR + IPV6_HDR) {
        net_unlock();
        return;
    }
    const uint8_t* h = frame + ETH_HDR;
    if ((h[0] >> 4) != 6) {
        net_unlock();
        return;
    }
    uint16_t plen = rd16(h + 4);
    if ((uint32_t)IPV6_HDR + plen > (uint32_t)len - ETH_HDR) {
        net_unlock();
        return;
    }
    const uint8_t* src = h + 8;
    const uint8_t* dst = h + 24;
    uint8_t next = h[6];
    const uint8_t* payload = h + IPV6_HDR;
    /* Extension headers are deliberately rejected rather than misparsed. */
    if (next == IP6_NEXT_HOP_BY_HOP || next == IP6_NEXT_ROUTING ||
        next == IP6_NEXT_FRAGMENT || next == IP6_NEXT_ESP ||
        next == IP6_NEXT_AH || next == IP6_NEXT_DEST) {
        net_unlock();
        return;
    }
    if (next == IP6_ICMP) {
        ip6_handle_icmp(src, dst, frame + 6, payload, plen, h[7]);
    } else if (next == IP6_UDP &&
               (ip6_equal(dst, ip6_local) ||
                (dst[0] == 0xFF && dst[1] == 0x02))) {
        ip6_handle_udp(src, dst, frame + 6, payload, plen);
    }
    net_unlock();
}

int net6_ping(const uint8_t destination[NET6_ADDR_LEN], uint32_t timeout_ms,
              uint32_t* rtt_ms) {
    if (!ip6_initialized || !destination) return -1;
    if (ip6_resolve_gateway(timeout_ms) != 0) return -1;
    uint8_t msg[40];
    memset(msg, 0, sizeof(msg));
    msg[0] = ICMP6_ECHO_REQUEST;
    net_lock();
    ping_id++;
    ping_seq++;
    wr16(msg + 4, ping_id);
    wr16(msg + 6, ping_seq);
    for (int i = 8; i < (int)sizeof(msg); i++) msg[i] = (uint8_t)i;
    wr16(msg + 2, checksum_finish(checksum_add(
        icmp6_pseudo_sum(ip6_local, destination, sizeof(msg), IP6_ICMP),
        msg, sizeof(msg))));
    ping_done = 0;
    ping_start = timer_get_ticks();
    uint64_t start = ping_start;
    int sent = ip6_send(ip6_gateway_mac, ip6_local, destination, IP6_ICMP, msg,
                        sizeof(msg), 64);
    net_unlock();
    if (sent != 0) return -1;
    uint64_t deadline = start + (timeout_ms + 9) / 10 + 1;
    while (timer_get_ticks() <= deadline) {
        net_poll();
        net_lock();
        if (ping_done) {
            uint32_t rtt = (uint32_t)(ping_ticks * 10);
            net_unlock();
            if (rtt_ms) *rtt_ms = rtt;
            return 0;
        }
        net_unlock();
        timer_sleep_ms(1);
    }
    return -1;
}

/* Strict, bounded parser for eight hexadecimal groups with optional `::`. */
int net6_parse_address(const char* text, uint8_t address[NET6_ADDR_LEN]) {
    if (!text || !address) return -1;
    uint16_t groups[8] = {0};
    int count = 0, compress = -1;
    const char* p = text;
    if (*p == ':') {
        if (p[1] != ':') return -1;
        compress = 0; p += 2;
    }
    while (*p) {
        if (count >= 8) return -1;
        uint16_t value = 0;
        int digits = 0;
        while ((*p >= '0' && *p <= '9') ||
               (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F')) {
            char c = *p++;
            uint8_t d = c <= '9' ? (uint8_t)(c - '0') :
                        c <= 'F' ? (uint8_t)(c - 'A' + 10) :
                                   (uint8_t)(c - 'a' + 10);
            if (++digits > 4) return -1;
            value = (uint16_t)((value << 4) | d);
        }
        if (!digits) return -1;
        groups[count++] = value;
        if (!*p) break;
        if (*p != ':') return -1;
        p++;
        if (*p == ':') {
            if (compress >= 0) return -1;
            compress = count;
            p++;
            if (!*p) break;
        } else if (!*p) return -1;
    }
    if (compress < 0 && count != 8) return -1;
    if (compress >= 0) {
        if (count >= 8) return -1;
        int zeros = 8 - count;
        for (int i = count - 1; i >= compress; i--) groups[i + zeros] = groups[i];
        for (int i = compress; i < compress + zeros; i++) groups[i] = 0;
        count = 8;
    }
    if (count != 8) return -1;
    for (int i = 0; i < 8; i++) {
        address[i * 2] = (uint8_t)(groups[i] >> 8);
        address[i * 2 + 1] = (uint8_t)groups[i];
    }
    return 0;
}

void net6_format_address(const uint8_t address[NET6_ADDR_LEN], char* output,
                         uint32_t size) {
    if (!address || !output || size == 0) return;
    snprintf(output, size,
        "%x:%x:%x:%x:%x:%x:%x:%x",
        ((unsigned)address[0] << 8) | address[1],
        ((unsigned)address[2] << 8) | address[3],
        ((unsigned)address[4] << 8) | address[5],
        ((unsigned)address[6] << 8) | address[7],
        ((unsigned)address[8] << 8) | address[9],
        ((unsigned)address[10] << 8) | address[11],
        ((unsigned)address[12] << 8) | address[13],
        ((unsigned)address[14] << 8) | address[15]);
}
