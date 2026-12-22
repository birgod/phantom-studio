//! What travels across the boundary, in Rust terms.
//!
//! `Value` is the owned, safe form; `PhScriptValue` is the wire form. Everything
//! a script reads arrives as the first, and everything it returns leaves as the
//! second -- with ownership of the allocations going to whoever will free them,
//! which is always the side that made them.

use crate::ffi::*;
use crate::object::ObjectRef;
use std::collections::BTreeMap;
use std::ffi::{c_char, CStr, CString};

#[derive(Debug, Clone, PartialEq, Default)]
pub enum Value {
    #[default]
    Null,
    Bool(bool),
    Int(i64),
    Double(f64),
    String(String),
    /// A handle to an object, and the reflected name of what it is. Scripts
    /// see this through [`crate::object::PhObject`] rather than raw.
    Object(ObjectRef, String),
    List(Vec<Value>),
    Map(BTreeMap<String, Value>),
}

// The pointer in `Object` is an engine object, and the engine's own rule is
// that one is only touched on the thread that owns its scene. A Value travels
// with the script call it belongs to and never outlives it, so it is no more
// shared than the call is -- the same claim `PhObject` and the wire struct
// make, for the same reason.
//
// Needed because the class registry is a static, and a static must be Sync.
unsafe impl Send for Value {}

impl Value {
    pub fn as_f64(&self) -> Option<f64> {
        match self {
            Value::Double(v) => Some(*v),
            Value::Int(v) => Some(*v as f64),
            Value::Bool(v) => Some(if *v { 1.0 } else { 0.0 }),
            _ => None,
        }
    }

    pub fn as_i64(&self) -> Option<i64> {
        match self {
            Value::Int(v) => Some(*v),
            Value::Double(v) => Some(*v as i64),
            Value::Bool(v) => Some(*v as i64),
            _ => None,
        }
    }

    pub fn as_bool(&self) -> Option<bool> {
        match self {
            Value::Bool(v) => Some(*v),
            Value::Int(v) => Some(*v != 0),
            _ => None,
        }
    }

    pub fn as_str(&self) -> Option<&str> {
        match self {
            Value::String(v) => Some(v),
            _ => None,
        }
    }

    /// Reads a value the *engine* produced, then hands its allocations back to
    /// the engine. Freeing them on this side would use the wrong allocator:
    /// each cdylib links its own copy of the standard library.
    ///
    /// # Safety
    /// `value` must be one the host API just returned, and not used again.
    pub unsafe fn take_from_host(value: PhScriptValue) -> Value {
        // The handles come with it: an object read is the script's to keep.
        let result = Value::read(&value, true);
        if let Some(host) = host() {
            Value::free_from_host(host, &value);
        }
        result
    }

    // Each element of a list has strings of its own: freeing only the list
    // leaks them.
    unsafe fn free_from_host(host: &PhScriptHostApi, value: &PhScriptValue) {
        if !value.text.is_null() {
            (host.free_string)(value.text);
        }
        if !value.type_name.is_null() {
            (host.free_string)(value.type_name);
        }
        if !value.items.is_null() {
            for i in 0..value.count.max(0) as isize {
                Value::free_from_host(host, &*value.items.offset(i));
            }
            (host.free_list)(value.items);
        }
    }

    /// Reads without taking ownership of anything, for a value the caller still
    /// owns -- the arguments of a call, which the engine frees when it returns.
    ///
    /// # Safety
    /// Every pointer in `value` must be valid for the length of this call.
    pub unsafe fn borrow_from(value: &PhScriptValue) -> Value {
        Value::read(value, false)
    }

