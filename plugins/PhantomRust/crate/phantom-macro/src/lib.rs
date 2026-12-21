//! What Rust cannot discover at runtime, written at compile time.
//!
//! Two attributes. `#[ph::script]` turns a struct into a class the engine can
//! describe, construct and read by name; `#[ph::hooks]` turns an impl block
//! into the dispatch behind those names. They are separate because they are
//! attached to separate items, and Rust gives a macro no way to see one from
//! the other -- so each registers its half and the runtime merges them by class
//! name.

use proc_macro::{Delimiter, Group, TokenStream, TokenTree};
use std::str::FromStr;

mod parse;
use parse::*;

/// `#[ph::script(base = Component3d)]` on a struct.
#[proc_macro_attribute]
pub fn script(attr: TokenStream, item: TokenStream) -> TokenStream {
    match expand_script(attr, item.clone()) {
        Ok(stream) => stream,
        // The item is emitted alongside the error so that everything else in
        // the file still resolves: one bad attribute should report one problem,
        // not every use of the type as well.
        Err(message) => {
            let mut out = compile_error(&message);
            out.extend(item);
            out
        }
    }
}

/// `#[ph::hooks]` on an impl block, inherent or trait.
#[proc_macro_attribute]
pub fn hooks(_attr: TokenStream, item: TokenStream) -> TokenStream {
    match expand_hooks(item.clone()) {
        Ok(stream) => stream,
        Err(message) => {
            let mut out = compile_error(&message);
            out.extend(item);
            out
        }
    }
}

fn compile_error(message: &str) -> TokenStream {
    TokenStream::from_str(&format!(
        "::core::compile_error!({});",
        quoted(message)
    ))
    .unwrap_or_default()
}

fn quoted(text: &str) -> String {
    let mut out = String::with_capacity(text.len() + 2);
    out.push('"');
    for c in text.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            c => out.push(c),
        }
    }
    out.push('"');
    out
}

