import QtQuick

// Maps a graph port descriptor to its theme colour. Shared by the graph canvas
// and the property panel, which draw the same ports and must agree on the
// tints; the type -> role mapping lives here and the tints themselves in
// `theme.color.port.*`.
QtObject {
    // Lower-cased data type, or "any" when the port carries none.
    function normalizedType(port) {
        if (!port || !port.dataType)
            return "any"
        return ("" + port.dataType).toLowerCase()
    }

    function colorFor(port) {
        if (!port)
            return theme.color.port.unknown
        if (port.kind === "exec")
            return theme.color.port.exec

        var t = normalizedType(port)
        // Channels are numbers, and one of them is a number.
        if (t === "channels" || t === "number" || t === "float" || t === "double" || t === "int")
            return theme.color.port.number
        if (t === "bool" || t === "boolean")
            return theme.color.port.bool
        if (t === "string" || t === "text" || t === "path")
            return theme.color.port.string
        if (t.indexOf("image") >= 0)
            return theme.color.port.image
        if (t.indexOf("texture") >= 0)
            return theme.color.port.texture
        // A shader's: float2 to float4, and floatN, as wide as what is wired.
        if (t.indexOf("float") === 0 || t.indexOf("vec") >= 0 || t.indexOf("vector") >= 0)
            return theme.color.port.vector
        if (t.indexOf("agent") === 0)
            return theme.color.port.agent
        if (t.indexOf("object") >= 0 || t.indexOf("ref") >= 0)
            return theme.color.port.object
        if (t === "any")
            return theme.color.port.any
        return theme.color.port.default
    }
}
