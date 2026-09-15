//! An engine object, seen from a script.
//!
//! Dynamic: every access is a reflected lookup by name, exactly as the Python
//! binding works. The generated `phantom_engine` crate puts typed wrappers in
//! front of this, so a script writes `node.position()` rather than
//! `node.get("position")` -- but this is what those wrappers stand on, and a
//! type nothing generated for is still reachable through it.

use crate::ffi::*;
use crate::value::Value;
use std::ffi::{c_void, CStr, CString};

#[derive(Debug, Clone, PartialEq)]
pub struct PhObject {
    pointer: *mut c_void,
    /// The engine's reflected name for what this points at. Carried rather than
    /// asked for, because not everything reachable from a script is a PhObject
    /// -- a Vector3f is a plain value with no vtable to ask.
    type_name: String,
}

impl PhObject {
    pub fn from_raw(pointer: *mut c_void, type_name: impl Into<String>) -> Option<Self> {
        if pointer.is_null() {
            return None;
        }
        Some(Self {
            pointer,
            type_name: type_name.into(),
        })
    }

    pub fn as_raw(&self) -> *mut c_void {
        self.pointer
    }

    pub fn type_name(&self) -> &str {
        &self.type_name
    }

    /// Reads a property. `Value::Null` when there is no such member, when the
    /// engine refused, or when there is no host yet -- a script asking for
    /// something that is not there gets nothing, not a crash.
    pub fn get(&self, name: &str) -> Value {
        let Some(host) = host() else {
            return Value::Null;
        };
        let (Ok(member), Ok(kind)) = (CString::new(name), CString::new(self.type_name.as_str()))
        else {
            return Value::Null;
        };
        unsafe {
            Value::take_from_host((host.get_property)(
                self.pointer,
                kind.as_ptr(),
                member.as_ptr(),
            ))
        }
    }

    /// Writes a property. False when the engine would not take it.
    pub fn set(&self, name: &str, value: Value) -> bool {
        let Some(host) = host() else {
            return false;
        };
        let (Ok(member), Ok(kind)) = (CString::new(name), CString::new(self.type_name.as_str()))
        else {
            return false;
        };
        let wire = value.into_wire();
        let accepted =
            unsafe { (host.set_property)(self.pointer, kind.as_ptr(), member.as_ptr(), wire) };
        // Ours to free: this side allocated it, even though the engine is what
        // read it.
        unsafe { crate::value::free_wire(wire) };
        accepted != 0
    }

    /// Calls a method by name.
    pub fn call(&self, name: &str, args: &[Value]) -> Value {
        let Some(host) = host() else {
            return Value::Null;
        };
        let (Ok(member), Ok(kind)) = (CString::new(name), CString::new(self.type_name.as_str()))
        else {
            return Value::Null;
        };

        let wire: Vec<PhRustValue> = args.iter().cloned().map(Value::into_wire).collect();
        let answer = unsafe {
            (host.call_method)(
                self.pointer,
                kind.as_ptr(),
                member.as_ptr(),
                wire.as_ptr(),
                wire.len() as i32,
            )
        };
        for value in &wire {
            unsafe { crate::value::free_wire(*value) };
        }
        unsafe { Value::take_from_host(answer) }
    }
}

// A script runs on whichever runtime thread owns its scene, and the engine's
// own rule is that a scene object is only touched on that thread. The pointer
// travels with the instance that holds it, so it is no more shared than the
// instance is.
unsafe impl Send for PhObject {}

impl crate::value::ToValue for PhObject {
    fn to_value(&self) -> Value {
        Value::Object(self.pointer, self.type_name.clone())
    }
}

impl crate::value::FromValue for PhObject {
    fn from_value(value: &Value) -> Option<Self> {
        match value {
            Value::Object(pointer, name) => PhObject::from_raw(*pointer, name.clone()),
            _ => None,
        }
    }
}

// --- The object a script is attached to -------------------------------------
//
// A thread-local rather than a field, because the alternative is a hidden
// member on every script struct -- which would break the `Self { .. }` literal
// an author writes in `Default`. A script only ever runs on the thread that
// owns its scene, and only inside a dispatch, so "the object being run right
// now" is well defined exactly when a script can ask for it.
//
// A Cell of a raw pointer has no destructor, which matters here more than
// usual: a thread-local *with* one is what stops a library from ever being
// unmapped (see PhRustLibrary). This one costs nothing.
thread_local! {
    static CURRENT: std::cell::Cell<*mut c_void> =
        const { std::cell::Cell::new(std::ptr::null_mut()) };
}

/// Makes `host` the object a script call runs against. Returns what it
/// replaced, which the caller restores -- a hook may call into the engine and
/// come back out into another script.
pub fn enter(host: *mut c_void) -> *mut c_void {
    CURRENT.with(|current| current.replace(host))
}

pub fn leave(previous: *mut c_void) {
    CURRENT.with(|current| current.set(previous));
}

/// The engine object carrying the script that is running: the component, the
/// node, the graph node. `None` outside a call.
pub fn host_object() -> Option<PhObject> {
    let pointer = CURRENT.with(|current| current.get());
    if pointer.is_null() {
        return None;
    }
    PhObject::from_raw(pointer, type_name_of(pointer))
}

/// Builds an engine object of a reflected type. What `Vector3f::new(..)` runs
/// in the generated crate.
pub fn create(type_name: &str, args: &[Value]) -> Value {
    let Some(host) = host() else {
        return Value::Null;
    };
    let Ok(kind) = CString::new(type_name) else {
        return Value::Null;
    };
    let wire: Vec<PhRustValue> = args.iter().cloned().map(Value::into_wire).collect();
    let answer =
        unsafe { (host.create_object)(kind.as_ptr(), wire.as_ptr(), wire.len() as i32) };
    for value in &wire {
        unsafe { crate::value::free_wire(*value) };
    }
    unsafe { Value::take_from_host(answer) }
}

// --- Diagnostics ------------------------------------------------------------

pub fn log(level: i32, message: &str) {
    if let (Some(host), Ok(text)) = (host(), CString::new(message)) {
        unsafe { (host.log)(level, text.as_ptr()) };
    }
}

/// `log` at a place in the source, which the editor can open.
pub fn log_at(level: i32, file: &str, line: u32, message: &str) {
    if let (Some(host), Ok(file), Ok(text)) =
        (host(), CString::new(file), CString::new(message))
    {
        unsafe { (host.log_at)(level, file.as_ptr(), line as i32, text.as_ptr()) };
    }
}

/// What `print!` in a script reaches. Assembled into lines on the engine side,
/// so a fragment without a newline is not an entry of its own.
pub fn output(stream: i32, text: &str) {
    if let (Some(host), Ok(owned)) = (host(), CString::new(text)) {
        unsafe { (host.output)(stream, owned.as_ptr()) };
    }
}

/// The reflected name of an engine object, asked of the object itself.
pub fn type_name_of(pointer: *mut c_void) -> String {
    let Some(host) = host() else {
        return String::new();
    };
    unsafe {
        let raw = (host.type_name)(pointer);
        if raw.is_null() {
            return String::new();
        }
        let name = CStr::from_ptr(raw).to_string_lossy().into_owned();
        (host.free_string)(raw);
        name
    }
}