fn expand_script(attr: TokenStream, item: TokenStream) -> Result<TokenStream, String> {
    // The same attribute on either kind of item. `#[ph::script]` says "this is
    // part of what the engine sees", and whether that is a class or a set of
    // choices is already written in the item -- asking the author to pick a
    // second name for the second case would be asking them to repeat the
    // keyword they just typed.
    if is_enum(&item) {
        return expand_enum(item);
    }
    let base = base_of(attr)?;
    let parsed = parse_struct(item)?;

    let name = &parsed.name;
    let wrapper = format!("__Ph{name}Object");

    // The struct as the author wrote it, minus the attributes that were
    // instructions to this macro rather than to the compiler.
    let mut out = String::new();
    out.push_str(&parsed.cleaned);
    out.push('\n');

    // --- the live object ---------------------------------------------------
    //
    // A wrapper rather than a hidden field on the struct: adding one would
    // break the `Self { .. }` literal an author writes in `Default`, which is
    // the one piece of the class they are asked to write by hand.
    out.push_str(&format!(
        "#[doc(hidden)]\nstruct {wrapper} {{ inner: {name}, host: ::core::option::Option<::phantom::object::ObjectRef> }}\n"
    ));
    // The pointer belongs to the instance, and an instance lives on the thread
    // that owns its scene -- the engine's own rule, not an extra one.
    out.push_str(&format!("unsafe impl ::core::marker::Send for {wrapper} {{}}\n"));

    let properties: Vec<&Member> = parsed
        .members
        .iter()
        .filter(|m| matches!(m.role, Role::Export))
        .collect();
    let ports: Vec<&Member> = parsed
        .members
        .iter()
        .filter(|m| matches!(m.role, Role::Input | Role::Output))
        .collect();
    let signals: Vec<&Member> = parsed
        .members
        .iter()
        .filter(|m| matches!(m.role, Role::Signal))
        .collect();

    // Ports are readable and writable by name too: the graph moves a value into
    // the member before evaluating and reads it back after, which is the same
    // access a property uses. A signal is nothing to read or write.
    let addressable: Vec<&Member> = parsed
        .members
        .iter()
        .filter(|m| !matches!(m.role, Role::Signal))
        .collect();

    // A pattern alternation, not match arms: `matches!` takes one pattern. A
    // class with no members at all still has to produce a legal expression.
    //
    // The hooks are asked of the registry rather than listed here, because they
    // are declared by the *other* macro and Rust gives this one no way to see
    // them. Being answered at all is what makes them run: the engine dispatches
    // a hook only to an instance that says it has the member, so a class whose
    // `ph_has` covered only its fields was never called at all.
    let members = if addressable.is_empty() {
        "false".to_string()
    } else {
        format!(
            "matches!(name, {})",
            addressable
                .iter()
                .map(|m| quoted(&m.name))
                .collect::<Vec<_>>()
                .join(" | ")
        )
    };
    let has_arms = format!(
        "{members} || ::phantom::class::has_method({}, name)",
        quoted(name)
    );
    let get_arms = addressable
        .iter()
        .map(|m| {
            format!(
                "{} => ::phantom::ToValue::to_value(&self.inner.{}),",
                quoted(&m.name),
                m.name
            )
        })
        .collect::<Vec<_>>()
        .join("\n            ");
    let set_arms = addressable
        .iter()
        .map(|m| {
            format!(
                "{} => match <{} as ::phantom::FromValue>::from_value(value) {{ \
                 ::core::option::Option::Some(v) => {{ self.inner.{} = v; true }}, \
                 ::core::option::Option::None => false }},",
                quoted(&m.name),
                m.type_text,
                m.name
            )
        })
        .collect::<Vec<_>>()
        .join("\n            ");

    out.push_str(&format!(
        r#"
impl ::phantom::ScriptObject for {wrapper} {{
    fn ph_has(&self, name: &str) -> bool {{
        {has_arms}
    }}
    fn ph_get(&self, name: &str) -> ::phantom::Value {{
        match name {{
            {get_arms}
            _ => ::phantom::Value::Null,
        }}
    }}
    fn ph_set(&mut self, name: &str, value: &::phantom::Value) -> bool {{
        match name {{
            {set_arms}
            _ => false,
        }}
    }}
    fn ph_call(&mut self, name: &str, args: &[::phantom::Value]) -> ::phantom::Value {{
        use ::phantom::PhDefaultDispatch as _;
        // Restored rather than cleared: a hook may call the engine, which may
        // run another script, which returns here expecting its own object back.
        let previous = ::phantom::object::enter(
            self.host.as_ref().map_or(::core::ptr::null_mut(), |host| host.as_raw()),
        );
        let result = self.inner.ph_dispatch(name, args);
        ::phantom::object::leave(previous);
        result
    }}
}}
"#
    ));

    // --- registration -------------------------------------------------------
    let property_descs = properties
        .iter()
        .map(|m| {
            format!(
                // What a container holds is added here rather than asked of the
                // author: it is not a hint someone chooses, it is a fact about
                // the declared type, and `PhMemberType` already knows it.
                "::phantom::PropertyDesc {{ name: {}, type_name: <{} as ::phantom::PhMemberType>::PH_TYPE, \
                 default: ::phantom::ToValue::to_value(&defaults.{}), description: {}, meta: {{ \
                 let mut meta: ::std::vec::Vec<(::std::string::String, ::phantom::Value)> = vec![{}]; \
                 if !<{} as ::phantom::PhMemberType>::PH_ELEMENT.is_empty() {{ \
                 meta.push((\"elementType\".to_string(), ::phantom::Value::String(\
                 <{} as ::phantom::PhMemberType>::PH_ELEMENT.to_string()))); }} meta }} }}",
                quoted(&m.name),
                m.type_text,
                m.name,
                m.doc.expr(),
                m.meta_expr(),
                m.type_text,
                m.type_text
            )
        })
        .collect::<Vec<_>>()
        .join(",\n                ");

    let port_descs = ports
        .iter()
        .map(|m| {
            let exec = m.type_text.trim().ends_with("PhExec");
            format!(
                "::phantom::PortDesc {{ name: {}, type_name: <{} as ::phantom::PhMemberType>::PH_TYPE, \
                 output: {}, exec: {}, default: ::phantom::ToValue::to_value(&defaults.{}), \
                 data_type: {} }}",
                quoted(&m.name),
                m.type_text,
                matches!(m.role, Role::Output),
                exec,
                m.name,
                quoted(&m.data_type)
            )
        })
        .collect::<Vec<_>>()
        .join(",\n                ");

    let signal_descs = signals
        .iter()
        .map(|m| {
            let carried = match m.event_type()? {
                "()" => quoted("void"),
                event => format!("::phantom::PhTypeProbe::<{event}>::TYPE"),
            };
            Ok(format!(
                "::phantom::SignalDesc {{ name: {}, description: {}, type_name: {} }}",
                quoted(&m.name),
                m.doc.expr(),
                carried
            ))
        })
        .collect::<Result<Vec<_>, String>>()?
        .join(",\n                ");
    // A signal is its object and its name, and the author's `Default` knows
    // neither.
    let bind_signals = signals
        .iter()
        .map(|m| {
            format!(
                "inner.{} = ::phantom::Signal::new(object.clone(), {});",
                m.name,
                quoted(&m.name)
            )
        })
        .collect::<Vec<_>>()
        .join("\n                    ");
    let bind_signals = if signals.is_empty() {
        String::new()
    } else {
        format!(
            "if let ::core::option::Option::Some(object) = \
             ::phantom::object::host_object() {{\n                    \
             {bind_signals}\n                }}"
        )
    };
    let inner_mut = if signals.is_empty() { "" } else { "mut " };

    // The file the class was declared in, so `PhScriptLibraryDomain` can file it under
    // the right script asset. C# has to recover this from debug information and
    // loses it for a class with no methods; here it is simply known.
    out.push_str(&format!(
        r#"
#[doc(hidden)]
const _: () = {{
    extern "C" fn __ph_register() {{
        #[allow(unused_imports)]
        use ::phantom::PhUnnamedType as _;
        let defaults = <{name} as ::core::default::Default>::default();
        ::phantom::register_class(::phantom::ClassDesc {{
            name: {class_name},
            base: {base_name},
            description: {description},
            source_file: ::core::file!(),
            properties: vec![
                {property_descs}
            ],
            signals: vec![
                {signal_descs}
            ],
            ports: vec![
                {port_descs}
            ],
            make: |host| {{
                // The host is in place while `Default` runs, so a script may
                // read the object it is attached to as it initialises.
                let previous = ::phantom::object::enter(host);
                let {inner_mut}inner = <{name} as ::core::default::Default>::default();
                {bind_signals}
                ::phantom::object::leave(previous);
                // A handle of its own: the one passed in is only lent.
                let host = ::phantom::object::ObjectRef::retain(host);
                ::std::boxed::Box::new({wrapper} {{ inner, host }})
            }},
        }});
    }}

    // Run as the library is mapped, before the engine asks for anything. A
    // linker section rather than a registry crate: a script's first build must
    // not need the network, and this is the whole of what such a crate does.
    #[used]
    #[cfg_attr(any(target_os = "linux", target_os = "android"), link_section = ".init_array")]
    #[cfg_attr(target_vendor = "apple", link_section = "__DATA,__mod_init_func")]
    #[cfg_attr(target_os = "windows", link_section = ".CRT$XCU")]
    static __PH_REGISTER: extern "C" fn() = __ph_register;
}};
"#,
        class_name = quoted(name),
        base_name = quoted(&base),
        description = parsed.doc.expr(),
    ));

    TokenStream::from_str(&out).map_err(|e| format!("generated code did not parse: {e}"))
}

