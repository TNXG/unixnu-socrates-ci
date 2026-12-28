// SPDX-License-Identifier: BSD-2-Clause-Patent
// Only the display half of the Adreno connection. WAIT_SWAP sleeps, so never take
// the render device's inner mutex or make it on the rendering connection.
use super::NmV2Device;
use backend_xnu_adreno::{abi::*, transport::iokit, XnuAdrenoError};
use std::panic::{catch_unwind, AssertUnwindSafe};

const ERROR: i32 = 0xe00002bcu32 as i32;

fn status(e: XnuAdrenoError) -> i32 {
    match e {
        XnuAdrenoError::IoKitError { status, .. } if status != 0 => status,
        _ => ERROR,
    }
}

fn request(device: &NmV2Device, conn: u32, op: u32, input: &[u8], out: &mut [u8]) -> i32 {
    let Some((_, selector)) = device.wait_fence_handle else { return ERROR };
    match iokit::call_tunnel_raw(conn, selector, NATIVE_ADRENO_HANDOFF_BASE + op, input, out) {
        Ok(n) if n == out.len() => 0,
        Ok(_) => ERROR,
        Err(e) => status(e),
    }
}

// Synchronous, typed FFI. The worker retains the Metal device and owns the
// dedicated connection until all returned buffers have been released.
#[unsafe(no_mangle)]
unsafe extern "C" fn nm_soc_mode(dev: *const NmV2Device, conn: u32, mode: &mut NgpMode) -> i32 {
    catch_unwind(AssertUnwindSafe(|| {
        request(unsafe { &*dev }, conn, NGP_METHOD_MODE, &[], as_bytes_mut(mode))
    })).unwrap_or(ERROR)
}

#[unsafe(no_mangle)]
extern "C" fn nm_soc_map(conn: u32, addr: &mut u64, len: &mut u64) -> i32 {
    catch_unwind(AssertUnwindSafe(|| {
        match iokit::map_cpu_view_raw(conn, NATIVE_ADRENO_SCANOUT_TYPE) {
            Ok((ptr, bytes)) => { *addr = ptr as u64; *len = bytes as u64; 0 }
            Err(e) => status(e),
        }
    })).unwrap_or(ERROR)
}

#[unsafe(no_mangle)]
extern "C" fn nm_soc_unmap(conn: u32, addr: u64) -> i32 {
    catch_unwind(|| {
        iokit::unmap_cpu_view_raw(conn, NATIVE_ADRENO_SCANOUT_TYPE, addr as *mut u8)
            .map_or_else(status, |_| 0)
    }).unwrap_or(ERROR)
}

#[unsafe(no_mangle)]
unsafe extern "C" fn nm_soc_wait(dev: *const NmV2Device, conn: u32, frame: &mut NgpSwap) -> i32 {
    catch_unwind(AssertUnwindSafe(|| {
        let wait = NgpWait { timeout_ms: 500 };
        request(unsafe { &*dev }, conn, NGP_METHOD_WAIT_SWAP, as_bytes(&wait), as_bytes_mut(frame))
    })).unwrap_or(ERROR)
}

#[unsafe(no_mangle)]
unsafe extern "C" fn nm_soc_complete(dev: *const NmV2Device, conn: u32, reply: &NgpComplete) -> i32 {
    catch_unwind(AssertUnwindSafe(|| {
        request(unsafe { &*dev }, conn, NGP_METHOD_COMPLETE_SWAP, as_bytes(reply), &mut [])
    })).unwrap_or(ERROR)
}
