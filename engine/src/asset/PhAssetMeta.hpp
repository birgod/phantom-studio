#pragma once

#include "reflection/PhMetaKey.hpp"

// Metadata of the types assets are made of: what the browser shows, which files
// are theirs, what New makes.
namespace PhMeta {
// Type-level. The word the browser files a type under, for the types that are
// one kind to a person ("mesh3d"). The type's own name without it.
inline constexpr PhMetaKey<std::string> AssetKind{"assetKind"};
// Type-level. How it is previewed: "media" (the live picture it has),
// "image", "video", "mesh", "audio" ...
inline constexpr PhMetaKey<std::string> AssetPreview{"assetPreview"};
// Type-level. Its icon (a name of the editor's set) and its colour ("#3ec7a6").
inline constexpr PhMetaKey<std::string> AssetIcon{"assetIcon"};
inline constexpr PhMetaKey<std::string> AssetColor{"assetColor"};
// Type-level. What an asset of the type opens in when it is not a scene:
// "text", "script", "graph", "timeline".
inline constexpr PhMetaKey<std::string> AssetEditor{"assetEditor"};
// Type-level, on a scene: "2D", "3D", "Composite", "Graph".
inline constexpr PhMetaKey<std::string> SceneKind{"sceneKind"};
// Method-level. The label of an action an asset of the type offers.
inline constexpr PhMetaKey<std::string> AssetAction{"assetAction"};
// With AssetAction: the assets it is offered on, of the ones of the type:
// "sourceBacked", "container" or "internal". All without it.
inline constexpr PhMetaKey<std::string> AssetActionWhen{"assetActionWhen"};
// On a property or method of a PhProcedureResource: the name of the step it
// belongs to (PhProcedureStep::name). The editor groups the rows and the
// actions by it; whatever names none is shown above the steps.
inline constexpr PhMetaKey<std::string> ProcedureStep{"procedureStep"};

// Type-level. The file extensions the type opens, space-separated, no dots.
inline constexpr PhMetaKey<std::string> Extensions{"extensions"};
// Names a codec domain by its interface ("Ph3dCodecInterface") whose codecs'
// extensions this type also claims. For a resource that is a view over
// whatever formats are decodable, so a plugin codec adds its format with no
// change to the resource.
inline constexpr PhMetaKey<std::string> CodecExtensions{"codecExtensions"};
// Names a static method `bool (std::string path)` that says whether a file is
// this type's, for an extension another type claims too (a .ply of splats or
// of points): the type whose method says yes wins, else the one with none.
inline constexpr PhMetaKey<std::string> ClaimsFile{"claimsFile"};
// With ClaimsFile: a file its method says no to is not one of the type, even
// where no other type takes the extension. For an extension that says little of
// what is in a file (.json).
inline constexpr PhMetaFlag OnlyClaimed{"onlyClaimed"};
// The extensions, as Extensions has them, of files that belong to one of the
// type and are beside it under its name: they come in with it when it is
// imported.
inline constexpr PhMetaKey<std::string> Companions{"companions"};
// Type-level. Whether an asset's source file is read through PhFile and by
// nothing else, so that an exported project can have it packed. Say it only of
// a type that was looked through: a library that opens the path itself does
// not find it then.
inline constexpr PhMetaKey<bool> PacksSource{"packsSource"};
// Property-level, on a material's reference to a texture: what the numbers of
// that are on a surface, by a name of PhTextureCompression ("Color", "Normal",
// "Data"). An exported project has a picture that only such properties name
// compressed for that.
//
// Anywhere else a picture is a colour, as most are. "Any" is for a reference
// that may be to other numbers too, where only a person knows (a graph's): its
// mipmaps are averages of the numbers, unless the picture says what it is
// (PhImageTextureResource::compression).
inline constexpr PhMetaKey<std::string> PictureUse{"pictureUse"};
// Type-level. Read ahead when its project opens; false for what is heavy or
// wanted only on demand.
inline constexpr PhMetaKey<bool> Preload{"preload", true};

// Type-level. New offers the type even though it has files of its own, which
// otherwise come in by import.
inline constexpr PhMetaFlag Creatable{"creatable"};
// A newly created asset of this type is a real file of its own format (a .py
// for a script), not the usual sibling .res holding serialized properties.
// That is what lets an external editor open it, a file watcher see it change,
// and another script import it by name.
inline constexpr PhMetaFlag CreatesSourceFile{"createsSourceFile"};
// With CreatesSourceFile: names a static method `std::string (std::string
// variant)` that says what a new file of the type holds. Without it only a
// script's language writes one; anything else starts empty.
inline constexpr PhMetaKey<std::string> NewFile{"newFile"};
// On a property that names an asset: the asset type a new one is made of when
// the editor offers "New ..." among its choices. Made, named, chosen and opened
// in one step, so nothing has to be written in place to be started.
inline constexpr PhMetaKey<std::string> NewAsset{"newAsset"};

// On a resource type: "<component type> <property>", the 3D component that
// shows it and its property naming it. Dropped into a 3D scene, the resource
// becomes a node with that component showing it.
inline constexpr PhMetaKey<std::string> ShownBy{"shownBy"};
// Type-level, on an asset type that is not a scene: the kind of scene an asset
// of it opens in to be edited (a Graph in a GraphScene, which then reads and
// writes the asset's own file).
inline constexpr PhMetaKey<std::string> EditedIn{"editedIn"};
} // namespace PhMeta
