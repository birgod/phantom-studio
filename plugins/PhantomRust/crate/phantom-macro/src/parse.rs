//! Just enough of Rust's grammar to read a struct's fields and an impl block's
//! signatures.
//!
//! Not a parser for the language -- it never has to be. Everything below either
//! matches the small shape it expects or reports that it did not, and anything
//! it passes through untouched is checked by the compiler immediately
//! afterwards. That is what makes leaving syn out affordable.

use crate::{group_stream, quoted};
use proc_macro::{Delimiter, Spacing, TokenStream, TokenTree};

// How deep in `<...>` a token sits.
//
// A field's type ends at the comma that ends the field -- but `HashMap<String,
// f64>` has a comma of its own, and nothing in the token stream groups angle
// brackets the way it groups parentheses. Rust's own parser tracks this depth
// and so must anything that reads a type without one.
//
// `->` is not a closing bracket: a `-` immediately before a `>` is a return
// arrow, and counting it would unbalance every fn-pointer type.
fn angle_depth(tokens: &[TokenTree], at: usize, depth: i32) -> i32 {
    match &tokens[at] {
        TokenTree::Punct(p) if p.as_char() == '<' => depth + 1,
        TokenTree::Punct(p) if p.as_char() == '>' => {
            let arrow = at > 0
                && matches!(&tokens[at - 1], TokenTree::Punct(prev) if prev.as_char() == '-');
            if arrow {
                depth
            } else {
                depth - 1
            }
        }
        _ => depth,
    }
}

/// The text of the `///` lines before an item, which arrive as
/// `#[doc = "..."]`: their literals, one per line, as they were written.
#[derive(Default)]
pub struct Doc(Vec<String>);

impl Doc {
    /// Takes what an attribute's brackets hold. Nothing when it is another's.
    pub fn read(&mut self, inner: &[TokenTree]) {
        if let [TokenTree::Ident(name), TokenTree::Punct(_), TokenTree::Literal(text)] = inner {
            if name.to_string() == "doc" {
                self.0.push(text.to_string());
            }
        }
    }

    /// An expression for the whole text. The literals stay as written -- only
    /// the compiler reads their escapes -- so they are joined by it too; the
    /// space a `///` leaves at the start of each line is taken off at runtime.
    pub fn expr(&self) -> String {
        if self.0.is_empty() {
            return "\"\"".to_string();
        }
        format!("::core::concat!({})", self.0.join(", \"\\n\", "))
    }
}

pub enum Role {
    Export,
    Input,
    Output,
    Signal,
}

pub struct Member {
    pub name: String,
    pub type_text: String,
    pub role: Role,
    pub doc: Doc,
    /// Editor hints from the attribute, already spelled as engine values.
    pub meta: Vec<(String, String)>,
    /// The graph's own word for the type, when the author named one.
    pub data_type: String,
}

impl Member {
    /// What a `Signal<E>` field carries: the E, as it was written.
    pub fn event_type(&self) -> Result<&str, String> {
        let text = self.type_text.as_str();
        match (text.find('<'), text.rfind('>')) {
            (Some(open), Some(close)) if open < close => Ok(text[open + 1..close].trim()),
            _ => Err(format!(
                "`{}` is marked #[signal]: its type has to be Signal<what it carries>",
                self.name
            )),
        }
    }

    pub fn meta_expr(&self) -> String {
        self.meta
            .iter()
            .map(|(key, value)| format!("({}.to_string(), {})", quoted(key), value))
            .collect::<Vec<_>>()
            .join(", ")
    }
}

pub struct ParsedStruct {
    pub name: String,
    pub doc: Doc,
    /// The item with this macro's own field attributes removed, so what is
    /// emitted is the author's struct and nothing else.
    pub cleaned: String,
    pub members: Vec<Member>,
}

pub struct Parameter {
    pub name: String,
    pub type_text: String,
}

