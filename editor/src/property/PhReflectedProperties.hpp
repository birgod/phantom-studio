#pragma once

#include <reflection/PhVariant.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <QString>
#include <QVariantList>
#include <functional>
#include <memory>
#include <optional>
#include <string>

class PhAssetServer;
class PhGraphNode;
class PhObject;
class PhResource;
class PhResourceServer;
class PhTypeInfo;
struct PhSceneObjectDirectoryEntry;

// The editor's reflection <-> QML seam. Every panel that shows reflected values
// -- the property panel, the settings window, the graph canvas -- goes through
// these, so a newly
// reflected type needs no UI code anywhere.

// Property rows for one instance, in the descriptor shape PropertyField.qml
// consumes:
//
//   {name, readonly, meta, typeName, typeLabel, value, (enumName/enumValues,
//    refTypeName/valueName, elementKind/resizable, options, expressions)}
//
// typeName picks the editor; typeLabel names the reflected type for the row's
// tooltip (an enum's own name, a reference's target type, List<T>).
//
// object is a raw pointer to an instance of typeInfo's type. It is not a
// PhObject: settings sections are reflected but deliberately have no object
// identity.
//
// Without options the dropdowns' choices are not asked for
// (PhMeta::OptionsMethod), which may look for devices or ask a server.
QVariantList phReflectedPropertiesFor(void *object, PhTypeInfo *typeInfo,
                                      bool withOptions = true);

// The same rows from the readonly directory published by a scene runtime.
// Kept as a separate overload so tests and non-QML consumers can verify that
// threaded and live inspection make the same visibility decisions.
QVariantList phReflectedPropertiesFor(const PhSceneObjectDirectoryEntry &entry);
// The rows `typeInfo` itself declares, read from `entry` (a base of the
// entry's type: the rows a node's kind declares for a scripted subclass).
QVariantList phReflectedPropertiesFor(const PhSceneObjectDirectoryEntry &entry,
                                      PhTypeInfo *typeInfo);

// A graph node's rows: its own class, then each node class it derives from,
// down to GraphNode, whose position, width and execution policy the canvas
// draws its own way. The node body and the property panel both show these, so
// a row cannot be on one and missing from the other.
QVariantList phGraphNodeProperties(PhGraphNode *node);

// What is on a pin, for people: numbers short, a list or an object as JSON, a
// picture by its size.
QString phPortValueText(const PhVariant &value);

// A resource's rows: each class it derives from, down from Resource, then its
// own. A property moved to a base stays on the panel.
QVariantList phResourceProperties(PhResource *resource);

// What a reference picker offers for a type: for one of a scene's objects,
// those of it in the open scenes; otherwise the opened resources and project
// assets.
QVariantList phRefCandidates(const QString &typeName,
                             PhResourceServer *rs = nullptr,
                             PhAssetServer *as = nullptr);

// A picked id or a dropped asset as a resource, opening the asset on demand.
// GUI thread: opening an asset is not safe from a runtime.
std::shared_ptr<PhResource>
phResolveResourceById(const QString &objectId, PhResourceServer *rs = nullptr,
                      PhAssetServer *as = nullptr);
std::shared_ptr<PhResource> phResolveAssetResource(const QString &assetPath);

// The edits a row commits, built on the thread that owns `object` from what
// the GUI thread resolved. Properties resolve through the bases, as the
// command applying the edit does. nullopt when the row cannot take the value.
std::optional<PhScenePropertyEdit>
phMakeValueEdit(PhObject *object, std::string propName, const QVariant &value);
// A reference from a picked id: an object reference stores the id, a resource
// reference the resolved resource (null with an empty id clears it).
std::optional<PhScenePropertyEdit>
phMakeRefEdit(PhObject *object, std::string propName, const std::string &id,
              std::shared_ptr<PhResource> resource);
// An asset just made for the row (PhMeta::NewAsset): referred to, or named by
// its id where the row keeps ids.
std::optional<PhScenePropertyEdit>
phMakeNewAssetEdit(PhObject *object, std::string propName,
                   const std::string &id, std::shared_ptr<PhResource> resource);
std::optional<PhScenePropertyEdit>
phMakeRefListElementEdit(PhObject *object, std::string propName, int index,
                         const std::string &id,
                         std::shared_ptr<PhResource> resource);
// One row of a container written from a value QML edited, as the container's
// new value (a settings section stores it directly).
//
// A row that is an object of its own is given one of its properties at a time:
// {member, value}, or for a reference {member, ref: id} or {member, asset:
// path}, with what that is as `referred`.
std::optional<PhVariant> phListElementFromQml(
    void *object, PhTypeInfo *type, const std::string &propName, int index,
    const QVariant &value, const std::shared_ptr<PhResource> &referred = {});
std::optional<PhScenePropertyEdit>
phMakeListValueEdit(PhObject *object, std::string propName, int index,
                    const QVariant &value,
                    const std::shared_ptr<PhResource> &referred = {});
// What such an edit refers to, opened if need be; null for any other value.
// GUI thread, as phResolveResourceById is.
std::shared_ptr<PhResource> phReferredByRowEdit(const QVariant &value);

// QML hands values across as a QJSValue wrapped in a QVariant, which must be
// resolved on the GUI thread before it travels anywhere.
QVariant phPlainQmlValue(const QVariant &value);

// Convert an edited QML value to a PhVariant of the same shape as `current`.
// A number, or one channel of a vector, may be a relative edit (below).
bool phVariantFromQVariant(const PhVariant &current, const QVariant &value,
                           PhVariant &outValue);

// A numeric field's "+=10": how to change a number rather than what it
// becomes, as {"relative": "+", "by": 10, "min": 0, "max": 1} (min/max
// optional). Each selected object applies it to its own value, which is how
// one edit reaches a selection whose values differ. nullopt for a plain value.
std::optional<std::function<double(double)>>
phRelativeChange(const QVariant &value);

// "MeshRendererComponent3d" -> "Mesh Renderer".
QString phDisplayTypeName(const QString &typeName);

// "frameRate" -> "Frame Rate", "_vec" -> "Vec": what PhNaming.humanize is to a
// panel's QML, for the menus made here.
QString phHumanizeName(const QString &name);

// A type name without the C++ "Ph" prefix, by the engine's own rule
// (PhTypeTraits::reflectedName): "PhNode3d" -> "Node3d", while
// "PhysicsMaterialResource" keeps its "Ph". Stripping any leading "Ph" showed
// a physics material as "ysics Material".
QString phReflectedTypeName(const QString &typeName);
