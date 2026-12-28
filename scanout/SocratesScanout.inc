// SPDX-License-Identifier: BSD-2-Clause-Patent
// Included in the iOS NativeMetal frontend, after its device and AIR helpers.
#include "Frame.h"
#include "NativeHalfCodes.h"
#include "ScanoutAir.h"

extern "C" int32_t nm_soc_mode(const NmV2Device *, uint32_t, NGPMode *);
extern "C" int32_t nm_soc_map(uint32_t, uint64_t *, uint64_t *);
extern "C" int32_t nm_soc_unmap(uint32_t, uint64_t);
extern "C" int32_t nm_soc_wait(const NmV2Device *, uint32_t, NGPSwap *);
extern "C" int32_t nm_soc_complete(const NmV2Device *, uint32_t, const NGPComplete *);

namespace socrates {
static id<MTLComputePipelineState> pipeline(id<MTLDevice> device, NSString *name) {
    NSData *mtlb = nm_v2_wrap_air_bitcode_as_mtlb(scanoutAir, sizeof scanoutAir, name, MTLFunctionTypeKernel);
    if (!mtlb) return nil;
    NSError *error = nil;
    id<MTLLibrary> lib = [(NMV2DeviceMethods *)device _newLibraryFromMetallibNSData:mtlb error:&error];
    id<MTLFunction> fn = [lib newFunctionWithName:name];
    id<MTLComputePipelineState> pipe = fn ? [device newComputePipelineStateWithFunction:fn error:&error] : nil;
    if (!pipe || pipe.maxTotalThreadsPerThreadgroup < 128) {
        nm_v2_oslog_err("scanout: %s unavailable: %s", name.UTF8String, error.localizedDescription.UTF8String ?: "thread group");
        return nil;
    }
    return pipe;
}

class Presenter {
    id<MTLDevice> device;
    id<MTLCommandQueue> queue;
    id<MTLComputePipelineState> convert, opaque;
    id<MTLBuffer> tables[2], target;
    // Two rotating compositor surfaces on Socrates. Stay below the kernel's six
    // retained mappings and never reuse an import just because a VA recurs.
    struct Source {
        uint32_t mapping;
        uint64_t address, bytes, used;
        __strong id<MTLBuffer> buffer;
    } sources[3]{};
    uint64_t tick = 0;

