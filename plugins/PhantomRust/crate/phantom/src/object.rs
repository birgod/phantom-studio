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

/// A handle the engine gave this side: what every engine object is held by.
///
/// A script keeps what it is handed -- in a field, past the call -- while the
/// scene may delete the object at any time. The handle is how every later use
/// finds out: the engine watches the object through it, and answers for one
/// that is gone instead of reaching freed memory. Dropped, it is given back;
/// cloned, the engine makes another.
pub struct ObjectRef(*mut c_void);

impl ObjectRef {
    /// Takes a handle the engine handed over with ownership.
    ///
    /// # Safety
    /// `pointer` is a handle the engine handed over, not taken twice.
    pub(crate) unsafe fn adopt(pointer: *mut c_void) -> Option<Self> {
        (!pointer.is_null()).then_some(Self(pointer))
    }

    /// Keeps a handle of its own to one the engine only lent for a call.
    pub fn retain(pointer: *mut c_void) -> Option<Self> {
        if pointer.is_null() {
            return None;
        }
        let host = host()?;
        let kept = unsafe { (host.retain_object)(pointer) };
        (!kept.is_null()).then_some(Self(kept))
    }

    pub fn as_raw(&self) -> *mut c_void {
        self.0
    }

    /// Hands the handle to the engine, which gives it back.
    pub(crate) fn into_raw(self) -> *mut c_void {
        let pointer = self.0;
        std::mem::forget(self);
        pointer
    }

    /// False once the object behind it is gone.
    pub fn is_alive(&self) -> bool {
        host().is_some_and(|host| unsafe { (host.is_alive)(self.0) } != 0)
    }

    // What makes two handles the same object: the engine's answer, since each
    // read of one hands over a handle of its own.
    fn key(&self) -> *mut c_void {
        host().map_or(self.0, |host| unsafe { (host.object_key)(self.0) })
    }
}

impl Clone for ObjectRef {
    fn clone(&self) -> Self {
        Self::retain(self.0).expect("the engine handed back no handle")
    }
}

impl Drop for ObjectRef {
    fn drop(&mut self) {
        if let Some(host) = host() {
            unsafe { (host.release_object)(self.0) };
        }
    }
}

impl PartialEq for ObjectRef {
    fn eq(&self, other: &Self) -> bool {
        self.0 == other.0 || self.key() == other.key()
    }
}

impl std::fmt::Debug for ObjectRef {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_tuple("ObjectRef").field(&self.0).finish()
    }
}

// Letting go of one only lets go of the handle -- the engine object is watched,
// not owned -- so it may happen on any thread.
unsafe impl Send for ObjectRef {}

#[derive(Debug, Clone, PartialEq)]
pub struct PhObject {
    handle: ObjectRef,
    /// The engine's reflected name for what this points at. Carried rather than
    /// asked for, because not everything reachable from a script is a PhObject
    /// -- a Vector3f is a plain value with no vtable to ask.
    type_name: String,
}

impl PhObject {
    /// Keeps a handle of its own to an object the engine lent for a call.
    pub fn from_raw(pointer: *mut c_void, type_name: impl Into<String>) -> Option<Self> {
        Some(Self::from_ref(ObjectRef::retain(pointer)?, type_name))
    }

    pub fn from_ref(handle: ObjectRef, type_name: impl Into<String>) -> Self {
        Self {
            handle,
            type_name: type_name.into(),
        }
    }

    pub fn as_raw(&self) -> *mut c_void {
        self.handle.as_raw()
    }

    pub fn type_name(&self) -> &str {
        &self.type_name
    }

    /// False once the engine object is gone. A script that keeps one in a
    /// field asks this before using it: reading a gone one logs what was there
    /// and gives `Value::Null`.
    pub fn is_alive(&self) -> bool {
        self.handle.is_alive()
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
                self.handle.as_raw(),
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
            unsafe { (host.set_property)(self.handle.as_raw(), kind.as_ptr(), member.as_ptr(), wire) };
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

        let wire: Vec<PhScriptValue> = args.iter().cloned().map(Value::into_wire).collect();
        let answer = unsafe {
            (host.call_method)(
                self.handle.as_raw(),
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

impl crate::value::ToValue for PhObject {
    fn to_value(&self) -> Value {
        Value::Object(self.handle.clone(), self.type_name.clone())
    }
}

impl crate::value::FromValue for PhObject {
    fn from_value(value: &Value) -> Option<Self> {
        match value {
            Value::Object(handle, name) => {
                Some(PhObject::from_ref(handle.clone(), name.clone()))
            }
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
// unmapped (see PhScriptLibrary). This one costs nothing.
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
    let wire: Vec<PhScriptValue> = args.iter().cloned().map(Value::into_wire).collect();
    let answer =
        unsafe { (host.create_object)(kind.as_ptr(), wire.as_ptr(), wire.len() as i32) };
    for value in &wire {
        unsafe { crate::value::free_wire(*value) };
    }
    unsafe { Value::take_from_host(answer) }
}

// --- Diagnostics ------------------------------------------------------------

/// The engine's log is one for every language, so the message says whose it is.
fn labelled(message: &str) -> Result<CString, std::ffi::NulError> {
    CString::new(format!("Rust: {message}"))
}

pub fn log(level: i32, message: &str) {
    if let (Some(host), Ok(text)) = (host(), labelled(message)) {
        unsafe { (host.log)(level, text.as_ptr()) };
    }
}

/// `log` at a place in the source, which the editor can open.
pub fn log_at(level: i32, file: &str, line: u32, message: &str) {
    if let (Some(host), Ok(file), Ok(text)) =
        (host(), CString::new(file), labelled(message))
    {
        unsafe { (host.log_at)(level, file.as_ptr(), line as i32, text.as_ptr()) };
    }
}

/// What `print!` in a script reaches. Assembled into lines on the engine side,
/// so a fragment without a newline is not an entry of its own.
pub fn output(stream: i32, text: &str) {
    if let (Some(host), Ok(owned)) = (host(), CString::new(text)) {
        unsafe { (host.output)(c"rust".as_ptr(), stream, owned.as_ptr()) };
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
