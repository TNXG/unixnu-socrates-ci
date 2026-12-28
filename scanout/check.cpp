// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "Frame.h"
#include "NativeHalfCodes.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <vector>

// Link the exact AIR input as host LLVM IR; these are the two actual shader entries.
using XY = uint32_t __attribute__((ext_vector_type(2)));
extern "C" void scanout_convert(const uint32_t *, uint32_t *, const uint32_t *, const uint32_t *, XY);
extern "C" void scanout_opaque(const uint32_t *, uint32_t *, const uint32_t *, XY);

int main() {
    using namespace socrates;
    constexpr uint64_t dst = 0x20000000;
    NGPMode mode{1, NGP_BGRX8888, 1440, 3200, 5760, 18432000};
    NGPSwap frame{41, 0x40000000, 36864000, 11520, 1440, 3200, NGP_RGBA16F_LINEAR, 4};
    assert(validMode(mode) && validMapping(mode, dst, mode.bytes, 16384));
    assert(!validMapping(mode, dst + 1, mode.bytes, 16384));
    assert(!validMapping(mode, dst, mode.bytes - 1, 16384));
    assert(validFrame(mode, dst, frame, 16384));
    assert(!validMode({1, NGP_BGRX8888, 1440, 3200, UINT64_MAX-3, 18432000}));
    auto bad = frame;
    bad.bytes--;
    assert(!validFrame(mode, dst, bad, 16384));
    bad = frame; bad.address = dst + 16384;
    assert(!validFrame(mode, dst, bad, 16384));
    bad = frame; bad.address = UINT64_MAX - 16383;
    assert(!validFrame(mode, dst, bad, 16384));
    bad = frame; bad.stride = 5760;
    assert(!validFrame(mode, dst, bad, 16384));
    bad = frame; bad.format = 99;
    assert(!validFrame(mode, dst, bad, 16384));
    bad = frame; bad.height--;
    assert(!validFrame(mode, dst, bad, 16384));
    auto ok = complete(mode, dst, frame, 16384, []{ return true; });
    auto failed = complete(mode, dst, frame, 16384, []{ return false; });
    auto invalid = complete(mode, dst, bad, 16384, []{ std::abort(); return true; });
    assert(ok.sequence == 41 && !ok.status && failed.status && failed.sequence == 41);
    assert(invalid.sequence == 41 && invalid.status && !invalid.reserved);

    // A 2x2 surface with row padding. Launch one full group to cover the edge threads.
    mode = {1, NGP_BGRX8888, 2, 2, 16, 32};
    frame = {42, 0x40000000, 16384, 32, 2, 2, NGP_RGBA16F_LINEAR, 5};
    alignas(16) const uint32_t half[16] = {
        0x38003c00, 0, 0x7c00bc00, 0x00007e00, 0, 0, 0, 0,
        0, 0x00003c00, 0x34003400, 0x00003400, 0, 0, 0, 0,
    };
    const uint32_t bgra[8] = {0x00332211, 0x44aabbcc, 0, 0, 0x00123456, 0x80001122};
    std::vector<uint32_t> lut(65536);
    for (auto format : {NGP_RGBA16F_LINEAR, NGP_RGBA16F_ENCODED, NGP_BGRX8888}) {
        frame.format = format;
        frame.stride = format == NGP_BGRX8888 ? 16 : 32;
        assert(validFrame(mode, dst, frame, 16384));
        const bool encoded = format == NGP_RGBA16F_ENCODED;
        for (unsigned i = 0; i < lut.size(); ++i) lut[i] = native_half::code(i, encoded);
        alignas(16) const auto p = parameters(mode, frame);
        uint32_t out[8] = {};
        for (uint32_t y=0; y<8; ++y) for (uint32_t x=0; x<16; ++x) {
            const XY gid = {x, y};
            if (format == NGP_BGRX8888) scanout_opaque(bgra, out, p.data(), gid);
            else scanout_convert(half, out, lut.data(), p.data(), gid);
        }
        assert(!out[2] && !out[3] && !out[6] && !out[7]);
        if (format == NGP_BGRX8888) {
            assert(out[0] == 0xff332211 && out[1] == 0xffaabbcc && out[4] == 0xff123456 && out[5] == 0xff001122);
        } else {
            assert(out[0] == (encoded ? 0xffff8000 : 0xffffbc00) && out[1] == 0xff00ff00);
            assert(out[4] == 0xff0000ff && out[5] == (encoded ? 0xff404040 : 0xff898989));
        }
    }
    std::puts("PASS: Socrates bounds, failure retirement, linear/encoded half and opaque BGRX, padded rows and edge threads (host IR)");
}
