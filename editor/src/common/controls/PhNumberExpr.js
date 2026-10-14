.pragma library

// Arithmetic for numeric fields: "1920/2", "0.5*(3+1)", "-2e-3", and the
// relative "+=10", "*=2" that change the current value rather than replace it.
//
// A small recursive-descent parser rather than eval(): a field must only ever
// produce a number, never run whatever was typed or pasted into it.
//
//   input  := ('+=' | '-=' | '*=' | '/=') expr | expr
//   expr   := term (('+' | '-') term)*
//   term   := unary (('*' | '/') unary)*
//   unary  := ('+' | '-') unary | '(' expr ')' | number
//
// Anything else — trailing junk, an unfinished "1+", the mixed "—"
// placeholder — is NaN / null, so a live edit simply doesn't commit until the
// text is a whole expression again.

// Full-width input from an IME, and the multiplication/division/minus signs
// people copy from elsewhere.
function normalized(text) {
    return String(text)
        .replace(/[！-～]/g, function(c) {
            return String.fromCharCode(c.charCodeAt(0) - 0xFEE0) })
        .replace(/[×]/g, "*").replace(/[÷]/g, "/")
        .replace(/[−]/g, "-")
        .replace(/\s+/g, "")
}

function evaluate(text) {
    var s = normalized(text)
    var pos = 0

    function peek() { return s.charAt(pos) }
    function number() {
        var m = /^(\d+\.?\d*|\.\d+)(e[+-]?\d+)?/i.exec(s.slice(pos))
        if (!m) return NaN
        pos += m[0].length
        return parseFloat(m[0])
    }
    function unary() {
        var c = peek()
        if (c === "+") { pos++; return unary() }
        if (c === "-") { pos++; return -unary() }
        if (c === "(") {
            pos++
            var v = expr()
            if (peek() !== ")") return NaN
            pos++
            return v
        }
        return number()
    }
    function term() {
        var v = unary()
        for (;;) {
            var c = peek()
            if (c === "*") { pos++; v *= unary() }
            else if (c === "/") { pos++; v /= unary() }
            else return v
        }
    }
    function expr() {
        var v = term()
        for (;;) {
            var c = peek()
            if (c === "+") { pos++; v += term() }
            else if (c === "-") { pos++; v -= term() }
            else return v
        }
    }

    if (s.length === 0) return NaN
    var v = expr()
    return pos === s.length ? v : NaN
}

// {value} for a plain expression, {op, by} for a relative one, null when the
// text is neither (yet).
function parse(text) {
    var m = /^([+\-*/])=(.*)$/.exec(normalized(text))
    if (m) {
        var by = evaluate(m[2])
        return Number.isFinite(by) ? { op: m[1], by: by } : null
    }
    var v = evaluate(text)
    return Number.isFinite(v) ? { value: v } : null
}

function isRelative(text) {
    var p = parse(text)
    return p !== null && p.op !== undefined
}

// `base` changed by `op`/`by`; NaN when that has no answer (dividing by 0).
function apply(op, by, base) {
    var v = op === "+" ? base + by
          : op === "-" ? base - by
          : op === "*" ? base * by
          : base / by
    return Number.isFinite(v) ? v : NaN
}

// The value the text asks for, relative to `base`; NaN when it asks for none.
function resolve(text, base) {
    var p = parse(text)
    if (p === null) return NaN
    return p.op !== undefined ? apply(p.op, p.by, base) : p.value
}

// What a field commits for a relative change that each selected object makes
// to its own value (PhPropertyModel: phRelativeChange). The range travels
// with it, since each object's result is clamped on its own.
function relativeEdit(op, by, min, max) {
    var e = { relative: op, by: by }
    if (min !== undefined && Number.isFinite(min)) e.min = min
    if (max !== undefined && Number.isFinite(max)) e.max = max
    return e
}
