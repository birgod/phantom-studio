#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

// The most a UDP datagram over IPv4 can carry.
constexpr size_t kPhPcapMaxUdpPayload = 65507;
// Ethernet, IPv4 and UDP.
constexpr size_t kPhPcapUdpHeaderSize = 42;

using PhPcapIpv4 = std::array<uint8_t, 4>;

// The headers that make a payload into an Ethernet frame holding a UDP
// datagram, for data that never had any: what the engine receives from a
// socket, what a graph hands over. In that shape a capture needs no format of
// its own -- Wireshark reads it, and a player sends it on like anything
// recorded from a network.
//
// The checksums are real and the MAC addresses are not: locally administered
// ones that no card has. A frame longer than Ethernet allows is kept whole
// rather than fragmented, since a capture has no limit there; it plays back
// from a socket, and a network interface will refuse it.
std::array<uint8_t, kPhPcapUdpHeaderSize>
phPcapUdpFrameHeader(const PhPcapIpv4 &source, uint16_t sourcePort,
                     const PhPcapIpv4 &destination, uint16_t destinationPort,
                     const void *payload, size_t size);