    // `take`: the handles in `value` become this side's. Otherwise each object
    // gets a handle of its own, and the engine keeps what it lent.
    unsafe fn read(value: &PhScriptValue, take: bool) -> Value {
        let text = |ptr: *const c_char| {
            if ptr.is_null() {
                String::new()
            } else {
                CStr::from_ptr(ptr).to_string_lossy().into_owned()
            }
        };
        let elements = |count: i32, items: *const PhScriptValue| {
            let mut out = Vec::new();
            if !items.is_null() && count > 0 {
                for i in 0..count as isize {
                    out.push(Value::read(&*items.offset(i), take));
                }
            }
            out
        };

        match value.kind {
            PH_VALUE_BOOL => Value::Bool(value.integer != 0),
            PH_VALUE_INT => Value::Int(value.integer),
            PH_VALUE_DOUBLE => Value::Double(value.number),
            PH_VALUE_STRING => Value::String(text(value.text)),
            PH_VALUE_OBJECT => {
                let handle = if take && !value.owner.is_null() {
                    ObjectRef::adopt(value.owner)
                } else {
                    ObjectRef::retain(value.object)
                };
                match handle {
                    Some(handle) => Value::Object(handle, text(value.type_name)),
                    None => Value::Null,
                }
            }
            PH_VALUE_LIST => Value::List(elements(value.count, value.items)),
            PH_VALUE_MAP => {
                // Laid out flat as key, value, key, value -- `count` is how many
                // values are in the block, not how many entries.
                let flat = elements(value.count, value.items);
                let mut map = BTreeMap::new();
                for pair in flat.chunks_exact(2) {
                    let key = match &pair[0] {
                        Value::String(s) => s.clone(),
                        other => format!("{other:?}"),
                    };
                    map.insert(key, pair[1].clone());
                }
                Value::Map(map)
            }
            _ => Value::Null,
        }
    }

    /// Converts to the wire form, allocating on *this* side. The engine gives
    /// every such value back through `ph_free_value`.
    pub fn into_wire(self) -> PhScriptValue {
        let mut out = PhScriptValue::default();
        match self {
            Value::Null => {}
            Value::Bool(v) => {
                out.kind = PH_VALUE_BOOL;
                out.integer = v as i64;
            }
            Value::Int(v) => {
                out.kind = PH_VALUE_INT;
                out.integer = v;
            }
            Value::Double(v) => {
                out.kind = PH_VALUE_DOUBLE;
                out.number = v;
            }
            Value::String(v) => {
                out.kind = PH_VALUE_STRING;
                out.text = into_c_string(v);
            }
            Value::Object(handle, name) => {
                // Handed to the engine with the value, and given back when the
                // value is freed (free_wire).
                out.kind = PH_VALUE_OBJECT;
                out.object = handle.into_raw();
                out.owner = out.object;
                out.type_name = into_c_string(name);
            }
            Value::List(items) => {
                out.kind = PH_VALUE_LIST;
                let (ptr, count) = into_block(items);
                out.items = ptr;
                out.count = count;
            }
            Value::Map(entries) => {
                out.kind = PH_VALUE_MAP;
                let mut flat = Vec::with_capacity(entries.len() * 2);
                for (key, value) in entries {
                    flat.push(Value::String(key));
                    flat.push(value);
                }
                let (ptr, count) = into_block(flat);
                out.items = ptr;
                out.count = count;
            }
        }
        out
    }
}

fn into_c_string(text: String) -> *const c_char {
    // A NUL inside is a script's own doing and must not become a panic at the
    // boundary; the text is truncated at it, which is what C would see anyway.
    match CString::new(text) {
        Ok(owned) => owned.into_raw(),
        Err(error) => {
            let bytes = error.into_vec();
            let cut = bytes.iter().position(|b| *b == 0).unwrap_or(bytes.len());
            CString::new(&bytes[..cut]).unwrap_or_default().into_raw()
        }
    }
}

fn into_block(items: Vec<Value>) -> (*const PhScriptValue, i32) {
    if items.is_empty() {
        return (std::ptr::null(), 0);
    }
    let wire: Vec<PhScriptValue> = items.into_iter().map(Value::into_wire).collect();
    let count = wire.len() as i32;
    let boxed = wire.into_boxed_slice();
    (Box::into_raw(boxed) as *const PhScriptValue, count)
}

/// Frees a wire value this side produced, including anything it owns.
///
/// # Safety
/// `value` must have come from [`Value::into_wire`] and not been freed.
pub unsafe fn free_wire(value: PhScriptValue) {
    if !value.owner.is_null() {
        if let Some(host) = host() {
            (host.release_object)(value.owner);
        }
    }
    if !value.text.is_null() {
        drop(CString::from_raw(value.text as *mut c_char));
    }
    if !value.type_name.is_null() {
        drop(CString::from_raw(value.type_name as *mut c_char));
    }
    if !value.items.is_null() && value.count > 0 {
        let slice =
            std::slice::from_raw_parts_mut(value.items as *mut PhScriptValue, value.count as usize);
        let boxed = Box::from_raw(slice as *mut [PhScriptValue]);
        for element in boxed.iter() {
            free_wire(*element);
        }
    }
}

