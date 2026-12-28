#pragma once

#include "reflection/PhMetaKey.hpp"

// Metadata about objects and what they work with.
namespace PhMeta {
// Property-level, on a reference to a resource: the object names the resource
// or reads what it has, and does not use it. Without this, a resource in a
// writable reference property is leased while its owner is active
// (PhObjectLeases) -- which for a device means opening it. A camera reading a
// calibrator's result must not start the calibrator's own camera.
inline constexpr PhMetaFlag NoLease{"noLease"};
// Marks a reference the declaring object owns, so it serializes inline.
inline constexpr PhMetaFlag Owned{"owned"};
// Property-level, on a string that names something in a scene. "object": the id
// of an object; "property": a property of the object the node is about.
inline constexpr PhMetaKey<std::string> Ref{"ref"};

// Property-level. The value is the name of a provider of this kind
// (PhProvided: "physics", "ml", "face" ...), empty for the kind's default. A
// project export reads it to ship the plugin that brings that provider.
inline constexpr PhMetaKey<std::string> ProviderKind{"providerKind"};
// Property-level. The value is a name that means something to the default
// provider of this kind (a colour space of its configuration), empty for none.
// A project export ships the plugin that brings that provider when there is
// one.
inline constexpr PhMetaKey<std::string> NamesFromProvider{"namesFromProvider"};
// Type-level. Any object of this type works through some provider of these
// kinds (space separated) without naming one: a calibrator solves with
// whichever calibration provider there is.
inline constexpr PhMetaKey<std::string> UsesProviders{"usesProviders"};

// Property-level. A credential: masked in the panel, withheld from the generic
// tools, and never written into a committed (Project scope) file.
inline constexpr PhMetaFlag Secret{"secret"};
// Property-level. Changed only by the person at this machine: shown to remote
// callers (MCP tools, JSON-RPC) but refused when they write it. For switches
// that widen what the engine can see -- global input reads every key typed
// on the machine, so an agent must not be able to turn it on for itself.
inline constexpr PhMetaFlag LocalOnly{"localOnly"};
// Method-level. It opens, closes or makes a project: a remote endpoint that
// must not swap the show under a running machine refuses it (PhMcpAccess).
inline constexpr PhMetaFlag ChangesProject{"changesProject"};
// Method-level, on a subsystem's or a static one. It waits, for the network or
// for work done elsewhere, and may be called from any thread. A remote caller's
// thread runs it (object_call), where any other method runs on the engine's:
// there the wait would stop everything, and what it waits for with it.
//
// It ends when PhCallerStop::token() is asked to: the caller has gone.
//
// ⚠️ Several may be in it at once. A plugin's subsystem ends the waits in its
// finalize(), and returns from there once nobody is in one any more.
inline constexpr PhMetaFlag Waits{"waits"};
} // namespace PhMeta
