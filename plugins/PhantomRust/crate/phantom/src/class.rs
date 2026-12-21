//! What a script class looks like to the engine, and the table of live objects.
//!
//! Rust has no reflection, so nothing here is discovered: the macro writes it
//! at compile time and each class registers itself as the library loads. What
//! the engine receives is the same description C# arrives at by walking its own
//! metadata, so `PhScriptLibraryDomain` cannot tell which way it was produced.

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

    /// What a list or a map holds, when the member is one. Empty otherwise.
    ///
    /// A container crosses as its elements rather than as a handle, so the
    /// engine has no type to read off the value itself -- what it holds travels
    /// beside it, as the member's `elementType`, which is what lets a list of
    /// node references become a list of reference pickers rather than a list of
    /// numbers.
    const PH_ELEMENT: &'static str = "";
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
    const PH_ELEMENT: &'static str = T::PH_ELEMENT;
}

// Type-erased on the engine's side on purpose: it has no `vector<T>` to
// instantiate from a name it only learns at runtime, so a list is an ordered
// run of variants and the element type rides along as metadata.
impl<T: PhMemberType> PhMemberType for Vec<T> {
    const PH_TYPE: &'static str = "list";
    const PH_ELEMENT: &'static str = T::PH_TYPE;
}

// Keyed by text for the same reason: what the keys are is a property of the
// script, not of the engine's container.
impl<T: PhMemberType> PhMemberType for std::collections::HashMap<String, T> {
    const PH_TYPE: &'static str = "dict";
    const PH_ELEMENT: &'static str = T::PH_TYPE;
}

impl<T: PhMemberType> PhMemberType for std::collections::BTreeMap<String, T> {
    const PH_TYPE: &'static str = "dict";
    const PH_ELEMENT: &'static str = T::PH_TYPE;
}

/// What a method's parameter or return is declared as, for the description.
///
/// Unlike a member, one the engine has no name for is still legal -- a method
/// may take a `Value` -- so it is described as nothing rather than refused. The
/// inherent constants win where the type has a name; where it has none, they do
/// not apply and the trait's answer instead.
pub struct PhTypeProbe<T: ?Sized>(std::marker::PhantomData<T>);

impl<T: PhMemberType> PhTypeProbe<T> {
    pub const TYPE: &'static str = T::PH_TYPE;
    pub const ELEMENT: &'static str = T::PH_ELEMENT;
}

pub trait PhUnnamedType {
    const TYPE: &'static str = "";
    const ELEMENT: &'static str = "";
}
impl<T: ?Sized> PhUnnamedType for PhTypeProbe<T> {}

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
    pub description: &'static str,
    pub meta: Vec<(String, Value)>,
}

pub struct ParameterDesc {
    pub name: &'static str,
    pub type_name: &'static str,
    pub element: &'static str,
}

pub struct MethodDesc {
    pub name: String,
    pub description: &'static str,
    pub parameters: Vec<ParameterDesc>,
    /// "void" for a method with no return, empty for one the engine has no
    /// name for.
    pub returns: &'static str,
}

pub struct SignalDesc {
    pub name: &'static str,
    pub description: &'static str,
    /// Empty for one that carries nothing, or something the engine has no name
    /// for.
    pub type_name: &'static str,
}

pub struct PortDesc {
    pub name: &'static str,
    pub type_name: &'static str,
    pub output: bool,
    pub exec: bool,
    pub default: Value,
    pub data_type: &'static str,
}

/// What an exec pin is declared as.
///
/// It says *when* to run, not what to run on, so there is no value for the
/// field to hold and nothing for this to carry. A script names it as the type
/// of an `#[input]` or `#[output]` member; the engine goes by the port being
/// marked exec, and a pulse is sent with `PhGraphNode::trigger`.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct PhExec;

impl PhMemberType for PhExec {
    // Nothing: an exec port carries no value, and the engine reads the `exec`
    // flag rather than the type. Naming a type here would be inventing one.
    const PH_TYPE: &'static str = "";
}
impl crate::value::ToValue for PhExec {
    fn to_value(&self) -> Value {
        Value::Null
    }
}
impl crate::value::FromValue for PhExec {
    fn from_value(_value: &Value) -> Option<Self> {
        Some(PhExec)
    }
}

