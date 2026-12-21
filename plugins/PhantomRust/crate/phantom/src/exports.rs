//! The symbols `PhScriptLibrary` resolves.
//!
//! Every one of them is wrapped: unwinding across the C ABI is undefined
//! behaviour, so a panicking script has to become a value the engine can read.
//! What it becomes is whatever "nothing happened" is for that call -- the same
//! answer a missing member gives, because from the engine's side they are the
//! same situation.

use crate::class;
use crate::ffi::*;
use crate::value::{free_wire, Value};
use std::ffi::{c_char, c_void, CStr, CString};
use std::panic::{catch_unwind, AssertUnwindSafe};

fn guard<R>(fallback: R, f: impl FnOnce() -> R) -> R {
    match catch_unwind(AssertUnwindSafe(f)) {
        Ok(value) => value,
        Err(_) => fallback,
    }
}

unsafe fn text(pointer: *const c_char) -> String {
    if pointer.is_null() {
        String::new()
    } else {
        CStr::from_ptr(pointer).to_string_lossy().into_owned()
    }
}

#[no_mangle]
pub extern "C" fn ph_abi_version() -> u32 {
    PH_ABI_VERSION
}

/// # Safety
/// `api` points at a PhScriptHostApi that outlives this library, which it does:
/// the engine's table is static.
#[no_mangle]
pub unsafe extern "C" fn ph_install_host(api: *const PhScriptHostApi) {
    guard((), || {
        install_host(api);
        // Now that there is somewhere to report to, a panic says where it came
        // from instead of going to a stderr nobody is reading. Installed here
        // rather than at load because before this there is no host to tell.
        std::panic::set_hook(Box::new(|info| {
            // The payload alone, since the location travels separately and the
            // log shows it -- repeating it in the text says it twice.
            let payload = info
                .payload()
                .downcast_ref::<&str>()
                .map(|text| text.to_string())
                .or_else(|| info.payload().downcast_ref::<String>().cloned())
                .unwrap_or_else(|| info.to_string());
            match info.location() {
                Some(at) => crate::object::log_at(
                    3,
                    at.file(),
                    at.line(),
                    &format!("script panicked: {payload}"),
                ),
                None => crate::object::log(3, &format!("script panicked: {info}")),
            }
        }));
    })
}

#[no_mangle]
pub extern "C" fn ph_describe() -> *mut c_char {
    guard(std::ptr::null_mut(), || {
        let json = class::describe_json();
        CString::new(json)
            .unwrap_or_default()
            .into_raw()
    })
}

/// # Safety
/// `text` came from [`ph_describe`] and is not used again.
#[no_mangle]
pub unsafe extern "C" fn ph_free_string(text: *mut c_char) {
    if !text.is_null() {
        let _ = catch_unwind(AssertUnwindSafe(|| drop(CString::from_raw(text))));
    }
}

/// # Safety
/// `class_name` is a NUL-terminated UTF-8 string; `host` is the engine object
/// carrying this script, and outlives the instance.
#[no_mangle]
pub unsafe extern "C" fn ph_create(class_name: *const c_char, host: *mut c_void) -> u64 {
    guard(0, || class::create_instance(&text(class_name), host))
}

#[no_mangle]
pub extern "C" fn ph_destroy(handle: u64) {
    guard((), || class::destroy_instance(handle))
}

/// # Safety
/// `name` is a NUL-terminated UTF-8 string.
#[no_mangle]
pub unsafe extern "C" fn ph_has(handle: u64, name: *const c_char) -> i32 {
    guard(0, || {
        let name = text(name);
        class::with_instance(handle, 0, |object| object.ph_has(&name) as i32)
    })
}

/// # Safety
/// `name` is a NUL-terminated UTF-8 string. The returned value is freed with
/// [`ph_free_value`].
#[no_mangle]
pub unsafe extern "C" fn ph_get(handle: u64, name: *const c_char) -> PhScriptValue {
    guard(PhScriptValue::default(), || {
        let name = text(name);
        let value = class::with_instance(handle, Value::Null, |object| object.ph_get(&name));
        value.into_wire()
    })
}

/// # Safety
/// `name` is a NUL-terminated UTF-8 string; `value` is owned by the caller and
/// valid for this call.
#[no_mangle]
pub unsafe extern "C" fn ph_set(
    handle: u64,
    name: *const c_char,
    value: PhScriptValue,
) -> i32 {
    guard(0, || {
        let name = text(name);
        let converted = Value::borrow_from(&value);
        class::with_instance(handle, 0, |object| {
            object.ph_set(&name, &converted) as i32
        })
    })
}

