//! The C ABI, mirroring PhRustAbi.hpp field for field.
//!
//! Both halves of this boundary are written by hand, in two languages, so the
//! order of these fields is a contract that nothing checks at compile time.
//! `ph_abi_version` is what catches a mismatch, which is why it is asked before
//! any struct crosses.

use std::ffi::{c_char, c_void};

pub const PH_ABI_VERSION: u32 = 6;

pub const PH_VALUE_NULL: i32 = 0;
pub const PH_VALUE_BOOL: i32 = 1;
pub const PH_VALUE_INT: i32 = 2;
pub const PH_VALUE_DOUBLE: i32 = 3;
pub const PH_VALUE_STRING: i32 = 4;
pub const PH_VALUE_OBJECT: i32 = 5;
pub const PH_VALUE_LIST: i32 = 6;
pub const PH_VALUE_MAP: i32 = 7;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct PhRustValue {
    pub kind: i32,
    pub integer: i64,
    pub number: f64,
    pub text: *const c_char,
    pub object: *mut c_void,
    pub type_name: *const c_char,
    pub owner: *mut c_void,
    pub items: *const PhRustValue,
    pub count: i32,
}

impl Default for PhRustValue {
    fn default() -> Self {
        Self {
            kind: PH_VALUE_NULL,
            integer: 0,
            number: 0.0,
            text: std::ptr::null(),
            object: std::ptr::null_mut(),
            type_name: std::ptr::null(),
            owner: std::ptr::null_mut(),
            items: std::ptr::null(),
            count: 0,
        }
    }
}

// Sound to send between threads: every pointer in here is either owned by the
// side that made it or borrowed for the length of one call, and a script runs
// on whichever runtime thread owns its scene.
unsafe impl Send for PhRustValue {}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct PhRustHostApi {
    pub get_property:
        unsafe extern "C" fn(*mut c_void, *const c_char, *const c_char) -> PhRustValue,
    pub set_property:
        unsafe extern "C" fn(*mut c_void, *const c_char, *const c_char, PhRustValue) -> i32,
    pub call_method: unsafe extern "C" fn(
        *mut c_void,
        *const c_char,
        *const c_char,
        *const PhRustValue,
        i32,
    ) -> PhRustValue,
    pub type_name: unsafe extern "C" fn(*mut c_void) -> *const c_char,
    pub free_string: unsafe extern "C" fn(*const c_char),
    pub free_list: unsafe extern "C" fn(*const PhRustValue),
    pub release_object: unsafe extern "C" fn(*mut c_void),
    pub create_object:
        unsafe extern "C" fn(*const c_char, *const PhRustValue, i32) -> PhRustValue,
    pub log: unsafe extern "C" fn(i32, *const c_char),
    pub output: unsafe extern "C" fn(i32, *const c_char),
    pub log_at: unsafe extern "C" fn(i32, *const c_char, i32, *const c_char),
    pub retain_object: unsafe extern "C" fn(*mut c_void) -> *mut c_void,
    pub is_alive: unsafe extern "C" fn(*mut c_void) -> i32,
    pub object_key: unsafe extern "C" fn(*mut c_void) -> *mut c_void,
    pub connect_signal: unsafe extern "C" fn(
        *mut c_void,
        *const c_char,
        unsafe extern "C" fn(*mut c_void, PhRustValue),
        *mut c_void,
        unsafe extern "C" fn(*mut c_void),
    ) -> u64,
    pub disconnect_signal: unsafe extern "C" fn(*mut c_void, *const c_char, u64),
    pub emit_signal: unsafe extern "C" fn(*mut c_void, *const c_char, PhRustValue),
}

unsafe impl Send for PhRustHostApi {}
unsafe impl Sync for PhRustHostApi {}

// Installed once, immediately after the engine loads this library, and never
// replaced: a generation is a whole library, so there is no moment at which
// this could change under a running script.
static mut HOST: Option<PhRustHostApi> = None;

/// # Safety
/// Called by the engine on the loading thread before anything else runs.
pub unsafe fn install_host(api: *const PhRustHostApi) {
    if !api.is_null() {
        HOST = Some(*api);
    }
}

/// The engine's side of the boundary, or `None` before it was installed.
///
/// Not an error to be missing: a script's `Default` runs while the class is
/// being described, which happens before any object exists to talk to.
pub fn host() -> Option<&'static PhRustHostApi> {
    // Safe in practice for the reason above: written once, on one thread,
    // before any script can run.
    unsafe { (*std::ptr::addr_of!(HOST)).as_ref() }
}