/// An enum a script declares, so a member typed as one gets a dropdown instead
/// of a number to guess at.
pub struct EnumDesc {
    pub name: &'static str,
    pub values: Vec<(&'static str, i64)>,
}

pub struct ClassDesc {
    pub name: &'static str,
    pub base: &'static str,
    pub description: &'static str,
    pub source_file: &'static str,
    pub properties: Vec<PropertyDesc>,
    pub signals: Vec<SignalDesc>,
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
    enums: Vec<EnumDesc>,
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
// `None` in the slot means the object is checked out -- some thread is inside a
// call on it right now. The entry stays, so "busy" and "gone" are different
// answers.
//
// This is what a `runJob` looks like from here: the engine runs it on a worker
// thread and promises nothing else touches the node meanwhile, and taking the
// object out is that promise made checkable. C++ can hand two threads
// references to the same node and rely on the author keeping the member sets
// apart; Rust cannot hand out two `&mut`, so the contract is narrowed to one
// thread at a time and anything that violates it is told so rather than given a
// wrong answer.
static INSTANCES: Mutex<Option<HashMap<u64, Option<Box<dyn ScriptObject>>>>> =
    Mutex::new(None);

fn with_registry<R>(f: impl FnOnce(&mut Registry) -> R) -> R {
    let mut guard = CLASSES.lock().unwrap_or_else(|e| e.into_inner());
    f(guard.get_or_insert_with(Registry::default))
}

fn with_instances<R>(
    f: impl FnOnce(&mut HashMap<u64, Option<Box<dyn ScriptObject>>>) -> R,
) -> R {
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

/// Called from a library constructor the macro emits. Not for hand use.
pub fn register_enum(declared: EnumDesc) {
    with_registry(|registry| registry.enums.push(declared));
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
                "description",
                &json_doc(class.description),
                false,
            );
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
                push_field(
                    &mut out,
                    "description",
                    &json_doc(property.description),
                    false,
                );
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
                    out.push('{');
                    push_field(&mut out, "name", &json_string(&method.name), true);
                    push_field(
                        &mut out,
                        "description",
                        &json_doc(method.description),
                        false,
                    );
                    push_field(&mut out, "returns", &json_string(method.returns), false);
                    out.push_str(",\"parameters\":[");
                    for (i, parameter) in method.parameters.iter().enumerate() {
                        if i > 0 {
                            out.push(',');
                        }
                        out.push('{');
                        push_field(&mut out, "name", &json_string(parameter.name), true);
                        push_field(&mut out, "type", &json_string(parameter.type_name), false);
                        push_field(
                            &mut out,
                            "elementType",
                            &json_string(parameter.element),
                            false,
                        );
                        out.push('}');
                    }
                    out.push_str("]}");
                }
            }
            out.push(']');

            out.push_str(",\"signals\":[");
            for (i, signal) in class.signals.iter().enumerate() {
                if i > 0 {
                    out.push(',');
                }
                out.push('{');
                push_field(&mut out, "name", &json_string(signal.name), true);
                push_field(&mut out, "type", &json_string(signal.type_name), false);
                push_field(&mut out, "description", &json_doc(signal.description), false);
                out.push('}');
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
        out.push_str("],\"enums\":[");
        // Filed under the language rather than a file, as the C# side does: a
        // library is what the compiler produced, and reporting them whole with
        // every module is what lets one a script no longer declares be
        // retracted.
        for (index, declared) in registry.enums.iter().enumerate() {
            if index > 0 {
                out.push(',');
            }
            out.push_str(&format!("{{\"name\":{},\"values\":[", json_string(declared.name)));
            for (i, (name, value)) in declared.values.iter().enumerate() {
                if i > 0 {
                    out.push(',');
                }
                out.push_str(&format!(
                    "{{\"name\":{},\"value\":{}}}",
                    json_string(name),
                    value
                ));
            }
            out.push_str("]}");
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
    with_instances(|instances| instances.insert(handle, Some(object)));
    handle
}

pub(crate) fn destroy_instance(handle: u64) {
    // Dropped outside the lock: a script's Drop is still a script. An object
    // that is checked out right now is dropped by whoever holds it, since the
    // entry it would have gone back into is no longer there.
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
    enum Slot {
        Taken(Box<dyn ScriptObject>),
        Busy,
        Gone,
    }

    let slot = with_instances(|instances| match instances.get_mut(&handle) {
        Some(entry) => match entry.take() {
            Some(object) => Slot::Taken(object),
            None => Slot::Busy,
        },
        None => Slot::Gone,
    });

    let mut object = match slot {
        Slot::Taken(object) => object,
        Slot::Busy => {
            // Said out loud, because the alternative is a property that reads as
            // zero for as long as a job runs and no way to find out why.
            crate::object::log(
                2,
                "a script object is busy in an async job; its members cannot be \
                 read or written until it finishes",
            );
            return fallback;
        }
        Slot::Gone => return fallback,
    };

    // Caught here rather than only at the boundary, so a panicking hook still
    // leaves its object in the table: losing it would turn one bad frame into
    // an object that answers nothing ever again. The panic carries on to the
    // export, which is what turns it into a value the engine can read.
    let result = catch_unwind(AssertUnwindSafe(|| f(&mut object)));
    // Back into the slot it was taken from. A destroy that arrived while the
    // call was running removed the entry, and putting the object back would
    // resurrect it -- so only a slot that is still there is filled.
    with_instances(|instances| {
        if let Some(entry) = instances.get_mut(&handle) {
            *entry = Some(object);
        }
    });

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

/// The text of `///` lines, without the space each starts with.
fn json_doc(text: &str) -> String {
    let lines: Vec<&str> = text
        .lines()
        .map(|line| line.strip_prefix(' ').unwrap_or(line).trim_end())
        .collect();
    json_string(lines.join("\n").trim())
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