fn expand_hooks(item: TokenStream) -> Result<TokenStream, String> {
    let parsed = parse_impl(item.clone())?;
    let type_name = &parsed.type_name;

    let mut arms = String::new();
    let mut descs = Vec::new();
    for method in &parsed.methods {
        let engine_name = camel_case(&method.name);
        let mut bindings = String::new();
        let mut call_args = Vec::new();
        for (index, parameter) in method.parameters.iter().enumerate() {
            // No `unwrap_or_default`: a parameter type need not have a default,
            // and inventing one would run the hook with a value the engine
            // never sent.
            bindings.push_str(&format!(
                "let ::core::option::Option::Some(a{index}) = \
                 <{ty} as ::phantom::FromValue>::from_value(\
                 args.get({index}).unwrap_or(&::phantom::Value::Null)) \
                 else {{ return ::phantom::Value::Null }};\n                    ",
                ty = parameter.type_text
            ));
            call_args.push(format!("a{index}"));
        }
        let invocation = format!("self.{}({})", method.name, call_args.join(", "));
        let body = if method.returns.is_some() {
            format!("::phantom::ToValue::to_value(&{invocation})")
        } else {
            format!("{invocation}; ::phantom::Value::Null")
        };
        arms.push_str(&format!(
            "                {} => {{\n                    {bindings}{body}\n                }}\n",
            quoted(&engine_name)
        ));
        let parameters = method
            .parameters
            .iter()
            .map(|p| {
                format!(
                    "::phantom::ParameterDesc {{ name: {}, \
                     type_name: ::phantom::PhTypeProbe::<{ty}>::TYPE, \
                     element: ::phantom::PhTypeProbe::<{ty}>::ELEMENT }}",
                    quoted(&p.name),
                    ty = p.type_text
                )
            })
            .collect::<Vec<_>>()
            .join(", ");
        descs.push(format!(
            "::phantom::MethodDesc {{ name: {}.to_string(), description: {}, \
             parameters: vec![{parameters}], returns: {} }}",
            quoted(&engine_name),
            method.doc.expr(),
            match &method.returns {
                Some(ty) => format!("::phantom::PhTypeProbe::<{ty}>::TYPE"),
                None => quoted("void"),
            }
        ));
    }

    let mut out = String::new();

    // An inherent method, which Rust resolves in preference to the blanket
    // trait one in the runtime crate. That is what lets a class with no hooks
    // compile without this macro having run at all.
    out.push_str(&format!(
        r#"
impl {type_name} {{
    #[doc(hidden)]
    pub fn ph_dispatch(&mut self, name: &str, args: &[::phantom::Value]) -> ::phantom::Value {{
        let _ = args;
        match name {{
{arms}            _ => ::phantom::Value::Null,
        }}
    }}
}}

#[doc(hidden)]
const _: () = {{
    extern "C" fn __ph_register_methods() {{
        #[allow(unused_imports)]
        use ::phantom::PhUnnamedType as _;
        ::phantom::register_methods({class_name}, vec![{descs}]);
    }}
    #[used]
    #[cfg_attr(any(target_os = "linux", target_os = "android"), link_section = ".init_array")]
    #[cfg_attr(target_vendor = "apple", link_section = "__DATA,__mod_init_func")]
    #[cfg_attr(target_os = "windows", link_section = ".CRT$XCU")]
    static __PH_REGISTER_METHODS: extern "C" fn() = __ph_register_methods;
}};
"#,
        class_name = quoted(type_name),
        descs = descs.join(", "),
    ));

    // The author's impl block goes back out as the *tokens that came in*, not
    // as text this rebuilt. Re-parsing a string throws every span away, and
    // then a mistake inside a hook body is reported against the attribute
    // rather than the line it is on -- which is the difference between an error
    // a script author can act on and one they cannot.
    let mut result = item;
    result.extend(
        TokenStream::from_str(&out)
            .map_err(|e| format!("generated code did not parse: {e}"))?,
    );
    Ok(result)
}