/// # Safety
/// `args` points at `arg_count` values owned by the caller and valid for this
/// call. The returned value is freed with [`ph_free_value`].
#[no_mangle]
pub unsafe extern "C" fn ph_call(
    handle: u64,
    name: *const c_char,
    args: *const PhScriptValue,
    arg_count: i32,
) -> PhScriptValue {
    guard(PhScriptValue::default(), || {
        let name = text(name);
        let mut converted = Vec::new();
        if !args.is_null() && arg_count > 0 {
            for i in 0..arg_count as isize {
                converted.push(Value::borrow_from(&*args.offset(i)));
            }
        }
        let answer = class::with_instance(handle, Value::Null, |object| {
            object.ph_call(&name, &converted)
        });
        answer.into_wire()
    })
}

/// # Safety
/// `value` came from [`ph_get`] or [`ph_call`] and is not used again.
#[no_mangle]
pub unsafe extern "C" fn ph_free_value(value: PhScriptValue) {
    let _ = catch_unwind(AssertUnwindSafe(|| free_wire(value)));
}

// --- Signal rate ------------------------------------------------------------
//
// None of these produce a Value, and that is the whole point: every call in
// the section above allocates one, and an allocation inside the device
// callback is a dropout. What crosses here is numbers.
//
// A build with no signal classes still exports these; the engine asks
// ph_audio_is_processor first and stops if the answer is no.

#[no_mangle]
pub unsafe extern "C" fn ph_audio_is_processor(class_name: *const c_char) -> i32 {
    guard(0, || {
        i32::from(crate::audio::factory_for(&text(class_name)).is_some())
    })
}

/// # Safety
/// `class_name` is a NUL-terminated string valid for this call.
#[no_mangle]
pub unsafe extern "C" fn ph_audio_create(
    class_name: *const c_char,
    sample_rate: i32,
    block_size: i32,
    input_channels: i32,
    output_channels: i32,
) -> *mut c_void {
    guard(std::ptr::null_mut(), || {
        let Some(factory) = crate::audio::factory_for(&text(class_name)) else {
            return std::ptr::null_mut();
        };
        let mut state = Box::new(crate::audio::ProcessorState::new(factory()));
        state.processor.prepare(&crate::audio::AudioSetup {
            sample_rate,
            block_size,
            input_channels,
            output_channels,
        });
        Box::into_raw(state) as *mut c_void
    })
}

/// # Safety
/// `state` came from ph_audio_create and is not used again.
#[no_mangle]
pub unsafe extern "C" fn ph_audio_destroy(state: *mut c_void) {
    guard((), || {
        if !state.is_null() {
            drop(Box::from_raw(state as *mut crate::audio::ProcessorState));
        }
    })
}

/// # Safety
/// `state` came from ph_audio_create.
#[no_mangle]
pub unsafe extern "C" fn ph_audio_prepare(
    state: *mut c_void,
    sample_rate: i32,
    block_size: i32,
    input_channels: i32,
    output_channels: i32,
) {
    guard((), || {
        if let Some(state) = (state as *mut crate::audio::ProcessorState).as_mut() {
            state.processor.prepare(&crate::audio::AudioSetup {
                sample_rate,
                block_size,
                input_channels,
                output_channels,
            });
        }
    })
}

/// # Safety
/// Called on the audio thread with the engine's own buffers, valid for the
/// length of the call.
#[no_mangle]
pub unsafe extern "C" fn ph_audio_process(
    state: *mut c_void,
    input: *const *const f32,
    input_channels: i32,
    output: *const *mut f32,
    output_channels: i32,
    frames: i32,
    params: *const f32,
    param_count: i32,
) {
    // Still guarded: a panic unwinding across this line is undefined
    // behaviour, and a block of silence is a far better answer than that.
    guard((), || {
        if let Some(state) = (state as *mut crate::audio::ProcessorState).as_mut() {
            state.run(
                input,
                input_channels,
                output,
                output_channels,
                frames,
                params,
                param_count.max(0) as usize,
            );
        }
    })
}

/// # Safety
/// `state` came from ph_audio_create.
#[no_mangle]
pub unsafe extern "C" fn ph_audio_reset(state: *mut c_void) {
    guard((), || {
        if let Some(state) = (state as *mut crate::audio::ProcessorState).as_mut() {
            state.processor.reset();
        }
    })
}