pub struct Method {
    pub name: String,
    pub doc: Doc,
    pub parameters: Vec<Parameter>,
    /// The type after `->`, when there is one.
    pub returns: Option<String>,
}

pub struct ParsedImpl {
    pub type_name: String,
    pub methods: Vec<Method>,
}

pub struct ParsedEnum {
    pub name: String,
    /// Variant name and the number it stands for. Rust assigns these the way C
    /// does -- from zero, incrementing, and continuing after an explicit one --
    /// so they are computed here rather than demanded of the author.
    pub values: Vec<(String, i64)>,
}

pub fn parse_enum(item: TokenStream) -> Result<ParsedEnum, String> {
    let tokens: Vec<TokenTree> = item.into_iter().collect();
    let at = tokens
        .iter()
        .position(|t| matches!(t, TokenTree::Ident(i) if i.to_string() == "enum"))
        .ok_or_else(|| "ph::script expects an enum".to_string())?;

    let name = match tokens.get(at + 1) {
        Some(TokenTree::Ident(ident)) => ident.to_string(),
        _ => return Err("ph::script expects a named enum".into()),
    };

    let body = tokens
        .get(at + 2)
        .and_then(|tree| group_stream(tree, Delimiter::Brace))
        .ok_or_else(|| format!("enum {name} has no variants"))?;

    let variants: Vec<TokenTree> = body.stream().into_iter().collect();
    let mut values = Vec::new();
    let mut next = 0i64;
    let mut index = 0;
    while index < variants.len() {
        // Attributes and anything else before the name.
        if matches!(&variants[index], TokenTree::Punct(p) if p.as_char() == '#') {
            index += 2;
            continue;
        }
        let TokenTree::Ident(ident) = &variants[index] else {
            index += 1;
            continue;
        };
        let variant = ident.to_string();
        index += 1;

        // A variant carrying data has no single number to stand for, and the
        // panel has nothing to offer for it.
        if index < variants.len()
            && (group_stream(&variants[index], Delimiter::Parenthesis).is_some()
                || group_stream(&variants[index], Delimiter::Brace).is_some())
        {
            return Err(format!(
                "variant {variant} carries data; a script enum has to be a plain \
                 set of choices"
            ));
        }

        if matches!(&variants[index..].first(), Some(TokenTree::Punct(p)) if p.as_char() == '=') {
            index += 1;
            let mut negative = false;
            if matches!(&variants[index..].first(), Some(TokenTree::Punct(p)) if p.as_char() == '-')
            {
                negative = true;
                index += 1;
            }
            let literal = variants
                .get(index)
                .map(|t| t.to_string())
                .unwrap_or_default();
            next = literal.parse::<i64>().map_err(|_| {
                format!("variant {variant} has a value this cannot read: {literal}")
            })?;
            if negative {
                next = -next;
            }
            index += 1;
        }

        values.push((variant, next));
        next += 1;

        while index < variants.len() {
            let comma =
                matches!(&variants[index], TokenTree::Punct(p) if p.as_char() == ',');
            index += 1;
            if comma {
                break;
            }
        }
    }

    if values.is_empty() {
        return Err(format!("enum {name} declares no variants"));
    }
    Ok(ParsedEnum { name, values })
}