fn is_enum(item: &TokenStream) -> bool {
    for tree in item.clone() {
        if let TokenTree::Ident(ident) = &tree {
            match ident.to_string().as_str() {
                "enum" => return true,
                "struct" | "union" => return false,
                _ => {}
            }
        }
    }
    false
}

/// `#[ph::script]` on a fieldless enum: a set of choices the panel can offer.
fn expand_enum(item: TokenStream) -> Result<TokenStream, String> {
    let parsed = parse_enum(item.clone())?;
    let name = &parsed.name;

    let to_arms = parsed
        .values
        .iter()
        .map(|(variant, value)| format!("Self::{variant} => {value},"))
        .collect::<Vec<_>>()
        .join("\n            ");
    let from_arms = parsed
        .values
        .iter()
        .map(|(variant, value)| {
            format!("{value} => ::core::option::Option::Some(Self::{variant}),")
        })
        .collect::<Vec<_>>()
        .join("\n            ");
    let descs = parsed
        .values
        .iter()
        .map(|(variant, value)| format!("({}, {})", quoted(variant), value))
        .collect::<Vec<_>>()
        .join(", ");

    // Cast through a match rather than `as i64`: that would need the enum to be
    // fieldless *and* the author to have said so, and a mismatch there would be
    // a compile error pointing at generated code rather than at the enum.
    let generated = format!(
        r#"
impl ::phantom::PhMemberType for {name} {{
    const PH_TYPE: &'static str = {class_name};
}}

impl ::phantom::ToValue for {name} {{
    fn to_value(&self) -> ::phantom::Value {{
        ::phantom::Value::Int(match self {{
            {to_arms}
        }})
    }}
}}

impl ::phantom::FromValue for {name} {{
    fn from_value(value: &::phantom::Value) -> ::core::option::Option<Self> {{
        match value.as_i64()? {{
            {from_arms}
            _ => ::core::option::Option::None,
        }}
    }}
}}

#[doc(hidden)]
const _: () = {{
    extern "C" fn __ph_register_enum() {{
        ::phantom::register_enum(::phantom::EnumDesc {{
            name: {class_name},
            values: vec![{descs}],
        }});
    }}
    #[used]
    #[cfg_attr(any(target_os = "linux", target_os = "android"), link_section = ".init_array")]
    #[cfg_attr(target_vendor = "apple", link_section = "__DATA,__mod_init_func")]
    #[cfg_attr(target_os = "windows", link_section = ".CRT$XCU")]
    static __PH_REGISTER_ENUM: extern "C" fn() = __ph_register_enum;
}};
"#,
        class_name = quoted(name),
    );

    let mut result = item;
    result.extend(
        TokenStream::from_str(&generated)
            .map_err(|e| format!("generated code did not parse: {e}"))?,
    );
    Ok(result)
}

