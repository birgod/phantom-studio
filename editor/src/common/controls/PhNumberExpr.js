.pragma library

// Arithmetic for numeric fields: "1920/2", "0.5*(3+1)", "-2e-3".
//
// A small recursive-descent parser rather than eval(): a field must only ever
// produce a number, never run whatever was typed or pasted into it.
//
//   expr   := term (('+' | '-') term)*
//   term   := unary (('*' | '/') unary)*
//   unary  := ('+' | '-') unary | '(' expr ')' | number
//
// Anything else — trailing junk, an unfinished "1+", the mixed "—"
// placeholder — is NaN, so a live edit simply doesn't commit until the text is
// a whole expression again.

function evaluate(text) {
    // Full-width input from an IME, and the multiplication/division/minus
    // signs people copy from elsewhere.
    var s = String(text)
        .replace(/[！-～]/g, function(c) {
            return String.fromCharCode(c.charCodeAt(0) - 0xFEE0) })
        .replace(/[×]/g, "*").replace(/[÷]/g, "/")
        .replace(/[−]/g, "-")
        .replace(/\s+/g, "")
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