pub fn parse_struct(item: TokenStream) -> Result<ParsedStruct, String> {
    let tokens: Vec<TokenTree> = item.into_iter().collect();

    let mut index = 0;
    let mut prefix = String::new();
    let mut doc = Doc::default();
    // Anything before `struct` is the author's: visibility, derives, doc
    // comments. Kept verbatim.
    while index < tokens.len() {
        if let TokenTree::Ident(ident) = &tokens[index] {
            if ident.to_string() == "struct" {
                break;
            }
        }
        if let Some(group) = group_stream(&tokens[index], Delimiter::Bracket) {
            doc.read(&group.stream().into_iter().collect::<Vec<_>>());
        }
        prefix.push_str(&tokens[index].to_string());
        prefix.push(' ');
        index += 1;
    }
    if index >= tokens.len() {
        return Err("ph::script expects a struct".into());
    }
    index += 1; // past `struct`

    let name = match tokens.get(index) {
        Some(TokenTree::Ident(ident)) => ident.to_string(),
        _ => return Err("ph::script expects a named struct".into()),
    };
    index += 1;

    let body = tokens
        .get(index)
        .and_then(|tree| group_stream(tree, Delimiter::Brace))
        .ok_or_else(|| {
            "ph::script expects a struct with named fields, not a tuple or unit struct".to_string()
        })?;

    let fields: Vec<TokenTree> = body.stream().into_iter().collect();
    let mut members = Vec::new();
    let mut cleaned_fields = String::new();

    let mut at = 0;
    while at < fields.len() {
        // Attributes. Ours are consumed; anything else is the author's and is
        // written back out.
        let mut role = None;
        let mut meta = Vec::new();
        let mut data_type = String::new();
        let mut kept_attributes = String::new();
        let mut field_doc = Doc::default();

        while at < fields.len() {
            let is_hash = matches!(&fields[at], TokenTree::Punct(p) if p.as_char() == '#');
            if !is_hash {
                break;
            }
            let Some(group) = fields
                .get(at + 1)
                .and_then(|tree| group_stream(tree, Delimiter::Bracket))
            else {
                return Err("malformed attribute on a script field".into());
            };
            let inner: Vec<TokenTree> = group.stream().into_iter().collect();
            let head = match inner.first() {
                Some(TokenTree::Ident(ident)) => ident.to_string(),
                _ => String::new(),
            };
            match head.as_str() {
                "export" | "input" | "output" | "signal" => {
                    role = Some(match head.as_str() {
                        "export" => Role::Export,
                        "input" => Role::Input,
                        "signal" => Role::Signal,
                        _ => Role::Output,
                    });
                    if let Some(args) = inner
                        .get(1)
                        .and_then(|tree| group_stream(tree, Delimiter::Parenthesis))
                    {
                        let (parsed_meta, parsed_type) = parse_meta(args.stream())?;
                        meta = parsed_meta;
                        data_type = parsed_type;
                    }
                }
                _ => {
                    field_doc.read(&inner);
                    kept_attributes.push('#');
                    kept_attributes.push_str(&fields[at + 1].to_string());
                    kept_attributes.push('\n');
                }
            }
            at += 2;
        }

        if at >= fields.len() {
            break;
        }

        // `pub` / `pub(crate)` and the field name.
        let mut visibility = String::new();
        while at < fields.len() {
            match &fields[at] {
                TokenTree::Ident(ident) if ident.to_string() == "pub" => {
                    visibility.push_str("pub ");
                    at += 1;
                    if let Some(group) = fields
                        .get(at)
                        .and_then(|tree| group_stream(tree, Delimiter::Parenthesis))
                    {
                        visibility.push_str(&group.to_string());
                        visibility.push(' ');
                        at += 1;
                    }
                }
                _ => break,
            }
        }

        let field_name = match fields.get(at) {
            Some(TokenTree::Ident(ident)) => ident.to_string(),
            _ => return Err("a script field needs a name".into()),
        };
        at += 1;

        match fields.get(at) {
            Some(TokenTree::Punct(p)) if p.as_char() == ':' => at += 1,
            _ => return Err(format!("field `{field_name}` needs a type")),
        }

        // The type, verbatim, up to the comma that ends the field. Never
        // interpreted: what the engine calls it is answered by the
        // `PhMemberType` implementation for the type itself, which is also what
        // makes a type from the generated crate work without this knowing it.
        let mut type_text = String::new();
        let mut depth = 0;
        while at < fields.len() {
            if let TokenTree::Punct(p) = &fields[at] {
                if p.as_char() == ',' && depth == 0 {
                    break;
                }
            }
            depth = angle_depth(&fields, at, depth);
            type_text.push_str(&fields[at].to_string());
            at += 1;
        }
        if at < fields.len() {
            at += 1; // the comma
        }

        cleaned_fields.push_str(&kept_attributes);
        cleaned_fields.push_str(&visibility);
        cleaned_fields.push_str(&field_name);
        cleaned_fields.push_str(": ");
        cleaned_fields.push_str(&type_text);
        cleaned_fields.push_str(",\n");

        if let Some(role) = role {
            members.push(Member {
                name: field_name,
                type_text: type_text.trim().to_string(),
                role,
                doc: field_doc,
                meta,
                data_type,
            });
        }
    }

    let cleaned = format!("{prefix}struct {name} {{\n{cleaned_fields}}}\n");
    Ok(ParsedStruct {
        name,
        doc,
        cleaned,
        members,
    })
}

