#pragma once

#include "reflection/PhMetaKey.hpp"

// The keys every consumer of reflection reads: how a member is shown, what a
// number means, what is kept and who may call it. The ones one module gives a
// meaning to are in that module's own header.
namespace PhMeta {
// Grouping label for browsers, menus and the property panel.
inline constexpr PhMetaKey<std::string> Category{"category"};
// What people read where the name would show: a command in a menu, a row.
inline constexpr PhMetaKey<std::string> Label{"label"};
// Human-readable explanation, surfaced as documentation by bindings.
inline constexpr PhMetaKey<std::string> Description{"description"};
// Overrides the editor widget chosen for a property ("path", "combo", ...).
inline constexpr PhMetaKey<std::string> Widget{"widget"};
// Hides a member from the property panel while keeping it reflected.
inline constexpr PhMetaKey<bool> EditorVisible{"editorVisible", true};
// Property-level. Names another reflected property on the same object; the row
// is shown only while that property answers yes -- its value is true, or equals
// EditorVisibleEquals when an expected value is given.
//
// A name rather than a predicate, for the reason PhMeta::OmitWhen is a name:
// what the condition means belongs to the type that has to know it, and a
// property is something a scripted class can declare too. Both are also why
// this stays plain data, which is what lets it travel to every consumer that
// reads reflection.
inline constexpr PhMetaKey<std::string> EditorVisibleWhen{"editorVisibleWhen"};
inline constexpr PhMetaKey<PhVariant> EditorVisibleEquals{
    "editorVisibleEquals"};
// Property-level. Names another reflected property on the same object whose
// value the widget needs before it can offer anything: which pin header a pin
// picker lists the pins of. Resolved into the row beside the value, the way
// EditorVisibleWhen is, so a widget never reaches for a sibling by itself and
// the panel never has to know what the pair means.
inline constexpr PhMetaKey<std::string> WidgetSource{"widgetSource"};
// Property-level. Names the reflected method, `<what>Options`, that answers a
// dropdown's choices, one per line as "value" or "value\tlabel". A method, not
// a property, so the choices are asked for each time and never saved.
inline constexpr PhMetaKey<std::string> OptionsMethod{"optionsMethod"};

inline constexpr PhMetaKey<double> Min{"min"};
inline constexpr PhMetaKey<double> Max{"max"};
inline constexpr PhMetaKey<double> Step{"step"};
inline constexpr PhMetaKey<int64_t> Decimals{"decimals"};
// The unit a number is in, for whoever reads or writes it without the code:
// "deg", "rad", "m", "s", "px". Every reflected angle says it (the API lint
// asks), and every one is in degrees; radians belong to kinematic
// coordinates, which are tensors, not properties.
inline constexpr PhMetaKey<std::string> Unit{"unit"};

// Property-level, on a path: the files its dialog shows ("Images (*.png)"), and
// what it asks for: "save" or "directory", a file to open without it.
inline constexpr PhMetaKey<std::string> PathFilter{"pathFilter"};
inline constexpr PhMetaKey<std::string> PathMode{"pathMode"};

// Excluded from serialization; runtime state only.
inline constexpr PhMetaFlag Transient{"transient"};
// Property-level. Names a readonly bool on the property's own type that says
// the value is still unset; serialization then leaves it out. One that takes
// anything (a PhVariant) is unset when it holds nothing, and a list or a map
// says "empty" when nothing is in it.
//
// For a property every object carries whether or not it is used -- the script
// slot -- where writing it regardless would put a table nobody filled into
// every entry of every scene file. It is the value that answers, not a
// comparison here: what "unset" means belongs to the type that has to know it.
inline constexpr PhMetaKey<std::string> OmitWhen{"omitWhen"};
// Of a Transient property that is another way to write saved ones: their names,
// separated by spaces. The angles of a rotation are the case: setting them
// changes the rotation, and that is what a file has.
inline constexpr PhMetaKey<std::string> SavedAs{"savedAs"};
// Method-level. The engine calls this itself, at a point it chooses: lifecycle,
// the safe-point pumps, loading code, the remote transport's own switches.
// Remote callers (MCP tools, JSON-RPC) can neither call nor see it -- one call
// from outside tears down or reconfigures the process they are talking to.
// Scripts still can: a project's own code is trusted.
//
// An override keeps it: every server re-registers initialize/finalize, and
// marking PhSubsystem's covers them all.
inline constexpr PhMetaFlag Internal{"internal"};
// Method-level. Calling it changes nothing (looking, listing, drawing a
// picture), so an agent's approval gate lets the call through as it does a
// property read. Kept by an override, as Internal is.
inline constexpr PhMetaFlag ReadOnly{"readOnly"};
// Type-level. A reference that asks for a base of this type does not offer it:
// only one that asks for this type, or one between it and its derived types.
// Tools are sensor sources (they show what they see), but a property that reads
// sensors wants a device or a processor, not a calibration session.
inline constexpr PhMetaFlag OfferedByName{"offeredByName"};
// Method-level. This method returns whatever type its first parameter names,
// among the ones deriving from the type named here ("Subsystem"). The engine
// already behaves that way -- getSubsystem("ResourceServer") hands back a
// ResourceServer -- but the signature says PhVariant, so a script author is
// told nothing: no completion on the result, and no completion on the name
// either. Saying it here is what lets a binding write the shape out.
inline constexpr PhMetaKey<std::string> ReturnsTypeNamedBy{
    "returnsTypeNamedBy"};
} // namespace PhMeta
