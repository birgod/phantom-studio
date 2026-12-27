#pragma once

#include "reflection/PhMetaKey.hpp"

// Metadata of scene nodes and their components.
namespace PhMeta {
// Type-level, on a node type: the reflected base its components derive from
// ("Component3d"). What the editor reads to tell, without the node, which
// components a node of the kind takes -- Add Component, paste.
inline constexpr PhMetaKey<std::string> ComponentBase{"componentBase"};
// Type-level, on a node type: its Transform card's rows, space-separated
// property names in order ("position eulerAngles scale"). The rows are drawn
// like any reflected row; the transform lock covers them.
inline constexpr PhMetaKey<std::string> TransformProperties{
    "transformProperties"};
// Property-level, on a transform property: the Transform card's Reset leaves
// it as it is (a layer's size). Copy and Paste still carry it.
inline constexpr PhMetaFlag KeptOnReset{"keptOnReset"};

// Type-level, on a component: New offers a node carrying one, by this name.
inline constexpr PhMetaKey<std::string> NodePreset{"nodePreset"};
// With NodePreset: the group it is offered in.
inline constexpr PhMetaKey<std::string> PresetCategory{"presetCategory",
                                                       "General"};
// With NodePreset: the components the new node gets beside it, space-separated
// (a source's renderer).
inline constexpr PhMetaKey<std::string> PresetCompanions{"presetCompanions"};
// Type-level, on a component: the ones added with it wherever it is added,
// space-separated, unless the node has them.
inline constexpr PhMetaKey<std::string> CompanionComponents{
    "companionComponents"};

// At most one component of this exact type per node.
inline constexpr PhMetaFlag Unique{"unique"};
// Space-separated roles a node holds at most one component of. Components that
// answer the same single-provider lookup declare the same role, so a second one
// is rejected instead of being silently ignored. See PhComponentRules.hpp.
inline constexpr PhMetaKey<std::string> ExclusiveRoles{"exclusiveRoles"};
// Space-separated component types (or bases of them) this one only means
// something beside. The editor offers it only where they are present; nothing
// rejects it, because a node is loaded in the order it was saved. See
// PhComponentRules.hpp.
inline constexpr PhMetaKey<std::string> RequiresComponents{
    "requiresComponents"};
// On a component or a property of one: the PhPhysicsFeature it needs of the
// physics provider.
inline constexpr PhMetaKey<std::string> RequiresFeature{"requiresFeature"};

// Type-level, on a node or component: each property it shows changes only with
// a notification (PhObject::propertyRevision) or with where it is in the scene,
// so that what was described of it stands until then. Not taken over by the
// types that derive from it.
inline constexpr PhMetaFlag TellsChanges{"tellsChanges"};

// Reflected name of the editor-only overlay component that edits this one in
// the viewport. The editor attaches it in Edit mode instead of hard-coding a
// tool per component type.
inline constexpr PhMetaKey<std::string> EditComponent{"editComponent"};
// An overlay the editor attaches by itself (gizmo, shape editor). Reflected so
// it can be created by name, but never offered in Add Component.
inline constexpr PhMetaFlag EditorOnly{"editorOnly"};
// Space-separated reflected commands that act on one component of this type,
// each constructed from it alone ({"component"}). The component's card menu
// offers them, so an action belongs to the type and is undone like any edit;
// an agent runs the same command through command_execute.
inline constexpr PhMetaKey<std::string> ComponentCommands{"componentCommands"};
// On a method of a component without arguments: the label of a button its card
// has while the scene plays. For what is done to the running thing (start it,
// cancel it), where a ComponentCommand edits the scene.
inline constexpr PhMetaKey<std::string> ComponentAction{"componentAction"};
} // namespace PhMeta