/// `min = 0.0, max = 1.0, type = "image"`.
fn parse_meta(stream: TokenStream) -> Result<(Vec<(String, String)>, String), String> {
    let tokens: Vec<TokenTree> = stream.into_iter().collect();
    let mut meta = Vec::new();
    let mut data_type = String::new();

    let mut at = 0;
    while at < tokens.len() {
        let key = match &tokens[at] {
            TokenTree::Ident(ident) => ident.to_string(),
            TokenTree::Punct(p) if p.as_char() == ',' => {
                at += 1;
                continue;
            }
            other => return Err(format!("unexpected `{other}` in a field attribute")),
        };
        at += 1;
        match tokens.get(at) {
            Some(TokenTree::Punct(p)) if p.as_char() == '=' => at += 1,
            _ => return Err(format!("`{key}` needs a value")),
        }
        // A negative number arrives as two tokens.
        let mut literal = String::new();
        if let Some(TokenTree::Punct(p)) = tokens.get(at) {
            if p.as_char() == '-' {
                literal.push('-');
                at += 1;
            }
        }
        let value = tokens
            .get(at)
            .ok_or_else(|| format!("`{key}` needs a value"))?;
        literal.push_str(&value.to_string());
        at += 1;

        // `type` names the graph's own word for a port, which is not a hint for
        // the panel and does not travel with the others.
        if key == "type" {
            data_type = literal.trim_matches('"').to_string();
            continue;
        }
        meta.push((key, literal_to_value(&literal)));
    }
    Ok((meta, data_type))
}

fn literal_to_value(literal: &str) -> String {
    let text = literal.trim();
    if text == "true" || text == "false" {
        return format!("::phantom::Value::Bool({text})");
    }
    if text.starts_with('"') {
        return format!("::phantom::Value::String({text}.to_string())");
    }
    if text.contains('.') {
        return format!("::phantom::Value::Double({text})");
    }
    if text.parse::<i64>().is_ok() {
        return format!("::phantom::Value::Int({text})");
    }
    format!("::phantom::Value::String({}.to_string())", quoted(text))
}

