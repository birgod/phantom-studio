//! What the engine tells, heard from a script.
//!
//! `connect` hands back a [`Connection`], and the connection lasts exactly as
//! long as it is kept: dropped -- with the script instance that held it, on a
//! rebuild -- it disconnects. A rebuild never unloads the previous library, so
//! a handler left connected would go on running the old script's code.

use crate::ffi::*;
use crate::object::PhObject;
use crate::value::{FromValue, Value};
use std::ffi::{c_void, CString};
use std::marker::PhantomData;

type Handler = Box<dyn Fn(Value) + Send + Sync>;

// Called by the engine, on the thread that tells, with the event lent for the
// call.
unsafe extern "C" fn tell(context: *mut c_void, event: PhRustValue) {
    let handler = &*(context as *const Handler);
    let value = Value::borrow_from(&event);
    // A panic must not cross into the engine.
    if std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| handler(value))).is_err() {
        crate::object::log(3, "A signal handler panicked");
    }
}

// The engine's to call once the connection is over, whichever way it ended.
unsafe extern "C" fn release(context: *mut c_void) {
    drop(Box::from_raw(context as *mut Handler));
}

/// A connected handler. Disconnects when dropped; keep it (in a field) for as
/// long as the handler should run.
#[must_use = "a Connection disconnects when dropped"]
pub struct Connection {
    object: PhObject,
    signal: CString,
    id: u64,
}

impl Connection {
    pub fn id(&self) -> u64 {
        self.id
    }
}

impl Drop for Connection {
    fn drop(&mut self) {
        if let Some(host) = host() {
            unsafe { (host.disconnect_signal)(self.object.as_raw(), self.signal.as_ptr(), self.id) };
        }
    }
}

impl std::fmt::Debug for Connection {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("Connection")
            .field("signal", &self.signal)
            .field("id", &self.id)
            .finish()
    }
}

impl PhObject {
    /// Hears a reflected signal by name: `handler` gets a copy of each event,
    /// on the thread that tells. The generated API gives every signal a typed
    /// member (`scenes.opened()`); this is what is left for one only known at
    /// runtime. `None` when there is no such signal.
    pub fn connect(
        &self,
        signal: &str,
        handler: impl Fn(Value) + Send + Sync + 'static,
    ) -> Option<Connection> {
        let host = host()?;
        let name = CString::new(signal).ok()?;
        let context = Box::into_raw(Box::new(Box::new(handler) as Handler)) as *mut c_void;
        // The context is the engine's from here, even when nothing connects.
        let id = unsafe {
            (host.connect_signal)(self.as_raw(), name.as_ptr(), tell, context, release)
        };
        (id != 0).then(|| Connection {
            object: self.clone(),
            signal: name,
            id,
        })
    }
}

/// A reflected signal, as the generated API offers it:
/// `let heard = scenes.opened().connect(|e| ...);`. Keep what `connect`
/// returns: dropping it disconnects.
pub struct Signal<E> {
    object: PhObject,
    name: &'static str,
    event: PhantomData<fn(E)>,
}

impl<E: FromValue + 'static> Signal<E> {
    pub fn new(object: PhObject, name: &'static str) -> Self {
        Self {
            object,
            name,
            event: PhantomData,
        }
    }

    pub fn connect(&self, handler: impl Fn(E) + Send + Sync + 'static) -> Option<Connection> {
        self.object.connect(self.name, move |value| {
            if let Some(event) = E::from_value(&value) {
                handler(event);
            }
        })
    }
}
