#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>

#include "verilated.h"

namespace tinynocs::dv {

// Matches packet_pkg::packet_t (`ifndef SYNTHESIS`, 160 bits = 5 x 32-bit words):
//   [63:0]    payload  -> words 0, 1
//   [95:64]   addr     -> word 2
//   [127:96]  id       -> word 3
//   [128]     wen      -> word 4 bit 0
//   [159:129] padding  -> word 4 bits [31:1]
inline constexpr std::size_t kPacketWords = 5;

// Matches packet_pkg::net_packet_t (177 bits = 6 x 32-bit words):
//   [159:0]   packet     -> words 0..4
//   [163:160] dst_id[0]  -> word 5 bits [3:0]   (dst_x)
//   [167:164] dst_id[1]  -> word 5 bits [7:4]   (dst_y)
//   [171:168] src_id[0]  -> word 5 bits [11:8]  (src_x)
//   [175:172] src_id[1]  -> word 5 bits [15:12] (src_y)
//   [176]     request    -> word 5 bit 16
// Note: 177 bits is not 32-bit word-aligned, so packed arrays of net_packet_t
// cannot use word-stride indexing.
inline constexpr std::size_t kNetPacketWords = 6;

struct Packet {
    bool wen = false;
    uint32_t id = 0;
    uint32_t addr = 0;
    uint64_t payload = 0;

    bool operator==(const Packet&) const = default;
};

struct NetPacket {
    bool request = false;
    uint8_t src_x = 0;
    uint8_t src_y = 0;
    uint8_t dst_x = 0;
    uint8_t dst_y = 0;
    Packet packet{};

    bool operator==(const NetPacket&) const = default;
};

// -----------------------------------------------------------------------------
// Single and indexed packet_t accessors
// -----------------------------------------------------------------------------

template <std::size_t N>
inline Packet read_packet(const VlWide<N>& raw, std::size_t idx = 0) {
    static_assert(N >= kPacketWords, "VlWide too narrow for packet_t");
    assert((idx + 1) * kPacketWords <= N);
    const std::size_t base = idx * kPacketWords;
    return Packet{
        .wen = (raw[base + 4] & 0x1U) != 0U,
        .id = raw[base + 3],
        .addr = raw[base + 2],
        .payload = (static_cast<uint64_t>(raw[base + 1]) << 32U) |
                   static_cast<uint64_t>(raw[base + 0]),
    };
}

template <std::size_t N>
inline void write_packet(VlWide<N>& raw, const Packet& pkt, std::size_t idx = 0) {
    static_assert(N >= kPacketWords, "VlWide too narrow for packet_t");
    assert((idx + 1) * kPacketWords <= N);
    const std::size_t base = idx * kPacketWords;
    raw[base + 0] = static_cast<uint32_t>(pkt.payload & 0xFFFFFFFFULL);
    raw[base + 1] = static_cast<uint32_t>((pkt.payload >> 32U) & 0xFFFFFFFFULL);
    raw[base + 2] = pkt.addr;
    raw[base + 3] = pkt.id;
    raw[base + 4] = pkt.wen ? 1U : 0U;
}

template <std::size_t N>
inline void clear_packet(VlWide<N>& raw, std::size_t idx = 0) {
    write_packet(raw, Packet{}, idx);
}

// -----------------------------------------------------------------------------
// net_packet_t accessors
// -----------------------------------------------------------------------------

template <std::size_t N>
inline NetPacket read_net_packet(const VlWide<N>& raw) {
    static_assert(N >= kNetPacketWords, "VlWide too narrow for net_packet_t");
    const uint32_t hdr = raw[5];
    return NetPacket{
        .request = ((hdr >> 16U) & 0x1U) != 0U,
        .src_x = static_cast<uint8_t>((hdr >> 8U) & 0xFU),
        .src_y = static_cast<uint8_t>((hdr >> 12U) & 0xFU),
        .dst_x = static_cast<uint8_t>(hdr & 0xFU),
        .dst_y = static_cast<uint8_t>((hdr >> 4U) & 0xFU),
        .packet = read_packet(raw, 0),
    };
}

template <std::size_t N>
inline void write_net_packet(VlWide<N>& raw, const NetPacket& npkt) {
    static_assert(N >= kNetPacketWords, "VlWide too narrow for net_packet_t");
    write_packet(raw, npkt.packet, 0);
    raw[5] = (static_cast<uint32_t>(npkt.dst_x & 0xFU)) |
             (static_cast<uint32_t>(npkt.dst_y & 0xFU) << 4U) |
             (static_cast<uint32_t>(npkt.src_x & 0xFU) << 8U) |
             (static_cast<uint32_t>(npkt.src_y & 0xFU) << 12U) |
             (static_cast<uint32_t>(npkt.request ? 1U : 0U) << 16U);
}

template <std::size_t N>
inline void clear_net_packet(VlWide<N>& raw) {
    write_net_packet(raw, NetPacket{});
}

// -----------------------------------------------------------------------------
// Bit-vector helpers for multi-endpoint logic ports (scalar <= 64b and VlWide)
// -----------------------------------------------------------------------------

template <typename T>
inline bool get_bit(T sig, std::size_t idx) {
    assert(idx < sizeof(T) * 8U && idx < 64U);
    return ((static_cast<uint64_t>(sig) >> idx) & 1ULL) != 0ULL;
}

template <typename T>
inline void set_bit(T& sig, std::size_t idx, bool val) {
    assert(idx < sizeof(T) * 8U && idx < 64U);
    uint64_t mask = 1ULL << idx;
    uint64_t updated = (static_cast<uint64_t>(sig) & ~mask) | (val ? mask : 0ULL);
    sig = static_cast<T>(updated);
}

template <std::size_t N>
inline bool get_bit(const VlWide<N>& sig, std::size_t idx) {
    assert(idx < N * 32U);
    return ((sig[idx / 32U] >> (idx % 32U)) & 1U) != 0U;
}

template <std::size_t N>
inline void set_bit(VlWide<N>& sig, std::size_t idx, bool val) {
    assert(idx < N * 32U);
    uint32_t mask = 1U << (idx % 32U);
    if (val) {
        sig[idx / 32U] |= mask;
    } else {
        sig[idx / 32U] &= ~mask;
    }
}

} // namespace tinynocs::dv