    id<MTLBuffer> pin(uint64_t address, uint64_t bytes) {
        return [device newBufferWithBytesNoCopy:reinterpret_cast<void *>(address) length:bytes
                                       options:MTLResourceStorageModeShared deallocator:nil];
    }
    id<MTLBuffer> source(const NGPSwap &f) {
        if (!f.reserved) return pin(f.address, f.bytes);
        Source *old = &sources[0];
        for (auto &s : sources) {
            if (s.buffer && s.address == f.address) {
                if (s.mapping == f.reserved && s.bytes == f.bytes) {
                    s.used = ++tick;
                    return s.buffer;
                }
                s = {};
            }
            if (s.used < old->used) old = &s;
        }
        id<MTLBuffer> buf = pin(f.address, f.bytes);
        if (buf) *old = {f.reserved, f.address, f.bytes, ++tick, buf};
        return buf;
    }
    bool copy(id<MTLBuffer> src, id<MTLBuffer> dst, uint32_t format, const std::array<uint32_t, 4> &p) {
        if (!src || !dst) return false;
        id<MTLCommandBuffer> cmd = [queue commandBuffer];
        id<MTLComputeCommandEncoder> enc = [cmd computeCommandEncoder];
        if (!enc) return false;
        const bool fp16 = format != NGP_BGRX8888;
        [enc setComputePipelineState:fp16 ? convert : opaque];
        [enc setBuffer:src offset:0 atIndex:0];
        [enc setBuffer:dst offset:0 atIndex:1];
        if (fp16) [enc setBuffer:tables[format == NGP_RGBA16F_ENCODED] offset:0 atIndex:2];
        [enc setBytes:p.data() length:sizeof(p) atIndex:3];
        [enc dispatchThreadgroups:MTLSizeMake((p[0]+15)/16, (p[1]+7)/8, 1)
            threadsPerThreadgroup:MTLSizeMake(16, 8, 1)];
        [enc endEncoding];
        [cmd commit];
        [cmd waitUntilCompleted];
        return cmd.status == MTLCommandBufferStatusCompleted && !cmd.error;
    }
    // Before WAIT_SWAP turns the kernel handoff on, prove that the real compiler,
    // queue, buffer bindings and channel order work. Do not touch the panel here.
    bool checkPixels() {
        const uint32_t sample[] = {0x38003c00, 0, 0x7c00bc00, 0x00007e00};
        id<MTLBuffer> src = [device newBufferWithBytes:sample length:sizeof sample options:MTLResourceStorageModeShared];
        id<MTLBuffer> dst = [device newBufferWithLength:8 options:MTLResourceStorageModeShared];
        if (!src || !dst) return false;
        for (auto fmt : {NGP_RGBA16F_LINEAR, NGP_RGBA16F_ENCODED, NGP_BGRX8888}) {
            if (!copy(src, dst, fmt, {2, 1, 4, 2})) return false;
            auto pixels = static_cast<const uint32_t *>(dst.contents);
            if (!pixels) return false;
            if (fmt == NGP_BGRX8888) {
                if (pixels[0] != 0xff003c00 || pixels[1] != 0xff000000) return false;
            } else if (pixels[0] != (fmt == NGP_RGBA16F_ENCODED ? 0xffff8000 : 0xffffbc00) ||
                       pixels[1] != 0xff00ff00) return false;
        }
        return true;
    }
public:
    bool prepare(id<MTLDevice> dev, uint64_t address, const NGPMode &m) {
        device = dev;
        queue = [dev newCommandQueue];
        if (!queue) return false;
        convert = pipeline(dev, @"scanout_convert");
        opaque = pipeline(dev, @"scanout_opaque");
        if (!convert || !opaque) return false;
        for (unsigned encoded = 0; encoded < 2; ++encoded) {
            tables[encoded] = [dev newBufferWithLength:65536 * sizeof(uint32_t) options:MTLResourceStorageModeShared];
            auto lut = static_cast<uint32_t *>(tables[encoded].contents);
            if (!lut) return false;
            for (unsigned i = 0; i < 65536; ++i) lut[i] = native_half::code(i, encoded);
        }
        if (!checkPixels()) return false;
        target = pin(address, m.bytes);
        return target != nil;
    }
    void serve(NmV2Device *dev, io_connect_t conn, const NGPMode &mode, uint64_t dst, uint32_t page) {
        bool logged = false;
        for (;;) @autoreleasepool {
            NGPSwap f{};
            const int32_t rc = nm_soc_wait(dev, conn, &f);
            if (uint32_t(rc) == 0xe00002d6u) continue; // kIOReturnTimeout: idle display
            if (rc) {
                nm_v2_oslog_err("scanout: wait failed %x", uint32_t(rc));
                return;
            }
            const auto done = complete(mode, dst, f, page, [&] {
                return copy(source(f), target, f.format, parameters(mode, f));
            });
            // Release every delivered sequence, including unsupported frames and
            // failed imports. With early-retire=0 these go back to CPU conversion.
            const int32_t ack = nm_soc_complete(dev, conn, &done);
            if (ack || (done.status && !logged)) {
                nm_v2_oslog_err("scanout: format %u result %x ack %x", f.format, done.status, uint32_t(ack));
                logged = true;
            }
            if (ack) return;
        }
    }
};

static void *run(void *retained) {
    @autoreleasepool {
        id<MTLDevice> device = (__bridge_transfer id<MTLDevice>)retained;
        NMV2DeviceState *st = nm_v2_state(device);
        pthread_setname_np("Socrates GPU scanout");
        io_connect_t conn = 0;
        if (IOServiceOpen(st->_acceleratorPort, mach_task_self(), 0x4148, &conn) || !conn) {
            nm_v2_oslog_err("scanout: display connection unavailable");
            return nullptr;
        }
        const uint32_t page = uint32_t(nm_v2_import_page_size());
        uint64_t address = 0, bytes = 0;
        NGPMode mode{};
        if (!nm_soc_mode(st->_dev, conn, &mode) && validMode(mode) && !nm_soc_map(conn, &address, &bytes)) {
            @autoreleasepool {
                Presenter presenter{};
                if (validMapping(mode, address, bytes, page) && presenter.prepare(device, address, mode)) {
                    presenter.serve(st->_dev, conn, mode, address, page);
                } else {
                    nm_v2_oslog_err("scanout: mapping or pixel validation failed; retaining CPU output");
                }
            }
            nm_soc_unmap(conn, address);
        }
        IOServiceClose(conn);
    }
    return nullptr;
}

static void start(id<MTLDevice> device) {
    const char *name = getprogname();
    if (!name || strcmp(name, "backboardd")) return;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        pthread_attr_t attr;
        if (pthread_attr_init(&attr)) return;
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        pthread_attr_set_qos_class_np(&attr, QOS_CLASS_USER_INTERACTIVE, 0);
        void *retained = (__bridge_retained void *)device;
        pthread_t worker;
        if (pthread_create(&worker, &attr, run, retained)) CFRelease(retained);
        pthread_attr_destroy(&attr);
    });
}
} // namespace socrates
