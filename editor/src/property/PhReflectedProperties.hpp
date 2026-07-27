#pragma once

#include <PhVariant.hpp>
#include <QString>
#include <QVariantList>

class PhTypeInfo;

// The editor's reflection <-> QML seam. Every panel that shows reflected values
// -- the property panel, the settings window -- goes through these, so a newly
// reflected type needs no UI code anywhere.

// Property rows for one instance, in the descriptor shape PropertyField.qml
// consumes:
//
//   {name, readonly, meta, typeName, value, (enumName/enumValues,
//    refTypeName/valueName, elementKind/resizable, options)}
//
// object is a raw pointer to an instance of typeInfo's type. It is not a
// PhObject: settings sections are reflected but deliberately have no object
// identity.
QVariantList phReflectedPropertiesFor(void *object, PhTypeInfo *typeInfo);

// QML hands values across as a QJSValue wrapped in a QVariant, which must be
// resolved on the GUI thread before it travels anywhere.
QVariant phPlainQmlValue(const QVariant &value);

// Convert an edited QML value to a PhVariant of the same shape as `current`.
bool phVariantFromQVariant(const PhVariant &current, const QVariant &value,
                           PhVariant &outValue);

// "PhMeshRendererComponent3d" -> "Mesh Renderer".
QString phDisplayTypeName(const QString &typeName);
