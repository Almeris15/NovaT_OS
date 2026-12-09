#ifndef NET_IPV6_H
#define NET_IPV6_H

#include <stdint.h>

#define NET6_ADDR_LEN 16

/* G14 minimal static IPv6 configuration on the QEMU user network. */
void net6_init(void);
const uint8_t* net6_address(void);
const uint8_t* net6_gateway(void);
int net6_ready(void);
void net6_handle_frame(const uint8_t* frame, uint16_t len);
int net6_ping(const uint8_t destination[NET6_ADDR_LEN], uint32_t timeout_ms,
              uint32_t* rtt_ms);
uint64_t net6_udp_echo_count(void);
int net6_parse_address(const char* text, uint8_t address[NET6_ADDR_LEN]);
void net6_format_address(const uint8_t address[NET6_ADDR_LEN], char* output,
                         uint32_t size);

#endif