pub fn parse_impl(item: TokenStream) -> Result<ParsedImpl, String> {
    let tokens: Vec<TokenTree> = item.into_iter().collect();

    let body_index = tokens
        .iter()
        .position(|tree| group_stream(tree, Delimiter::Brace).is_some())
        .ok_or_else(|| "ph::hooks expects an impl block".to_string())?;

    // Whatever the head is -- `impl Spinner` or `impl Component3d for Spinner`
    // -- the type being implemented is the last identifier before the body. A
    // trait impl and an inherent one both work, so a class can be written
    // either way without this having to tell them apart.
    let type_name = tokens[..body_index]
        .iter()
        .rev()
        .find_map(|tree| match tree {
            TokenTree::Ident(ident) if ident.to_string() != "impl" => Some(ident.to_string()),
            _ => None,
        })
        .ok_or_else(|| "ph::hooks could not tell which type this implements".to_string())?;

    let body: Vec<TokenTree> = group_stream(&tokens[body_index], Delimiter::Brace)
        .expect("checked above")
        .stream()
        .into_iter()
        .collect();

    let mut methods = Vec::new();
    let mut at = 0;
    let mut doc = Doc::default();
    while at < body.len() {
        let is_fn = matches!(&body[at], TokenTree::Ident(i) if i.to_string() == "fn");
        if !is_fn {
            if let Some(group) = group_stream(&body[at], Delimiter::Bracket) {
                doc.read(&group.stream().into_iter().collect::<Vec<_>>());
            }
            // It was about a constant, not about the next function.
            if matches!(&body[at], TokenTree::Punct(p) if p.as_char() == ';') {
                doc = Doc::default();
            }
            at += 1;
            continue;
        }
        let doc = std::mem::take(&mut doc);
        at += 1;
        let Some(TokenTree::Ident(name)) = body.get(at) else {
            continue;
        };
        let name = name.to_string();
        at += 1;

        let Some(arguments) = body
            .get(at)
            .and_then(|tree| group_stream(tree, Delimiter::Parenthesis))
        else {
            continue;
        };
        at += 1;

        let parameters = parse_parameters(arguments.stream());

        // `-> T` between the signature and the body, or a `where`.
        let mut returns = None;
        while at < body.len() {
            if group_stream(&body[at], Delimiter::Brace).is_some() {
                at += 1;
                break;
            }
            match (&body[at], &mut returns) {
                (TokenTree::Ident(i), _) if i.to_string() == "where" => {
                    while at < body.len()
                        && group_stream(&body[at], Delimiter::Brace).is_none()
                    {
                        at += 1;
                    }
                    continue;
                }
                (TokenTree::Punct(p), None) if p.as_char() == '-' => {
                    returns = Some(String::new());
                    at += 1; // the `>`
                }
                (tree, Some(text)) => push_spelled(text, tree),
                _ => {}
            }
            at += 1;
        }

        methods.push(Method {
            name,
            doc,
            parameters,
            returns,
        });
    }

    Ok(ParsedImpl { type_name, methods })
}

/// Adds a token the way it can be read back: `::` and a lifetime are one thing
/// in several tokens, and a space between them is an error.
fn push_spelled(text: &mut String, tree: &TokenTree) {
    text.push_str(&tree.to_string());
    if !matches!(tree, TokenTree::Punct(p) if p.spacing() == Spacing::Joint) {
        text.push(' ');
    }
}

fn parse_parameters(stream: TokenStream) -> Vec<Parameter> {
    let tokens: Vec<TokenTree> = stream.into_iter().collect();
    let mut parameters = Vec::new();

    // Split on top-level commas. The receiver is whichever chunk mentions
    // `self`, and it is not a parameter the engine sends.
    let mut chunk: Vec<TokenTree> = Vec::new();
    let mut chunks: Vec<Vec<TokenTree>> = Vec::new();
    let mut depth = 0;
    for (at, token) in tokens.iter().enumerate() {
        if let TokenTree::Punct(p) = token {
            if p.as_char() == ',' && depth == 0 {
                chunks.push(std::mem::take(&mut chunk));
                continue;
            }
        }
        depth = angle_depth(&tokens, at, depth);
        chunk.push(token.clone());
    }
    if !chunk.is_empty() {
        chunks.push(chunk);
    }

    for chunk in chunks {
        if chunk.iter().any(|token| token.to_string() == "self") {
            continue;
        }
        // `name : Type` -- everything after the first colon is the type.
        let Some(colon) = chunk.iter().position(|token| token.to_string() == ":") else {
            continue;
        };
        let mut type_text = String::new();
        for token in &chunk[colon + 1..] {
            push_spelled(&mut type_text, token);
        }
        if type_text.is_empty() {
            continue;
        }
        // Past a `mut`, and without the underscore that says it is not used.
        let name = chunk[..colon]
            .last()
            .map(|name| name.to_string().trim_start_matches('_').to_string())
            .unwrap_or_default();
        parameters.push(Parameter { name, type_text });
    }
    parameters
}