/// `base = Component3d` or `base = "Component3d"`.
fn base_of(attr: TokenStream) -> Result<String, String> {
    let tokens: Vec<TokenTree> = attr.into_iter().collect();
    let mut index = 0;
    while index < tokens.len() {
        if let TokenTree::Ident(ident) = &tokens[index] {
            if ident.to_string() == "base" {
                // `= <value>`
                let value = tokens.get(index + 2).ok_or_else(|| {
                    "ph::script(base = ...) is missing the base type".to_string()
                })?;
                return Ok(match value {
                    TokenTree::Ident(name) => name.to_string(),
                    TokenTree::Literal(literal) => literal.to_string().trim_matches('"').to_string(),
                    other => return Err(format!("unexpected base type `{other}`")),
                });
            }
        }
        index += 1;
    }
    Err("ph::script needs a base, as `#[ph::script(base = Component3d)]`".into())
}

/// `on_update` -> `onUpdate`. The engine spells its hooks in camelCase and Rust
/// spells its methods in snake_case; this is the one place the two meet, so a
/// hook is named once, in the language it is written in.
fn camel_case(name: &str) -> String {
    let mut out = String::with_capacity(name.len());
    let mut capitalise = false;
    for c in name.chars() {
        if c == '_' {
            capitalise = true;
        } else if capitalise {
            out.extend(c.to_uppercase());
            capitalise = false;
        } else {
            out.push(c);
        }
    }
    out
}

pub(crate) fn group_stream(tree: &TokenTree, delimiter: Delimiter) -> Option<&Group> {
    match tree {
        TokenTree::Group(group) if group.delimiter() == delimiter => Some(group),
        _ => None,
    }
}
