// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <array>
#include <cstdint>
#include "NativeGOPWire.h"

namespace socrates {
// NativeMetal imports at most 32-bit byte lengths, with rounded-up VM pins.
inline bool validMode(const NGPMode &m) {
    return m.version == NGP_VERSION && m.format == NGP_BGRX8888 &&
           m.width && m.height && m.width <= 16384 && m.height <= 16384 &&
           !(m.stride & 3) && m.stride >= m.width * 4 && m.stride <= UINT32_MAX &&
           m.bytes == m.stride * m.height && m.bytes <= UINT32_MAX;
}

inline bool validSpan(uint64_t address, uint64_t bytes, uint32_t page) {
    return address && !(address % page) && bytes && bytes <= UINT32_MAX - (page - 1) &&
           address <= UINT64_MAX - bytes - (page - 1);
}

inline bool validMapping(const NGPMode &m, uint64_t address, uint64_t bytes, uint32_t page) {
    return validMode(m) && bytes >= m.bytes && validSpan(address, m.bytes, page);
}

// The mode is already validated before WAIT_SWAP. Never trust a swap's pitch or allocation.
inline bool validFrame(const NGPMode &m, uint64_t dst, const NGPSwap &f, uint32_t page) {
    if (f.format != NGP_BGRX8888 && f.format != NGP_RGBA16F_LINEAR && f.format != NGP_RGBA16F_ENCODED) return false;
    const uint64_t row = m.width * (f.format == NGP_BGRX8888 ? 4 : 8);
    return f.width == m.width && f.height == m.height && f.stride >= row &&
           !(f.stride & 3) && f.stride <= UINT32_MAX && f.bytes >= (m.height - 1) * f.stride + row &&
           validSpan(f.address, f.bytes, page) && (f.address + f.bytes <= dst || dst + m.bytes <= f.address);
}

inline std::array<uint32_t, 4> parameters(const NGPMode &m, const NGPSwap &f) {
    return {f.width, f.height, uint32_t(f.stride / 4), uint32_t(m.stride / 4)};
}

template<class Copy>
NGPComplete complete(const NGPMode &m, uint64_t dst, const NGPSwap &frame, uint32_t page, Copy copy) {
    const bool ok = validFrame(m, dst, frame, page) && copy();
    return {frame.sequence, ok ? 0u : 0xe00002bcu /* kIOReturnError */, 0};
}
} // namespace socrates
