//! Rust scripting for Phantom Studio.
//!
//! A script is a normal Rust struct with an attribute on it. The attribute
//! writes what Rust cannot discover at runtime -- the class description, and
//! the by-name access the engine's property panel, serialization and AI tools
//! all go through -- so nothing here asks the author to repeat themselves.
//!
//! ```ignore
//! use phantom::prelude::*;
//!
//! #[ph::script(base = "Component3d")]
//! pub struct Spinner {
//!     #[export(min = 0.0)]
//!     pub speed: f64,
//! }
//!
//! #[ph::hooks]
//! impl Spinner {
//!     fn on_update(&mut self, delta_time: f64) {
//!         let _ = delta_time;
//!     }
//! }
//! ```
//!
//! The typed engine API a script calls into (`PhNode3d`, `Vector3f`, and the
//! trait for each scriptable base) is *generated* from reflection into the
//! `phantom_engine` crate, so a type a plugin registers appears without anything
//! here changing.

pub mod audio;
pub mod class;
pub mod ffi;
pub mod object;
pub mod signal;
pub mod value;

mod exports;

pub use class::{
    register_class, register_enum, register_methods, ClassDesc, EnumDesc, MethodDesc,
    ParameterDesc, PhDefaultDispatch, PhExec, PhMemberType, PhTypeProbe, PhUnnamedType, PortDesc,
    PropertyDesc, ScriptObject, SignalDesc,
};
pub use object::PhObject;
pub use signal::{Connection, Signal};
pub use value::{FromValue, ToValue, Value};

/// `println!` and friends, spelled the way std spells them, for a file that
/// would rather say where they come from.
///
/// Not usually needed: the generated crate root brings the same names into
/// textual scope for every script, so a plain `println!` already goes to the
/// engine log. This is here for a script that wants the import written out.
pub mod log {
    pub use crate::ph_eprint as eprint;
    pub use crate::ph_eprintln as eprintln;
    pub use crate::ph_print as print;
    pub use crate::ph_println as println;
}

// `println!` in a script goes to the engine log, not to the process's stdout.
//
// A script is not a program with a terminal in front of it: an author who
// writes `println!` means "show me this", and in an editor that means the log
// panel. Python's binding makes the same substitution by redirecting
// sys.stdout. Rust has no stable hook for that, so the name is taken instead.
//
// Taken *textually*, through `#[macro_use] extern crate phantom;` in the
// generated crate root. That is the only mechanism that reaches every script
// without a line in each one:
//
//   - a glob import (`use phantom::prelude::*`) does not shadow a standard
//     macro at all -- the compiler calls the name ambiguous and the file stops
//     compiling
//   - an explicit `use` does shadow it, but only in the file that writes it,
//     and modules do not inherit their parent's imports
//   - a macro in textual scope shadows the prelude for the rest of the crate,
//     nested modules included
//
// `std::println!` still writes to stdout for anyone who wants it.
#[macro_export]
macro_rules! println {
    ($($arg:tt)*) => { $crate::ph_println!($($arg)*) };
}

#[macro_export]
macro_rules! print {
    ($($arg:tt)*) => { $crate::ph_print!($($arg)*) };
}

#[macro_export]
macro_rules! eprintln {
    ($($arg:tt)*) => { $crate::ph_eprintln!($($arg)*) };
}

#[macro_export]
macro_rules! eprint {
    ($($arg:tt)*) => { $crate::ph_eprint!($($arg)*) };
}

/// The attribute macros, under the name a script writes them with.
pub mod ph {
    pub use phantom_macro::{hooks, script};
}

pub mod prelude {
    pub use crate::audio::{AudioBlock, AudioProcessor, AudioSetup};
    pub use crate::class::{PhDefaultDispatch, PhMemberType, ScriptObject};
    pub use crate::object::PhObject;
    pub use crate::ph;
    pub use crate::signal::{Connection, Signal};
    pub use crate::value::{FromValue, ToValue, Value};
    // Exported at the crate root by `macro_export`; named here too so a glob
    // import of the prelude brings them in like everything else.
    pub use crate::{ph_audio_processor, ph_eprint, ph_eprintln, ph_print, ph_println};
}

/// What a script prints. A macro rather than a function so it reads like
/// `println!` and formats like it.
#[macro_export]
macro_rules! ph_print {
    ($($arg:tt)*) => {
        $crate::object::output(0, &format!($($arg)*))
    };
}

#[macro_export]
macro_rules! ph_println {
    () => {
        $crate::object::output(0, "\n")
    };
    ($($arg:tt)*) => {
        $crate::object::output(0, &format!("{}\n", format_args!($($arg)*)))
    };
}

/// The same, on the error stream: the engine logs it as an error.
#[macro_export]
macro_rules! ph_eprint {
    ($($arg:tt)*) => {
        $crate::object::output(1, &format!($($arg)*))
    };
}

#[macro_export]
macro_rules! ph_eprintln {
    () => {
        $crate::object::output(1, "\n")
    };
    ($($arg:tt)*) => {
        $crate::object::output(1, &format!("{}\n", format_args!($($arg)*)))
    };
}

/// Declares a struct as a signal-rate processor the graph can run.
///
/// A macro rather than an attribute because there is nothing to discover: a
/// processor has no properties for the engine to read and no methods for it to
/// call by name. It has one job, and this says which type does it.
///
/// The registration runs from a linker section, the same way a class does, so
/// merely linking the file is enough for the engine to find it.
///
/// ```ignore
/// pub struct Gain;
/// impl AudioProcessor for Gain { /* ... */ }
/// ph_audio_processor!(Gain);
/// ```
#[macro_export]
macro_rules! ph_audio_processor {
    ($type:ty) => {
        $crate::ph_audio_processor!($type, stringify!($type));
    };
    ($type:ty, $name:expr) => {
        const _: () = {
            fn make() -> ::std::boxed::Box<dyn $crate::audio::AudioProcessor> {
                ::std::boxed::Box::new(<$type as ::std::default::Default>::default())
            }
            extern "C" fn register() {
                $crate::audio::register_processor($name, make);
            }
            #[cfg_attr(
                any(target_os = "linux", target_os = "android"),
                link_section = ".init_array"
            )]
            #[cfg_attr(target_vendor = "apple", link_section = "__DATA,__mod_init_func")]
            #[cfg_attr(target_os = "windows", link_section = ".CRT$XCU")]
            #[used]
            static REGISTER: extern "C" fn() = register;
        };
    };
}