// --- Conversion for a script's own field types ------------------------------
//
// What the derive macro uses to move a member in and out of a Value. Only the
// types a member may be declared as are here: anything else is a compile error
// at the member, which is where it belongs.

pub trait FromValue: Sized {
    fn from_value(value: &Value) -> Option<Self>;
}

pub trait ToValue {
    fn to_value(&self) -> Value;
}

macro_rules! numeric {
    ($($t:ty),*) => {$(
        impl FromValue for $t {
            fn from_value(value: &Value) -> Option<Self> {
                value.as_f64().map(|v| v as $t)
            }
        }
        impl ToValue for $t {
            fn to_value(&self) -> Value {
                Value::Double(*self as f64)
            }
        }
    )*};
}
numeric!(f32, f64);

macro_rules! integral {
    ($($t:ty),*) => {$(
        impl FromValue for $t {
            fn from_value(value: &Value) -> Option<Self> {
                value.as_i64().map(|v| v as $t)
            }
        }
        impl ToValue for $t {
            fn to_value(&self) -> Value {
                Value::Int(*self as i64)
            }
        }
    )*};
}
integral!(i8, i16, i32, i64, u8, u16, u32, u64, usize, isize);

impl FromValue for bool {
    fn from_value(value: &Value) -> Option<Self> {
        value.as_bool()
    }
}
impl ToValue for bool {
    fn to_value(&self) -> Value {
        Value::Bool(*self)
    }
}

impl FromValue for String {
    fn from_value(value: &Value) -> Option<Self> {
        value.as_str().map(str::to_owned)
    }
}
impl ToValue for String {
    fn to_value(&self) -> Value {
        Value::String(self.clone())
    }
}

// What a signal that carries nothing carries.
impl FromValue for () {
    fn from_value(_value: &Value) -> Option<Self> {
        Some(())
    }
}
impl ToValue for () {
    fn to_value(&self) -> Value {
        Value::Null
    }
}

impl<T: FromValue> FromValue for Option<T> {
    fn from_value(value: &Value) -> Option<Self> {
        match value {
            Value::Null => Some(None),
            other => Some(T::from_value(other)),
        }
    }
}
impl<T: ToValue> ToValue for Option<T> {
    fn to_value(&self) -> Value {
        match self {
            Some(value) => value.to_value(),
            None => Value::Null,
        }
    }
}

impl<T: FromValue> FromValue for Vec<T> {
    fn from_value(value: &Value) -> Option<Self> {
        match value {
            Value::List(items) => items.iter().map(T::from_value).collect(),
            _ => None,
        }
    }
}
impl<T: ToValue> ToValue for Vec<T> {
    fn to_value(&self) -> Value {
        Value::List(self.iter().map(T::to_value).collect())
    }
}

impl<T: FromValue> FromValue for std::collections::HashMap<String, T> {
    fn from_value(value: &Value) -> Option<Self> {
        match value {
            Value::Map(entries) => entries
                .iter()
                .map(|(key, value)| T::from_value(value).map(|v| (key.clone(), v)))
                .collect(),
            _ => None,
        }
    }
}
impl<T: ToValue> ToValue for std::collections::HashMap<String, T> {
    fn to_value(&self) -> Value {
        Value::Map(
            self.iter()
                .map(|(key, value)| (key.clone(), value.to_value()))
                .collect(),
        )
    }
}

impl<T: FromValue> FromValue for BTreeMap<String, T> {
    fn from_value(value: &Value) -> Option<Self> {
        match value {
            Value::Map(entries) => entries
                .iter()
                .map(|(key, value)| T::from_value(value).map(|v| (key.clone(), v)))
                .collect(),
            _ => None,
        }
    }
}
impl<T: ToValue> ToValue for BTreeMap<String, T> {
    fn to_value(&self) -> Value {
        Value::Map(
            self.iter()
                .map(|(key, value)| (key.clone(), value.to_value()))
                .collect(),
        )
    }
}

