import QtQuick

// How a declared name is written for a person to read.
//
// One copy, because three panels were carrying the same six lines with a
// comment saying they had to match -- which is a rule waiting to drift rather
// than a rule.
//
// Not a control, so it is instantiated rather than used as a tag:
//
//     PhNaming { id: naming }
//     ... naming.humanize(prop.name)
QtObject {
    // "frameRate" -> "Frame Rate", "_vec" -> "Vec", "uv2" -> "Uv 2".
    //
    // The leading underscore goes because it is a C# and C++ habit for "this
    // field is mine", which is a statement about the code rather than about the
    // value -- and the panel is showing the value. The name itself keeps it:
    // that is what reads and writes the member.
    function humanize(name) {
        if (!name)
            return ""
        var bare = name.replace(/^_+/, "")
        if (!bare)
            return name
        var out = bare.replace(/([a-z])([A-Z])/g, "$1 $2")
                      .replace(/([A-Za-z])([0-9])/g, "$1 $2")
        return out.charAt(0).toUpperCase() + out.slice(1)
    }
}
