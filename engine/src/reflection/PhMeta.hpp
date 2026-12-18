#pragma once

#include <string_view>

// The metadata keys reflection declarations agree on.
//
// Keys are plain strings, so a typo does not fail to compile -- it silently
// produces a declaration nobody reads. Engine, editor and bindings all key off
// the same names, so they are named once here instead of being spelled out at
// each of the several hundred use sites.
namespace PhMeta {

// --- Presentation -----------------------------------------------------------
// Grouping label for browsers, menus and the property panel.
inline constexpr std::string_view Category = "category";
// Human-readable explanation, surfaced as documentation by bindings.
inline constexpr std::string_view Description = "description";
// Overrides the editor widget chosen for a property ("path", "combo", ...).
inline constexpr std::string_view Widget = "widget";
// Hides a member from the property panel while keeping it reflected.
inline constexpr std::string_view EditorVisible = "editorVisible";
// Property-level. Names another reflected property on the same object; the row
// is shown only while that property answers yes -- its value is true, or equals
// EditorVisibleEquals when an expected value is given.
//
// A name rather than a predicate, for the reason PhMeta::OmitWhen is a name:
// what the condition means belongs to the type that has to know it, and a
// property is something a scripted class can declare too. Both are also why
// this stays plain data, which is what lets it travel to every consumer that
// reads reflection.
inline constexpr std::string_view EditorVisibleWhen = "editorVisibleWhen";
inline constexpr std::string_view EditorVisibleEquals = "editorVisibleEquals";
// Property-level. Names another reflected property on the same object whose
// value the widget needs before it can offer anything: which pin header a pin
// picker lists the pins of. Resolved into the row beside the value, the way
// EditorVisibleWhen is, so a widget never reaches for a sibling by itself and
// the panel never has to know what the pair means.
inline constexpr std::string_view WidgetSource = "widgetSource";
// Property-level. Names the reflected method, `<what>Options`, that answers a
// dropdown's choices, one per line as "value" or "value\tlabel". A method, not
// a property, so the choices are asked for each time and never saved.
inline constexpr std::string_view OptionsMethod = "optionsMethod";

// --- Numeric ranges ---------------------------------------------------------
inline constexpr std::string_view Min = "min";
inline constexpr std::string_view Max = "max";
inline constexpr std::string_view Step = "step";
inline constexpr std::string_view Decimals = "decimals";
// The unit a number is in, for whoever reads or writes it without the code:
// "deg", "rad", "m", "s", "px". Every reflected angle says it (the API lint
// asks), and every one is in degrees; radians belong to kinematic
// coordinates, which are tensors, not properties.
inline constexpr std::string_view Unit = "unit";

// --- References and containers ---------------------------------------------
// Marks a property as a reference and names the referenced type.
inline constexpr std::string_view RefType = "refType";
// Names the referenced type for the elements of a container property.
inline constexpr std::string_view RefElement = "refElement";
// Property-level, on a reference to a resource: the object names the resource
// or reads what it has, and does not use it. Without this, a resource held in a
// writable reference property is enabled while its owner is active
// (PhObjectUses) -- which for a device means opening it. A camera reading a
// calibrator's result must not start the calibrator's own camera.
inline constexpr std::string_view NoClaim = "noClaim";
// Marks a reference the declaring object owns, so it serializes inline.
inline constexpr std::string_view Owned = "owned";
inline constexpr std::string_view Ref = "ref";

// --- Types ------------------------------------------------------------------
// Names the enum for a property stored as its underlying integer.
inline constexpr std::string_view Enum = "enum";
// Excluded from serialization; runtime state only.
inline constexpr std::string_view Transient = "transient";
// Method-level. The engine calls this itself, at a point it chooses: lifecycle,
// the safe-point pumps, loading code, the remote transport's own switches.
// Remote callers (MCP tools, JSON-RPC) can neither call nor see it -- one call
// from outside tears down or reconfigures the process they are talking to.
// Scripts still can: a project's own code is trusted.
//
// An override keeps it: every server re-registers initialize/finalize, and
// marking PhSubsystem's covers them all.
inline constexpr std::string_view Internal = "internal";
// Method-level. Calling it changes nothing (looking, listing, drawing a
// picture), so an agent's approval gate lets the call through as it does a
// property read. Kept by an override, as Internal is.
inline constexpr std::string_view ReadOnly = "readOnly";
// Method-level. It opens, closes or makes a project: a remote endpoint that
// must not swap the show under a running machine refuses it (PhMcpAccess).
inline constexpr std::string_view ChangesProject = "changesProject";

// --- Assets -----------------------------------------------------------------
inline constexpr std::string_view AssetKind = "assetKind";
inline constexpr std::string_view AssetPreview = "assetPreview";
inline constexpr std::string_view AssetIcon = "assetIcon";
inline constexpr std::string_view AssetColor = "assetColor";
inline constexpr std::string_view AssetAction = "assetAction";
inline constexpr std::string_view AssetActionWhen = "assetActionWhen";
inline constexpr std::string_view Extensions = "extensions";
// On a resource type: "<component type> <property>", the 3D component that
// shows it and its property naming it. Dropped into a 3D scene, the resource
// becomes a node with that component showing it.
inline constexpr std::string_view ShownBy = "shownBy";
// Names a codec domain by its interface ("Ph3dCodecInterface") whose codecs'
// extensions this type also claims. For a resource that is a view over
// whatever formats are decodable, so a plugin codec adds its format with no
// change to the resource.
inline constexpr std::string_view CodecExtensions = "codecExtensions";
// Names a static method `bool (std::string path)` that says whether a file is
// this type's, for an extension another type claims too (a .ply of splats or
// of points): the type whose method says yes wins, else the one with none.
inline constexpr std::string_view ClaimsFile = "claimsFile";
inline constexpr std::string_view PathFilter = "pathFilter";
inline constexpr std::string_view PathMode = "pathMode";
inline constexpr std::string_view Creatable = "creatable";
// A newly created asset of this type is a real file of its own format (a .py
// for a script), not the usual sibling .res holding serialized properties.
// That is what lets an external editor open it, a file watcher see it change,
// and another script import it by name.
inline constexpr std::string_view CreatesSourceFile = "createsSourceFile";
// With CreatesSourceFile: names a static method `std::string (std::string
// variant)` that says what a new file of the type holds. Without it only a
// script's language writes one; anything else starts empty.
inline constexpr std::string_view NewFile = "newFile";
// On a property that names an asset: the asset type a new one is made of when
// the editor offers "New ..." among its choices. Made, named, chosen and opened
// in one step, so nothing has to be written in place to be started.
inline constexpr std::string_view NewAsset = "newAsset";
// On a settings property: the scripting language whose language server this
// command starts. What lets the editor collect them from every section,
// including ones a plugin registered.
inline constexpr std::string_view ScriptLanguageServer = "scriptLanguageServer";
inline constexpr std::string_view Preload = "preload";

// --- Scene and presets ------------------------------------------------------
inline constexpr std::string_view SceneKind = "sceneKind";
inline constexpr std::string_view NodePreset = "nodePreset";
inline constexpr std::string_view MeshPreset = "meshPreset";
inline constexpr std::string_view PresetCategory = "presetCategory";
inline constexpr std::string_view PresetCompanions = "presetCompanions";
inline constexpr std::string_view CompanionComponents = "companionComponents";
inline constexpr std::string_view RequiresFeature = "requiresFeature";
inline constexpr std::string_view Priority = "priority";
// Type-level, on a node type: the reflected base its components derive from
// ("Component3d"). What the editor reads to tell, without the node, which
// components a node of the kind takes -- Add Component, paste.
inline constexpr std::string_view ComponentBase = "componentBase";
// Type-level, on a node type: its Transform card's rows, space-separated
// property names in order ("position eulerAngles scale"). The rows are drawn
// like any reflected row; the transform lock covers them.
inline constexpr std::string_view TransformProperties = "transformProperties";
// Property-level, on a transform property: the Transform card's Reset leaves
// it as it is (a layer's size). Copy and Paste still carry it.
inline constexpr std::string_view KeptOnReset = "keptOnReset";

// --- Scenes -----------------------------------------------------------------
// Type-level, on an asset type that is not a scene: the kind of scene an asset
// of it opens in to be edited (a Graph in a GraphScene, which then reads and
// writes the asset's own file).
inline constexpr std::string_view EditedIn = "editedIn";

// --- Graph nodes ------------------------------------------------------------
// Property-level, on a node's text: it may have holes, "{{order.name}}", each
// name an input pin of the node (PhTextTemplate, PhGraphNode::syncHoles).
inline constexpr std::string_view TextTemplate = "textTemplate";
// Type-level, on a node kind that runs for as long as its graph does -- a
// clock, a listener, a place in the audio chain. A OneShot Graph Scene's runs
// end, so they hold none.
inline constexpr std::string_view LiveOnly = "liveOnly";

// Type-level, on a node kind whose events start runs of a OneShot graph (a
// webhook, a schedule): it listens in the open graph and, in a run's instance,
// gives the event that run is for. LiveOnly does not keep it out of one, but
// out of a For Each.
inline constexpr std::string_view StartsRuns = "startsRuns";

// --- Component composition --------------------------------------------------
// At most one component of this exact type per node.
inline constexpr std::string_view Unique = "unique";
// Space-separated roles a node holds at most one component of. Components that
// answer the same single-provider lookup declare the same role, so a second one
// is rejected instead of being silently ignored. See PhComponentRules.hpp.
inline constexpr std::string_view ExclusiveRoles = "exclusiveRoles";
// Space-separated component types (or bases of them) this one only means
// something beside. The editor offers it only where they are present; nothing
// rejects it, because a node is loaded in the order it was saved. See
// PhComponentRules.hpp.
inline constexpr std::string_view RequiresComponents = "requiresComponents";
// Reflected name of the editor-only overlay component that edits this one in
// the viewport. The editor attaches it in Edit mode instead of hard-coding a
// tool per component type.
inline constexpr std::string_view EditComponent = "editComponent";
// Space-separated reflected commands that act on one component of this type,
// each constructed from it alone ({"component"}). The component's card menu
// offers them, so an action belongs to the type and is undone like any edit;
// an agent runs the same command through command_execute.
inline constexpr std::string_view ComponentCommands = "componentCommands";
// On a method of a component without arguments: the label of a button its card
// has while the scene plays. For what is done to the running thing (start it,
// cancel it), where a ComponentCommand edits the scene.
inline constexpr std::string_view ComponentAction = "componentAction";
// On a property or method of a PhProcedureResource: the name of the step it
// belongs to (PhProcedureStep::name). The editor groups the rows and the
// actions by it; whatever names none is shown above the steps.
inline constexpr std::string_view ProcedureStep = "procedureStep";
// Type-level. A reference that asks for a base of this type does not offer it:
// only one that asks for this type, or one between it and its derived types.
// Tools are sensor sources (they show what they see), but a property that reads
// sensors wants a device or a processor, not a calibration session.
inline constexpr std::string_view OfferedByName = "offeredByName";
// An overlay the editor attaches by itself (gizmo, shape editor). Reflected so
// it can be created by name, but never offered in Add Component.
inline constexpr std::string_view EditorOnly = "editorOnly";

// --- Settings ---------------------------------------------------------------
// Type-level, on a PhSettings section. The two are independent: where a
// section is stored (who owns it) and who honours it (engine or editor).
// "Project" | "User" -- committed with the project, or personal to this user.
inline constexpr std::string_view SettingsScope = "settingsScope";
// "Runtime" | "Editor" -- honoured by the headless engine, or by the GUI only.
inline constexpr std::string_view SettingsDomain = "settingsDomain";
// Type-level. Names a QML file that replaces the generated property grid for
// this section. For the sections a grid cannot express -- a list of plugins
// with versions and states, a server's live status, a palette of swatches.
// Sections without it are rendered from reflection as usual.
inline constexpr std::string_view SettingsPage = "settingsPage";
// Property-level. A credential: masked in the panel, withheld from the generic
// tools, and never written into a committed (Project scope) file.
inline constexpr std::string_view Secret = "secret";
// Property-level. Changed only by the person at this machine: shown to remote
// callers (MCP tools, JSON-RPC) but refused when they write it. For switches
// that widen what the engine can see -- global input reads every key typed
// on the machine, so an agent must not be able to turn it on for itself.
inline constexpr std::string_view LocalOnly = "localOnly";

// --- What a project needs to run --------------------------------------------
// Property-level. The value is the name of a provider of this kind
// (PhProvided: "physics", "ml", "face" ...), empty for the kind's default. A
// project export reads it to ship the plugin that brings that provider.
inline constexpr std::string_view ProviderKind = "providerKind";
// Type-level. Any object of this type works through some provider of these
// kinds (space separated) without naming one: a calibrator solves with
// whichever calibration provider there is.
inline constexpr std::string_view UsesProviders = "usesProviders";

// Method-level. This method returns whatever type its first parameter names,
// among the ones deriving from the type named here ("Subsystem"). The engine
// already behaves that way -- getSubsystem("ResourceServer") hands back a
// ResourceServer -- but the signature says PhVariant, so a script author is
// told nothing: no completion on the result, and no completion on the name
// either. Saying it here is what lets a binding write the shape out.
inline constexpr std::string_view ReturnsTypeNamedBy = "returnsTypeNamedBy";

// Property-level. Names a readonly bool on the property's own type that says
// the value is still unset; serialization then leaves it out.
//
// For a property every object carries whether or not it is used -- the script
// slot -- where writing it regardless would put a table nobody filled into
// every entry of every scene file. It is the value that answers, not a
// comparison here: what "unset" means belongs to the type that has to know it.
inline constexpr std::string_view OmitWhen = "omitWhen";

} // namespace PhMeta
