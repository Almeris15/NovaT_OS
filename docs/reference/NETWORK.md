# G14 VM Networking

NovaT_OS has a deliberately small, kernel-only network path for supported QEMU
profiles. It is not a general-purpose networking stack.

## Device and configuration

- Device: Intel 82540EM e1000 (PCI `8086:100e`), supplied by QEMU's `-device
  e1000`.
- Profiles: SeaBIOS `pc` and `q35`, with QEMU TCG.
- Address: `10.0.2.15/24`; gateway `10.0.2.2`.
- QEMU backend: user-mode networking (`-netdev user`). It provides the gateway
  and host connectivity; the gate forwards a host UDP port to guest UDP port 7.
- Reception uses polling (`net_poll()`); there is no NIC interrupt path or
  background network task.

## Protocol scope

The kernel implements Ethernet II, ARP, unfragmented IPv4, ICMP echo, UDP,
static IPv6, Neighbor Discovery, ICMPv6 echo, and IPv6 UDP. The shell exposes
`ifconfig`, `ping <IPv4-address>`, and `ping6 <IPv6-address>`. A kernel UDP echo
service listens on port 7 for either IP version. A local IPv4 UDP loopback path
is used by the self-test.

IPv6 is static (`fec0::15/64`, gateway `fec0::2`); SLAAC and DHCPv6 are not
implemented. TCP, DHCPv4, DNS, extension headers, fragmentation/reassembly,
sockets, and user-mode network APIs are out of scope. Physical NICs, controllers,
and physical networking are not verified.

## Validation

Run `make vm-network-test`. It boots `pc` and `q35`, checks NIC/link setup,
static IPv6 configuration/parser, loopback UDP, ARP and ICMP reachability to the
IPv4 gateway, forwards a host IPv4 UDP datagram to the echo service, and
exercises the shell diagnostics. The QEMU SLIRP IPv6 Neighbor-Discovery and
ICMPv6 path is implemented but not currently a release-gate connectivity
assertion. The test also checks that a no-NIC boot treats networking as
optional and reaches the shell; it does not establish general Internet
connectivity or physical-hardware support.
