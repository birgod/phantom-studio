//! What a script class looks like to the engine, and the table of live objects.
//!
//! Rust has no reflection, so nothing here is discovered: the macro writes it
//! at compile time and each class registers itself as the library loads. What
//! the engine receives is the same description C# arrives at by walking its own
//! metadata, so `PhRustDomain` cannot tell which way it was produced.

use crate::value::{ToValue, Value};
use std::collections::HashMap;
use std::panic::{catch_unwind, resume_unwind, AssertUnwindSafe};
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::Mutex;

/// A live script object. Implemented by the macro, never by hand.
pub trait ScriptObject: Send {
    fn ph_has(&self, name: &str) -> bool;
    fn ph_get(&self, name: &str) -> Value;
    fn ph_set(&mut self, name: &str, value: &Value) -> bool;
    fn ph_call(&mut self, name: &str, args: &[Value]) -> Value;
}

/// The engine's name for the type a member is declared as.
///
/// A member whose type does not implement this cannot be exported, which is a
/// compile error at the member -- where the author can see what to do about it
/// -- rather than a member that silently fails to appear in the panel.
pub trait PhMemberType {
    const PH_TYPE: &'static str;
}

macro_rules! member_type {
    ($name:literal, $($t:ty),*) => {$(
        impl PhMemberType for $t { const PH_TYPE: &'static str = $name; }
    )*};
}
member_type!("double", f32, f64);
member_type!("int", i8, i16, i32, i64, u8, u16, u32, u64, usize, isize);
member_type!("bool", bool);
member_type!("string", String);

impl<T: PhMemberType> PhMemberType for Option<T> {
    // An exported reference is null until the editor fills it, so `Option<T>`
    // is how a script says "a T, or nothing yet" -- the same member, not a
    // different kind of one.
    const PH_TYPE: &'static str = T::PH_TYPE;
}

/// Dispatch for the hooks a class implements.
///
/// The blanket implementation is what a class with no hooks gets. The macro
/// writes an *inherent* method of the same name, which Rust resolves in
/// preference to a trait's -- so a class that implements hooks silently
/// replaces this, and one that does not still compiles.
pub trait PhDefaultDispatch {
    fn ph_dispatch(&mut self, _name: &str, _args: &[Value]) -> Value {
        Value::Null
    }
}
impl<T> PhDefaultDispatch for T {}

pub struct PropertyDesc {
    pub name: &'static str,
    pub type_name: &'static str,
    pub default: Value,
    pub meta: Vec<(String, Value)>,
}

pub struct MethodDesc {
    pub name: String,
    pub parameter_count: usize,
}

pub struct PortDesc {
    pub name: &'static str,
    pub type_name: &'static str,
    pub output: bool,
    pub exec: bool,
    pub default: Value,
    pub data_type: &'static str,
}

pub struct ClassDesc {
    pub name: &'static str,
    pub base: &'static str,
    pub source_file: &'static str,
    pub properties: Vec<PropertyDesc>,
    pub ports: Vec<PortDesc>,
    /// Builds one, bound to the engine object carrying it.
    pub make: fn(*mut std::ffi::c_void) -> Box<dyn ScriptObject>,
}

#[derive(Default)]
struct Registry {
    classes: Vec<ClassDesc>,
    /// Filed separately because the two halves of a class register from two
    /// macro expansions, in an order the linker chooses. Keyed by class name so
    /// neither has to arrive first.
    methods: HashMap<String, Vec<MethodDesc>>,
}

// Two locks, not one.
//
// What a class *is* and what objects exist are read at different moments, and
// one of those moments runs a script: a hook asking whether it declares a
// member, or touching another object, must not be waiting on the lock its own
// call is already holding. std's Mutex is not reentrant, so that is a deadlock
// rather than a slowdown.
//
// Const-constructed Options rather than OnceLock: classes register from a
// library constructor, before anything could have initialised these.
//
// A poisoned lock is recovered rather than propagated. The alternative is that
// one script's panic makes every later class invisible, which is a much worse
// failure than whatever the panic was.
static CLASSES: Mutex<Option<Registry>> = Mutex::new(None);
static INSTANCES: Mutex<Option<HashMap<u64, Box<dyn ScriptObject>>>> =
    Mutex::new(None);

fn with_registry<R>(f: impl FnOnce(&mut Registry) -> R) -> R {
    let mut guard = CLASSES.lock().unwrap_or_else(|e| e.into_inner());
    f(guard.get_or_insert_with(Registry::default))
}

fn with_instances<R>(f: impl FnOnce(&mut HashMap<u64, Box<dyn ScriptObject>>) -> R) -> R {
    let mut guard = INSTANCES.lock().unwrap_or_else(|e| e.into_inner());
    f(guard.get_or_insert_with(HashMap::new))
}

/// Called from a library constructor the macro emits. Not for hand use.
pub fn register_class(class: ClassDesc) {
    with_registry(|registry| registry.classes.push(class));
}

/// The hooks half of a class, from the `#[ph::hooks]` expansion.
pub fn register_methods(class_name: &str, methods: Vec<MethodDesc>) {
    with_registry(|registry| {
        registry
            .methods
            .entry(class_name.to_string())
            .or_default()
            .extend(methods)
    });
}

pub(crate) fn describe_json() -> String {
    with_registry(|registry| {
        let mut out = String::from("{\"classes\":[");
        for (index, class) in registry.classes.iter().enumerate() {
            if index > 0 {
                out.push(',');
            }
            out.push('{');
            push_field(&mut out, "name", &json_string(class.name), true);
            push_field(&mut out, "baseTypeName", &json_string(class.base), false);
            push_field(
                &mut out,
                "sourceFile",
                &json_string(class.source_file),
                false,
            );

            out.push_str(",\"properties\":[");
            for (i, property) in class.properties.iter().enumerate() {
                if i > 0 {
                    out.push(',');
                }
                out.push('{');
                push_field(&mut out, "name", &json_string(property.name), true);
                push_field(&mut out, "type", &json_string(property.type_name), false);
                push_field(&mut out, "default", &json_value(&property.default), false);
                out.push_str(",\"meta\":{");
                for (i, (key, value)) in property.meta.iter().enumerate() {
                    if i > 0 {
                        out.push(',');
                    }
                    out.push_str(&format!("{}:{}", json_string(key), json_value(value)));
                }
                out.push_str("}}");
            }
            out.push(']');

            out.push_str(",\"methods\":[");
            let methods = registry.methods.get(class.name);
            if let Some(methods) = methods {
                for (i, method) in methods.iter().enumerate() {
                    if i > 0 {
                        out.push(',');
                    }
                    out.push_str(&format!(
                        "{{\"name\":{},\"parameterCount\":{}}}",
                        json_string(&method.name),
                        method.parameter_count
                    ));
                }
            }
            out.push(']');

            out.push_str(",\"ports\":[");
            for (i, port) in class.ports.iter().enumerate() {
                if i > 0 {
                    out.push(',');
                }
                out.push('{');
                push_field(&mut out, "name", &json_string(port.name), true);
                push_field(&mut out, "type", &json_string(port.type_name), false);
                push_field(&mut out, "output", &port.output.to_string(), false);
                push_field(&mut out, "exec", &port.exec.to_string(), false);
                push_field(&mut out, "default", &json_value(&port.default), false);
                push_field(&mut out, "dataType", &json_string(port.data_type), false);
                out.push('}');
            }
            out.push(']');
            out.push('}');
        }
        out.push_str("]}");
        out
    })
}

/// Whether the class declares a hook of this name.
///
/// Read without the instance lock, because it is asked *from inside* a call.
pub fn has_method(class_name: &str, name: &str) -> bool {
    with_registry(|registry| match registry.methods.get(class_name) {
        Some(methods) => methods.iter().any(|m| m.name == name),
        None => false,
    })
}

pub(crate) fn create_instance(class_name: &str, host: *mut std::ffi::c_void) -> u64 {
    static NEXT: AtomicU64 = AtomicU64::new(1);
    // The constructor runs a script's `Default`, so the class lock is released
    // before it is called -- for the same reason a hook runs outside the
    // instance lock.
    let make = with_registry(|registry| {
        registry
            .classes
            .iter()
            .find(|c| c.name == class_name)
            .map(|c| c.make)
    });
    let Some(make) = make else { return 0 };

    let object = make(host);
    let handle = NEXT.fetch_add(1, Ordering::Relaxed);
    with_instances(|instances| instances.insert(handle, object));
    handle
}

pub(crate) fn destroy_instance(handle: u64) {
    // Dropped outside the lock: a script's Drop is still a script.
    let object = with_instances(|instances| instances.remove(&handle));
    drop(object);
}

/// Runs `f` against a live instance, with **no lock held**.
///
/// The object is taken out of the table for the duration and put back
/// afterwards. Holding the table while a hook runs would mean a script that
/// touches any other object -- or asks whether it declares a member -- waits on
/// a lock its own call already owns.
pub(crate) fn with_instance<R>(
    handle: u64,
    fallback: R,
    f: impl FnOnce(&mut Box<dyn ScriptObject>) -> R,
) -> R {
    let Some(mut object) = with_instances(|instances| instances.remove(&handle)) else {
        return fallback;
    };

    // Caught here rather than only at the boundary, so a panicking hook still
    // leaves its object in the table: losing it would turn one bad frame into
    // an object that answers nothing ever again. The panic carries on to the
    // export, which is what turns it into a value the engine can read.
    let result = catch_unwind(AssertUnwindSafe(|| f(&mut object)));
    with_instances(|instances| instances.insert(handle, object));

    match result {
        Ok(value) => value,
        Err(panic) => resume_unwind(panic),
    }
}

fn push_field(out: &mut String, name: &str, value: &str, first: bool) {
    if !first {
        out.push(',');
    }
    out.push_str(&format!("{}:{}", json_string(name), value));
}

fn json_string(text: &str) -> String {
    let mut out = String::with_capacity(text.len() + 2);
    out.push('"');
    for c in text.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => out.push_str(&format!("\\u{:04x}", c as u32)),
            c => out.push(c),
        }
    }
    out.push('"');
    out
}

fn json_value(value: &Value) -> String {
    match value {
        Value::Null => "null".into(),
        Value::Bool(v) => v.to_string(),
        Value::Int(v) => v.to_string(),
        // A non-finite default has no JSON spelling, and writing `NaN` would
        // make the whole description unparseable -- so it arrives as null and
        // the engine supplies the type's own zero.
        Value::Double(v) if v.is_finite() => format!("{v}"),
        Value::Double(_) => "null".into(),
        Value::String(v) => json_string(v),
        Value::Object(..) => "null".into(),
        Value::List(items) => {
            let parts: Vec<String> = items.iter().map(json_value).collect();
            format!("[{}]", parts.join(","))
        }
        Value::Map(entries) => {
            let parts: Vec<String> = entries
                .iter()
                .map(|(k, v)| format!("{}:{}", json_string(k), json_value(v)))
                .collect();
            format!("{{{}}}", parts.join(","))
        }
    }
}

/// Helper the macro uses so a member's default reaches the description.
pub fn default_of<T: ToValue>(value: &T) -> Value {
    value.to_value()
}