impl FromValue for Value {
    fn from_value(value: &Value) -> Option<Self> {
        Some(value.clone())
    }
}
impl ToValue for Value {
    fn to_value(&self) -> Value {
        self.clone()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::ffi::c_void;
    use std::sync::atomic::{AtomicUsize, Ordering};

    static STRINGS: AtomicUsize = AtomicUsize::new(0);
    static LISTS: AtomicUsize = AtomicUsize::new(0);

    unsafe extern "C" fn free_string(text: *const c_char) {
        drop(CString::from_raw(text as *mut c_char));
        STRINGS.fetch_sub(1, Ordering::SeqCst);
    }
    // The test's lists are leaked: freeing one needs its length.
    unsafe extern "C" fn free_list(_: *const PhScriptValue) {
        LISTS.fetch_sub(1, Ordering::SeqCst);
    }
    unsafe extern "C" fn get_property(
        _: *mut c_void,
        _: *const c_char,
        _: *const c_char,
    ) -> PhScriptValue {
        PhScriptValue::default()
    }
    unsafe extern "C" fn set_property(
        _: *mut c_void,
        _: *const c_char,
        _: *const c_char,
        _: PhScriptValue,
    ) -> i32 {
        0
    }
    unsafe extern "C" fn call_method(
        _: *mut c_void,
        _: *const c_char,
        _: *const c_char,
        _: *const PhScriptValue,
        _: i32,
    ) -> PhScriptValue {
        PhScriptValue::default()
    }
    unsafe extern "C" fn type_name(_: *mut c_void) -> *const c_char {
        std::ptr::null()
    }
    unsafe extern "C" fn object(_: *mut c_void) {}
    unsafe extern "C" fn create_object(
        _: *const c_char,
        _: *const PhScriptValue,
        _: i32,
    ) -> PhScriptValue {
        PhScriptValue::default()
    }
    unsafe extern "C" fn log(_: i32, _: *const c_char) {}
    unsafe extern "C" fn output(_: *const c_char, _: i32, _: *const c_char) {}
    unsafe extern "C" fn log_at(_: i32, _: *const c_char, _: i32, _: *const c_char) {}
    unsafe extern "C" fn same(object: *mut c_void) -> *mut c_void {
        object
    }
    unsafe extern "C" fn is_alive(_: *mut c_void) -> i32 {
        1
    }
    unsafe extern "C" fn connect_signal(
        _: *mut c_void,
        _: *const c_char,
        _: unsafe extern "C" fn(*mut c_void, PhScriptValue),
        _: *mut c_void,
        _: unsafe extern "C" fn(*mut c_void),
    ) -> u64 {
        0
    }
    unsafe extern "C" fn disconnect_signal(_: *mut c_void, _: *const c_char, _: u64) {}
    unsafe extern "C" fn emit_signal(_: *mut c_void, _: *const c_char, _: PhScriptValue) {}

    fn host_string(text: &str) -> *const c_char {
        STRINGS.fetch_add(1, Ordering::SeqCst);
        CString::new(text).unwrap().into_raw()
    }

    fn host_list(items: Vec<PhScriptValue>) -> PhScriptValue {
        LISTS.fetch_add(1, Ordering::SeqCst);
        let count = items.len() as i32;
        PhScriptValue {
            kind: PH_VALUE_LIST,
            items: Box::leak(items.into_boxed_slice()).as_ptr(),
            count,
            ..Default::default()
        }
    }

    // Catches every allocation inside a list the engine answered with being
    // handed back, not only the list itself.
    #[test]
    fn a_taken_list_gives_back_everything_inside_it() {
        let api = PhScriptHostApi {
            get_property,
            set_property,
            call_method,
            type_name,
            free_string,
            free_list,
            release_object: object,
            create_object,
            log,
            output,
            log_at,
            retain_object: same,
            is_alive,
            object_key: same,
            connect_signal,
            disconnect_signal,
            emit_signal,
        };
        unsafe { install_host(&api) };

        let word = |text: &str| PhScriptValue {
            kind: PH_VALUE_STRING,
            text: host_string(text),
            ..Default::default()
        };
        let inner = host_list(vec![word("c")]);
        let outer = host_list(vec![word("a"), word("b"), inner]);

        let value = unsafe { Value::take_from_host(outer) };

        assert!(matches!(value, Value::List(ref items) if items.len() == 3));
        assert_eq!(STRINGS.load(Ordering::SeqCst), 0);
        assert_eq!(LISTS.load(Ordering::SeqCst), 0);
    }
}
