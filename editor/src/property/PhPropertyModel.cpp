#include "property/PhPropertyModel.hpp"

#include "PhEditor.hpp"
#include "asset/PhAssetAction.hpp"
#include "asset/PhNewAsset.hpp"
#include "command/PhReflectedCommand.hpp"
#include "common/PhDragItem.hpp"
#include "common/PhLiveImageProvider.hpp"
#include "common/PhLiveTexture.hpp"
#include "graph/PhGraphHoles.hpp"
#include "graph/PhGraphRunView.hpp"
#include "property/PhPropertyEdits.hpp"
#include "property/PhReflectedProperties.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "resource/procedure/PhProcedureResource.hpp"
#include "scene/PhSceneObjectDirectory.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "script/PhScriptCreate.hpp"
#include "settings/PhEditorUiState.hpp"
#include "text/PhTextStyles.hpp"
#include "text/PhTextStylesDialog.hpp"
#include <PhEngine.hpp>
#include <animation/PhAnimationChannel.hpp>
#include <asset/PhAsset.hpp>
#include <asset/PhAssetMeta.hpp>
#include <asset/PhAssetServer.hpp>
#include <asset/PhAssetTypeDesc.hpp>
#include <asset/PhFontAssets.hpp>
#include <asset/preview/PhPreviewServer.hpp>
#include <audio/PhAudioPlayer.hpp>
#include <audio/dsp/PhAudioFilter.hpp>
#include <codec/PhCodecMeta.hpp>
#include <codec/PhCodecs.hpp>
#include <command/PhCommandServer.hpp>
#include <command/PhReflectedCommand.hpp>
#include <command/component/PhAddComponentCommand.hpp>
#include <command/component/PhComponentValuesCommand.hpp>
#include <command/component/PhMoveComponentCommand.hpp>
#include <command/component/PhRemoveComponentCommand.hpp>
#include <command/graph/PhPropertyPinCommand.hpp>
#include <command/property/PhFontSetEdits.hpp>
#include <command/property/PhSetExpressionCommand.hpp>
#include <core/PhColor.hpp>
#include <core/PhDateTime.hpp>
#include <core/PhDiagnostic.hpp>
#include <core/PhGradient.hpp>
#include <core/PhImage.hpp>
#include <core/PhLog.hpp>
#include <core/PhObject.hpp>
#include <core/PhObjectMeta.hpp>
#include <core/PhObjectRegistry.hpp>
#include <expression/PhExpressionNames.hpp>
#include <expression/PhObjectExpressions.hpp>
#include <graph/PhChannels.hpp>
#include <graph/PhContainerNode.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphInterfaceNode.hpp>
#include <graph/PhGraphNode.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhGraphValue.hpp>
#include <graph/nodes/graph/PhGraphPartNode.hpp>
#include <graph/nodes/variables/PhSetVariableNode.hpp>
#include <graph/run/PhGraphDefinition.hpp>
#include <graph/run/PhGraphLibrary.hpp>
#include <graph/run/PhGraphRunServer.hpp>
#include <math/PhMath.hpp>
#include <math/PhMatrix.hpp>
#include <math/PhQuaternion.hpp>
#include <math/PhTransform.hpp>
#include <math/PhVector.hpp>
#include <media/PhMediaDecoder.hpp>
#include <media/PhMediaPlayback.hpp>
#include <ml/PhTensor.hpp>
#include <network/PhJsonRpcPeer.hpp>
#include <network/PhReflectionRpc.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhPluginServer.hpp>
#include <reflection/PhContainerInfo.hpp>
#include <reflection/PhEnumInfo.hpp>
#include <reflection/PhMeta.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <reflection/PhTypeTraits.hpp>
#include <reflection/PhVariant.hpp>
#include <render/PhGpuPoints.hpp>
#include <resource/3d/PhMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/PhResource.hpp>
#include <resource/PhResourceContainer.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <resource/audio/PhAudioClipResource.hpp>
#include <resource/control/PhControlPanelResource.hpp>
#include <resource/control/PhSnapshotsResource.hpp>
#include <resource/control/PhTableResource.hpp>
#include <resource/control/PhVariablesPresetResource.hpp>
#include <resource/control/PhVariablesResource.hpp>
#include <resource/device/PhControlDeviceResource.hpp>
#include <resource/graph/PhGeometryGraphResource.hpp>
#include <resource/graph/PhParticleGraphResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <resource/script/PhScriptResource.hpp>
#include <resource/texture/PhPaintMaskResource.hpp>
#include <resource/texture/PhTextureResource.hpp>
#include <scene/3d/PhMaterial3dPreview.hpp>
#include <scene/3d/PhScene3dPreview.hpp>
#include <scene/PhAbsentComponent.hpp>
#include <scene/PhComponent.hpp>
#include <scene/PhComponentCatalog.hpp>
#include <scene/PhComponentClipboard.hpp>
#include <scene/PhComponentRules.hpp>
#include <scene/PhDropServer.hpp>
#include <scene/PhObjectPreset.hpp>
#include <scene/PhPropertyClipboard.hpp>
#include <scene/PhScene.hpp>
#include <scene/PhSceneBoard.hpp>
#include <scene/PhSceneMeta.hpp>
#include <scene/PhSceneNode.hpp>
#include <scene/PhSceneObjectDirectory.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scene/graph/nodes/scene/PhCallMethodNode.hpp>
#include <scene/prefab/PhPrefabUse.hpp>
#include <scripting/PhScriptHost.hpp>
#include <scripting/PhScriptNaming.hpp>
#include <scripting/PhScriptType.hpp>
#include <scripting/PhScriptingServer.hpp>
#include <video/PhVideoFrame.hpp>

#include <QAction>
#include <QActionGroup>
#include <QClipboard>
#include <QCoreApplication>
#include <QCursor>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJSValue>
#include <QJsonDocument>
#include <QLocale>
#include <QMenu>
#include <QMetaObject>
#include <QPointer>
#include <QQmlEngine>
#include <QSet>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QVariantMap>
#include <QWidget>
#include <QtGlobal>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <map>
#include <numbers>
#include <optional>
#include <sstream>
#include <unordered_set>

// What the panel shows of a node.
struct PhNodeSnapshot {
  QString name;
  QString tag;
  bool isTagMixed = false; // the rest of the selection has another
  QString typeName;        // the node's reflected type
  bool active = false;
  bool locked = false;     // effective (self or ancestor)
  bool selfLocked = false; // this node's own lock flag
  bool transformLocked = false;
  bool ofModel = false; // its name is a model's file's
  QVariantList transformRows;
  QVariantList components;
  // Kept for plugins that are not loaded (absentComponentCard).
  QVariantList absentComponents;
};

namespace {
// What a row's name starts with when it is one member of a property that is an
// object by the names of a graph's inputs or outputs (PhMeta::Widget
// "parameters"): "member:<property>/<name>".
constexpr std::string_view kMemberRow = "member:";

// What a type says it is called (PhMeta::Label), as the New menu shows it.
std::optional<QString> typeLabel(const PhTypeInfo *type) {
  const std::string label = type ? type->meta(PhMeta::Label) : "";
  return label.empty() ? std::nullopt
                       : std::optional(QString::fromStdString(label));
}
std::string quoteScriptValueString(const std::string &value) {
  std::string result = "\"";
  for (char ch : value) {
    if (ch == '\\' || ch == '"')
      result.push_back('\\');
    result.push_back(ch);
  }
  result.push_back('"');
  return result;
}

std::string scriptValueDisplayText(const PhVariant &value, int depth = 0) {
  if (!value.isValid())
    return {};
  if (value.isNull())
    return "None";
  if (depth > 4)
    return "...";

  switch (value.valueType()) {
  case PhVariant::ValueType::BOOL:
    return value.toBool() ? "True" : "False";
  case PhVariant::ValueType::STRING:
    return quoteScriptValueString(value.toString());
  case PhVariant::ValueType::INT8:
  case PhVariant::ValueType::INT16:
  case PhVariant::ValueType::INT32:
  case PhVariant::ValueType::INT64:
  case PhVariant::ValueType::UINT8:
  case PhVariant::ValueType::UINT16:
  case PhVariant::ValueType::UINT32:
  case PhVariant::ValueType::UINT64:
  case PhVariant::ValueType::FLOAT:
  case PhVariant::ValueType::DOUBLE:
    return value.toString();
  default:
    break;
  }

  auto sequenceText = [&](const auto &values) {
    std::ostringstream stream;
    stream << "[";
    for (size_t i = 0; i < values.size(); ++i) {
      if (i > 0)
        stream << ", ";
      if constexpr (std::is_same_v<std::decay_t<decltype(values[i])>,
                                   PhVariant>) {
        stream << scriptValueDisplayText(values[i], depth + 1);
      } else {
        stream << scriptValueDisplayText(PhVariant(values[i]), depth + 1);
      }
    }
    stream << "]";
    return stream.str();
  };

  if (auto values = value.getAs<std::vector<PhVariant>>())
    return sequenceText(*values);
  if (auto values = value.getAs<std::vector<int>>())
    return sequenceText(*values);
  if (auto values = value.getAs<std::vector<double>>())
    return sequenceText(*values);
  if (auto values = value.getAs<std::vector<std::string>>())
    return sequenceText(*values);
  if (auto values = value.getAs<std::map<std::string, PhVariant>>()) {
    std::ostringstream stream;
    stream << "{";
    bool first = true;
    for (const auto &[key, item] : *values) {
      if (!first)
        stream << ", ";
      first = false;
      stream << quoteScriptValueString(key) << ": "
             << scriptValueDisplayText(item, depth + 1);
    }
    stream << "}";
    return stream.str();
  }
  if (auto values = value.getAs<std::map<std::string, int>>()) {
    std::ostringstream stream;
    stream << "{";
    bool first = true;
    for (const auto &[key, item] : *values) {
      if (!first)
        stream << ", ";
      first = false;
      stream << quoteScriptValueString(key) << ": " << item;
    }
    stream << "}";
    return stream.str();
  }

  return value.toString();
}

struct ObjectSnapshot {
  QString name;
  QString typeName = QString("Object");
  QString error;           // why it is not working, if it is not
  bool locked = false;     // effective
  bool selfLocked = false; // own flag
  QVariantList properties;
  QVariantList inputs;  // graph-node input ports (name/dataType/value)
  QVariantList outputs; // graph-node output ports (name/dataType/value)
};

struct SceneSnapshot {
  QString name;     // the scene's own (its asset's file name)
  QString typeName; // "Scene3d": the header's icon, tint and type label
  bool running = false;
  bool paused = false;
  bool plays = true;
  QVariantList properties;
};

// The rows of a node and its components, by "node:<row name>" and "<component
// index>:<row name>".
QVariantMap rowsByKey(const QVariantList &transformRows,
                      const QVariantList &components) {
  QVariantMap rows;
  const auto add = [&](const QString &prefix, const QVariantList &list) {
    for (const QVariant &row : list)
      rows.insert(prefix + row.toMap().value("name").toString(), row);
  };
  add("node:", transformRows);
  for (const QVariant &component : components) {
    const QVariantMap card = component.toMap();
    add(card.value("index").toString() + ':',
        card.value("properties").toList());
  }
  return rows;
}

QStringList namesOfRows(const QVariantList &rows) {
  QStringList names;
  for (const QVariant &row : rows)
    names.append(row.toMap().value("name").toString());
  return names;
}

// The cards without what their rows hold.
QVariantList cardsWithNames(const QVariantList &components) {
  QVariantList cards;
  for (const QVariant &component : components) {
    QVariantMap card = component.toMap();
    card["properties"] = namesOfRows(card.value("properties").toList());
    cards.append(card);
  }
  return cards;
}

QVariant phVariantToQVariant(const PhVariant &v);
QVariantList phReflectedProperties(PhObject *object);
PhNodeSnapshot buildNodeSnapshot(PhSceneNode *node);
std::optional<PhNodeSnapshot>
buildNodeSnapshot(const PhSceneObjectDirectory &directory,
                  const std::string &nodeId);
ObjectSnapshot buildObjectSnapshot(PhObject *object);
QVariantMap buildObjectPortValues(PhObject *object);
SceneSnapshot buildSceneSnapshot(PhScene *scene);
QVariantList buildComponentSnapshot(PhSceneNode *node);
QVariantList buildComponentSnapshot(const PhSceneObjectDirectory &directory,
                                    const std::string &nodeId);
PhPropertyInfo *phResolveAndConvert(PhObject *target, const std::string &name,
                                    const QVariant &value, PhVariant &out);

} // namespace

// QML hands scalar/object property values across as a QJSValue wrapped in a
// QVariant. QJSValue belongs to the QML/V4 engine and is not thread-safe: any
// later toMap()/toList() reenters V4, so doing it on a runtime worker thread
// races the engine and crashes. Resolve it to a plain QVariant here, on the
// calling (GUI) thread, before the value is shipped to the runtime.
QVariant phPlainQmlValue(const QVariant &value) {
  if (value.userType() == qMetaTypeId<QJSValue>())
    return value.value<QJSValue>().toVariant();
  return value;
}

// Convert a reflected type name into a human-friendly label, e.g.
// "MeshRendererComponent3d" -> "Mesh Renderer" and
// "ImageTextureResource" -> "Image Texture".
QString phReflectedTypeName(const QString &typeName) {
  return QString::fromStdString(
      PhTypeTraits::reflectedName(typeName.toStdString()));
}

QString phDisplayTypeName(const QString &typeName) {
  QString s = phReflectedTypeName(typeName);
  for (const QString &suffix :
       {QStringLiteral("Resource"), QStringLiteral("LayerComponent"),
        QStringLiteral("Component3d"), QStringLiteral("Component2d"),
        QStringLiteral("Component"), QStringLiteral("2d"),
        QStringLiteral("3d")}) {
    if (s.endsWith(suffix)) {
      s.chop(suffix.size());
      if (suffix == QStringLiteral("Resource"))
        continue;
      break;
    }
  }
  return s.isEmpty() ? typeName : phHumanizeName(s);
}

QString phHumanizeName(const QString &name) {
  QString s = name;
  while (s.size() > 1 && s.startsWith('_'))
    s.remove(0, 1);
  // Insert spaces at lower->upper and letter->digit boundaries.
  QString out;
  for (int i = 0; i < s.size(); ++i) {
    const QChar c = s[i];
    if (i > 0) {
      const QChar p = s[i - 1];
      const bool boundary =
          (p.isLower() && c.isUpper()) || (p.isLetter() && c.isDigit());
      if (boundary)
        out += ' ';
    }
    out += c;
  }
  if (!out.isEmpty())
    out[0] = out[0].toUpper();
  return out;
}

namespace {

// Strip the engine's "Ph" prefix for display, e.g. "PhLayer" -> "Layer".
QString phStripTypePrefix(const QString &typeName) {
  return phReflectedTypeName(typeName);
}

PhObject *findSceneObjectById(PhScene &scene, const std::string &id) {
  return scene.findObjectById(id);
}

template <class NodeT>
NodeT *findSceneNodeById(PhScene &scene, const std::string &id) {
  return dynamic_cast<NodeT *>(findSceneObjectById(scene, id));
}

// Whether two row values read the same: numbers within float noise.
bool sameValue(const QVariant &a, const QVariant &b) {
  const auto numeric = [](const QVariant &v) {
    const int t = v.typeId();
    return t == QMetaType::Double || t == QMetaType::Float ||
           t == QMetaType::Int || t == QMetaType::LongLong ||
           t == QMetaType::UInt || t == QMetaType::ULongLong;
  };
  if (numeric(a) && numeric(b)) {
    const double x = a.toDouble();
    const double y = b.toDouble();
    return std::abs(x - y) <= 1e-5 * std::max(1.0, std::abs(x));
  }
  return a == b;
}

// Marks each of `rows` whose value differs from the row of the same name in
// any of `others` ("mixed": true). Rows another one lacks are left as they are.
// A vector's row also says which of its channels differ ("mixedChannels":
// {"y": true}), so a field shows the rest as they are.
void markMixedRows(QVariantList &rows,
                   const std::vector<QVariantList> &others) {
  for (QVariant &r : rows) {
    QVariantMap row = r.toMap();
    const QString name = row.value("name").toString();
    const QVariant value = row.value("value");
    QVariantMap channels;
    bool differs = false;
    for (const auto &list : others)
      for (const QVariant &o : list) {
        const QVariantMap other = o.toMap();
        if (other.value("name").toString() != name)
          continue;
        const QVariant theirs = other.value("value");
        if (sameValue(theirs, value))
          break;
        differs = true;
        if (value.typeId() == QMetaType::QVariantMap &&
            theirs.typeId() == QMetaType::QVariantMap) {
          const QVariantMap mine = value.toMap();
          const QVariantMap their = theirs.toMap();
          for (auto it = mine.begin(); it != mine.end(); ++it)
            if (!sameValue(it.value(), their.value(it.key())))
              channels[it.key()] = true;
        }
        break;
      }
    if (differs) {
      row["mixed"] = true;
      if (!channels.isEmpty())
        row["mixedChannels"] = channels;
    }
    r = row;
  }
}

// Keeps the components every one of `others` also has -- the same type; edits
// reach each one's first of it (counterparts) -- and marks their rows that
// differ. Returns how many were left out.
int keepCommonComponents(QVariantList &components,
                         const std::vector<QVariantList> &others) {
  int leftOut = 0;
  QVariantList kept;
  for (const QVariant &c : components) {
    QVariantMap component = c.toMap();
    const QString type = component.value("typeName").toString();
    std::vector<QVariantList> rowsOfOthers;
    for (const auto &list : others) {
      for (const QVariant &o : list)
        if (o.toMap().value("typeName").toString() == type) {
          rowsOfOthers.push_back(o.toMap().value("properties").toList());
          break;
        }
    }
    if (rowsOfOthers.size() != others.size()) {
      ++leftOut;
      continue;
    }
    QVariantList rows = component.value("properties").toList();
    markMixedRows(rows, rowsOfOthers);
    component["properties"] = rows;
    kept.push_back(component);
  }
  components = std::move(kept);
  return leftOut;
}

// Keeps the rows of `snapshot` every other selected object has too, marking
// those whose values differ.
void markMixedObjectRows(
    ObjectSnapshot &snapshot, const std::vector<std::string> &others,
    const std::function<PhObject *(const std::string &)> &resolve) {
  if (others.empty())
    return;
  std::vector<QVariantList> rows;
  for (const auto &id : others)
    if (auto *object = resolve(id))
      rows.push_back(buildObjectSnapshot(object).properties);
  QVariantList kept;
  for (const QVariant &r : snapshot.properties) {
    const QString name = r.toMap().value("name").toString();
    const bool everywhere = std::ranges::all_of(rows, [&](const auto &list) {
      return std::ranges::any_of(list, [&](const QVariant &o) {
        return o.toMap().value("name").toString() == name;
      });
    });
    if (everywhere)
      kept.push_back(r);
  }
  markMixedRows(kept, rows);
  snapshot.properties = std::move(kept);
}

bool floatsDiffer(float a, float b) {
  return std::abs(a - b) > 1e-4f * std::max(1.0f, std::abs(a));
}

// What an edit of `target` -- the panel's node, or one of its components --
// reaches on the rest of the selection: each node itself, or that node's first
// component of the same type. Objects without the property `name` are left
// out (a selection of graph nodes may mix types).
std::vector<PhObject *> counterparts(PhScene &scene, PhObject *target,
                                     const std::vector<std::string> &others,
                                     const std::string &name) {
  std::vector<PhObject *> out;
  PhTypeInfo *type = target ? target->typeInfo() : nullptr;
  if (!type || others.empty())
    return out;
  auto sameTypeIn = [type](const auto &components) -> PhObject * {
    for (auto *component : components)
      if (component && component->typeInfo() == type)
        return component;
    return nullptr;
  };
  const bool component = dynamic_cast<PhComponent *>(target) != nullptr;
  for (const auto &id : others) {
    PhObject *object = findSceneObjectById(scene, id);
    if (component) {
      auto *node = dynamic_cast<PhSceneNode *>(object);
      object = node ? sameTypeIn(node->nodeComponents()) : nullptr;
    }
    if (!object || object == target)
      continue;
    void *instance = object;
    if (auto *objectType = object->typeInfo();
        objectType && objectType->resolveProperty(name, instance, &instance))
      out.push_back(object);
  }
  return out;
}

quintptr objectIdKey(const std::string &id) {
  if (id.empty())
    return 0;
  return static_cast<quintptr>(std::hash<std::string>{}(id));
}

// Wrap a native value into a PhVariant matching the reflection convention
// (class types are held by shared_ptr, basic types stored directly).
template <class T> PhVariant phWrap(const T &v) {
  if constexpr (std::is_class_v<T> && !std::is_same_v<T, std::string>)
    return PhVariant(std::make_shared<T>(v));
  else
    return PhVariant(v);
}

struct PreviewShapeEntry {
  PhMaterialPreviewShape shape;
  const char *name;
  const char *icon;
};

constexpr PreviewShapeEntry kPreviewShapes[] = {
    {PhMaterialPreviewShape::Sphere, "Sphere", "sphere"},
    {PhMaterialPreviewShape::Box, "Box", "cube"},
    {PhMaterialPreviewShape::Plane, "Plane", "square"},
    {PhMaterialPreviewShape::Cylinder, "Cylinder", "cylinder"},
    {PhMaterialPreviewShape::Torus, "Torus", "lifebuoy"},
    {PhMaterialPreviewShape::Capsule, "Capsule", "capsule"},
};

const PreviewShapeEntry *findPreviewShape(const QString &name) {
  for (const auto &entry : kPreviewShapes)
    if (name == QLatin1String(entry.name))
      return &entry;
  return nullptr;
}

} // namespace

PhPropertyModel::PhPropertyModel(QObject *parent)
    : QObject(parent), _textureFeed(new PhLiveTextureFeed(this)) {
  // The unified header binds to whatever is selected, so fan every per-kind
  // change signal into a single headerChanged.
  for (auto sig :
       {&PhPropertyModel::nodeChanged, &PhPropertyModel::objectChanged,
        &PhPropertyModel::resourceChanged, &PhPropertyModel::sceneChanged})
    connect(this, sig, this, &PhPropertyModel::headerChanged);

  // The preview footer follows whatever the header shows.
  connect(this, &PhPropertyModel::headerChanged, this,
          &PhPropertyModel::updatePreview);
  if (const auto *ui = phUiState()) {
    _previewExpanded = ui->propertyPreviewExpanded;
    if (const QString shape = QString::fromStdString(ui->materialPreviewShape);
        findPreviewShape(shape))
      _previewShape = shape;
    _labelRatio = ui->propertyLabelRatio;
    for (const auto &key : ui->collapsedPropertyCards)
      _collapsedCards.append(QString::fromStdString(key));
  }

  // Live port-value repaint for a selected graph node: re-reads dataflow
  // values on a timer and emits objectPortValuesChanged only on change, so the
  // Inputs/Outputs columns track the running scene without a panel rebuild.
  // Runs only while a graph node (with ports) is selected.
  _objectPortTimer = new QTimer(this);
  _objectPortTimer->setInterval(33);
  connect(_objectPortTimer, &QTimer::timeout, this,
          [this]() { refreshObjectPortValues(); });

  _liveRowTimer = new QTimer(this);
  _liveRowTimer->setInterval(100);
  connect(_liveRowTimer, &QTimer::timeout, this,
          [this]() { refreshLiveRows(); });
  // The first to hear it: the panel then finds no row of the node before.
  connect(this, &PhPropertyModel::nodeChanged, this,
          [this]() { restartLiveRows(); });
  connect(this, &PhPropertyModel::objectChanged, this,
          [this]() { restartLiveRows(); });
  // A plugin turned on gives a node back the components it kept for it, and a
  // graph its nodes (PhSceneServer), on the scene's thread and not as a
  // command: no history change says so.
  if (auto *plugins = PhEditor::engine().findSubsystem<PhPluginServer>()) {
    QPointer<PhPropertyModel> guard(this);
    _pluginsCallbackId =
        plugins->changed().connect([guard](const PhPluginsChangedEvent &event) {
          if (event.started.empty() || !guard)
            return;
          QMetaObject::invokeMethod(
              guard, &PhPropertyModel::refreshNodeAfterQueuedTasks,
              Qt::QueuedConnection);
          QMetaObject::invokeMethod(
              guard, &PhPropertyModel::refreshObjectAfterQueuedTasks,
              Qt::QueuedConnection);
        });
  }
}

PhPropertyModel::~PhPropertyModel() {
  if (_pluginsCallbackId)
    if (auto *plugins = PhEditor::engine().findSubsystem<PhPluginServer>())
      plugins->changed().disconnect(_pluginsCallbackId);
  finishEdit(false);
  clearResourcePropertyChangeConnection();
  resetInteractivePreview();
}

void PhPropertyModel::emitNodeChanged() {
  if (_editGestureActive)
    return;
  if (_madeShape.isEmpty() || nodeShape() != _madeShape) {
    emit nodeChanged();
    return;
  }
  // The same cards and rows, some with another value: only those are told.
  // Making the panel again would take the field away that is being clicked.
  showChangedRows(changedSinceMade(
      rowsByKey(_transformRowsSnapshot, _componentsSnapshot), _liveRows));
  // What was typed and not taken goes, too: that row is as it was before.
  ++_revision;
  emit revisionChanged();
}

QVariantList PhPropertyModel::nodeShape() const {
  if (_nodeId.empty())
    return {};
  return {QString::fromStdString(_sceneId),
          QString::fromStdString(_nodeId),
          _nodeNameSnapshot,
          _nodeTagSnapshot,
          _nodeTagMixedSnapshot,
          _nodeTypeNameSnapshot,
          _nodeActiveSnapshot,
          _nodeLockedSnapshot,
          _nodeSelfLockedSnapshot,
          _nodeTransformLockedSnapshot,
          _nodeOfModelSnapshot,
          QVariant(_absentComponentsSnapshot),
          namesOfRows(_transformRowsSnapshot),
          QVariant(cardsWithNames(_componentsSnapshot))};
}

QVariantMap PhPropertyModel::changedSinceMade(const QVariantMap &rows,
                                              const QVariantMap &live) const {
  QVariantMap changed;
  for (auto it = _madeRows.begin(); it != _madeRows.end(); ++it)
    if (const auto at = rows.find(it.key()); at != rows.end() &&
                                             !live.contains(it.key()) &&
                                             at.value() != it.value())
      changed.insert(it.key(), at.value());
  return changed;
}

void PhPropertyModel::restartLiveRows() {
  _madeShape = nodeShape();
  _madeRows = rowsByKey(_transformRowsSnapshot, _componentsSnapshot);
  if (_nodeId.empty() && _objectId.empty())
    _liveRowTimer->stop();
  else if (!_liveRowTimer->isActive())
    _liveRowTimer->start();
  readScenePlaying();
  // The rows themselves are as new as they get.
  if (!_liveRows.isEmpty()) {
    _liveRows.clear();
    emit liveRowsChanged();
  }
  showChangedRows({});
}

void PhPropertyModel::showChangedRows(QVariantMap rows) {
  const QVariantMap before = std::exchange(_changedRows, std::move(rows));
  for (auto it = before.begin(); it != before.end(); ++it)
    if (!_changedRows.contains(it.key()))
      emit rowChanged(it.key());
  const QVariantMap shown = _changedRows;
  for (auto it = shown.begin(); it != shown.end(); ++it)
    if (it.value() != before.value(it.key()))
      emit rowChanged(it.key());
}

QVariant PhPropertyModel::changedRow(const QString &key) const {
  return _changedRows.value(key);
}

bool PhPropertyModel::readScenePlaying() {
  const bool playing =
      PhEditor::engine().getSubsystem<PhSceneServer>().findSceneStateForId(
          _sceneId) == PhScene::SceneState::Running;
  if (std::exchange(_scenePlaying, playing) == playing)
    return false;
  emit scenePlayingChanged();
  return true;
}

void PhPropertyModel::refreshLiveRows() {
  // What it stopped with.
  if (readScenePlaying() && !_scenePlaying) {
    if (_nodeId.empty())
      refreshObjectSnapshot(true);
    else
      refreshFromLocalEdit();
  }
  auto runtime = runtimeForSceneId(_sceneId);
  const auto directory = runtime ? runtime->latestObjectDirectory() : nullptr;
  // What is linked follows the other end while nothing plays, too, and a
  // script may set anything.
  if (!directory || (!_scenePlaying && directory == _liveDirectory))
    return;
  _liveDirectory = directory;
  if (_nodeId.empty()) {
    followObject(*directory);
    return;
  }
  // Of several nodes a row shows what they have in common: too much to work out
  // all the time.
  if (_scenePlaying && !_selectionOthers.empty())
    return;
  auto now = buildNodeSnapshot(*directory, _nodeId);
  if (!now)
    return;
  mergeSelection(directory.get(), *now);
  if (!_selectionOthers.empty())
    now->absentComponents.clear();
  // Other rows, not other values: the panel is made again, as after a command.
  // Not while it plays, when that could go on and on.
  if (!_scenePlaying && !_editGestureActive && !hasShapeOf(*now)) {
    refreshFromLocalEdit();
    return;
  }
  QVariantMap live;
  // ⚠️ Not under the hand: what a drag has just set would jump back to what
  // was published a moment before.
  const auto show = [&](const QString &key, const QVariantMap &fields) {
    if (_editGestureActive && !fields.value("readonly").toBool()) {
      if (_liveRows.contains(key))
        live.insert(key, _liveRows.value(key));
      return;
    }
    if (_scenePlaying ||
        std::ranges::any_of(fields.value("expressions").toList(),
                            [](const QVariant &each) {
                              return each.toMap().value("link").toBool();
                            }))
      live.insert(key, fields);
  };
  const QVariantMap current = rowsByKey(now->transformRows, now->components);
  for (auto it = current.begin(); it != current.end(); ++it)
    // Of the transform, what an expression moves.
    if (const QVariantMap fields = it.value().toMap();
        fields.contains("expressions") ||
        (!it.key().startsWith("node:") &&
         (fields.value("readonly").toBool() || fields.contains("moves"))))
      show(it.key(), fields);
  // Whoever set them, what has another value than the panel was made with.
  if (!_editGestureActive)
    showChangedRows(changedSinceMade(current, live));
  if (live == _liveRows)
    return;
  _liveRows = std::move(live);
  emit liveRowsChanged();
}

bool PhPropertyModel::hasShapeOf(const PhNodeSnapshot &now) const {
  return now.name == _nodeNameSnapshot && now.tag == _nodeTagSnapshot &&
         now.isTagMixed == _nodeTagMixedSnapshot &&
         now.typeName == _nodeTypeNameSnapshot &&
         now.active == _nodeActiveSnapshot &&
         // What was just asked for is not in the directory at once.
         (_nodeLockPending || (now.locked == _nodeLockedSnapshot &&
                               now.selfLocked == _nodeSelfLockedSnapshot)) &&
         now.transformLocked == _nodeTransformLockedSnapshot &&
         now.ofModel == _nodeOfModelSnapshot &&
         now.absentComponents == _absentComponentsSnapshot &&
         namesOfRows(now.transformRows) ==
             namesOfRows(_transformRowsSnapshot) &&
         cardsWithNames(now.components) == cardsWithNames(_componentsSnapshot);
}

// A graph node's rows are read from the node itself, on the scene's thread:
// the directory only says when.
void PhPropertyModel::followObject(const PhSceneObjectDirectory &directory) {
  const auto *entry = directory.findObject(_objectId);
  if (_scenePlaying || _editGestureActive || !entry)
    return;
  QVariantMap values{{"id", QString::fromStdString(entry->id)},
                     {"name", QString::fromStdString(entry->name)},
                     {"error", QString::fromStdString(entry->error)},
                     {"locked", entry->locked},
                     {"lockedInHierarchy", entry->lockedInHierarchy}};
  for (const auto &[name, value] : entry->propertyValues)
    values.insert("value:" + QString::fromStdString(name),
                  phVariantToQVariant(value));
  const QVariantMap before = std::exchange(_followedObject, values);
  if (before.value("id") == values.value("id") && before != values)
    refreshObjectSnapshot(true);
}

QVariantMap PhPropertyModel::liveRows() const { return _liveRows; }

void PhPropertyModel::emitObjectChanged() {
  // Suppressed mid-gesture so a per-commit refresh (e.g. wheel scrubbing a
  // graph-node property) does not rebuild the field being edited. The final
  // endEdit() refresh re-syncs once _editGestureActive is cleared.
  if (!_editGestureActive)
    emit objectChanged();
}

void PhPropertyModel::emitResourceChanged() {
  // A reflected Resource row is also backed by a Repeater. Rebuilding it for
  // every live value tears down the focused field before the gesture can end.
  if (!_editGestureActive)
    emit resourceChanged();
}

void PhPropertyModel::emitSceneChanged() {
  // Same guard as emitObjectChanged: a per-commit refresh (e.g. wheel scrubbing
  // the scene fps) must not rebuild the field being edited mid-gesture.
  if (!_editGestureActive)
    emit sceneChanged();
}

void PhPropertyModel::emitRevisionChanged() {
  if (!_editGestureActive)
    emit revisionChanged();
}

void PhPropertyModel::beginEdit() {
  _editGestureActive = true;
  const std::string sceneId = sceneIdForCurrentEdit();
  if (!sceneId.empty()) {
    if (auto runtime = runtimeForSceneId(sceneId)) {
      _sceneEditSessionSceneId = sceneId;
      _sceneEditSessionId = reinterpret_cast<uintptr_t>(this);
      _sceneEditSessionActive = true;
      const bool threaded = runtime->isThreaded();
      runtime->beginPropertyEdit(_sceneEditSessionId);
      if (!threaded)
        runtime->flush();
      return;
    }
  }

  _editSession.begin();
}

void PhPropertyModel::endEdit() { finishEdit(true); }

void PhPropertyModel::finishEdit(bool refreshAfterCommit) {
  // Clear before any refresh below so the end-of-gesture rebuild is allowed
  // through (emitNodeChanged() et al. gate on this flag).
  _editGestureActive = false;
  if (_sceneEditSessionActive) {
    const std::string sceneId = _sceneEditSessionSceneId;
    const uint64_t sessionId = _sceneEditSessionId;
    _sceneEditSessionActive = false;
    _sceneEditSessionSceneId.clear();
    _sceneEditSessionId = 0;
    if (auto runtime = runtimeForSceneId(sceneId)) {
      QPointer<PhPropertyModel> guard(this);
      const bool threaded = runtime->isThreaded();
      runtime->endPropertyEdit(sessionId, _cs);
      if (refreshAfterCommit) {
        // The same wait every refresh that reads the published directory needs.
        // This one matters most: the refreshes during the gesture are
        // suppressed by _editGestureActive, so this is the only one that gets
        // to rebuild the rows, and reading a pre-publish directory here leaves
        // the panel a step behind until something else refreshes it.
        refreshAfterRuntimePropertyEdit(runtime,
                                        [this] { refreshSelection(); });
      } else if (!threaded) {
        runtime->flush();
      }
      return;
    }
  }

  const bool resourceEdit = _editSession.active() && _resource;
  if (_editSession.active())
    _editSession.end(_cs);
  if (refreshAfterCommit && resourceEdit && !_editSession.active()) {
    emitResourceChanged();
    emitRevisionChanged();
  }
}

void PhPropertyModel::applyResourceProperty(PhObject *target, std::string name,
                                            PhVariant value) {
  // The resource's users follow: the edit session says so (phPropertyEdited).
  _editSession.apply(_cs, target, std::move(name), std::move(value));
}

void PhPropertyModel::applySceneObjectProperty(
    const std::string &sceneId, const std::string &objectId, std::string name,
    PhVariant value, std::function<void()> refresh, bool toSelection) {
  if (objectId.empty() || !hasSceneId(sceneId))
    return;

  if (auto runtime = runtimeForSceneId(sceneId)) {
    postEdit(
        runtime, editSessionIdFor(sceneId),
        [objectId](PhScene &scene) {
          return findSceneObjectById(scene, objectId);
        },
        [propertyName = std::move(name), value = std::move(value)](
            PhObject *object) -> std::optional<PhScenePropertyEdit> {
          return PhScenePropertyEdit{PhRef<PhObject>(object), propertyName,
                                     value};
        },
        toSelection);
    refreshAfterRuntimePropertyEdit(runtime, std::move(refresh));
    return;
  }
}

uint64_t PhPropertyModel::editSessionIdFor(const std::string &sceneId) const {
  return _sceneEditSessionActive && _sceneEditSessionSceneId == sceneId
             ? _sceneEditSessionId
             : 0;
}

void PhPropertyModel::postEdit(const std::shared_ptr<PhSceneRuntime> &runtime,
                               uint64_t sessionId, EditTarget target,
                               EditMaker make, bool toSelection) {
  runtime->postPropertyEdits(
      sessionId,
      [target = std::move(target), make = std::move(make),
       others = toSelection ? _selectionOthers
                            : std::vector<std::string>{}](PhScene &scene) {
        std::vector<PhScenePropertyEdit> edits;
        PhObject *object = target(scene);
        auto edit = object ? make(object) : std::nullopt;
        if (!edit)
          return edits;
        edits.push_back(*edit);
        // Each made from its own value: a vector edit names one channel, and
        // the rest are each object's own.
        for (auto *other : counterparts(scene, object, others, edit->name))
          if (auto otherEdit = make(other))
            edits.push_back(std::move(*otherEdit));
        return edits;
      },
      _cs);
}

bool PhPropertyModel::hasSceneId(const std::string &sceneId) const {
  if (sceneId.empty())
    return false;
  auto &sceneServer = PhEditor::engine().getSubsystem<PhSceneServer>();
  return sceneServer.hasSceneId(sceneId);
}

template <class T>
T *PhPropertyModel::resolveSceneObjectById(const std::string &sceneId,
                                           const std::string &id) const {
  if (id.empty() || !hasSceneId(sceneId))
    return nullptr;

  auto runtime = runtimeForSceneId(sceneId);
  if (!runtime || runtime->isThreaded())
    return nullptr;

  T *result = nullptr;
  runtime->runTaskSync([&result, &id](PhScene &runtimeScene) {
    result = findSceneNodeById<T>(runtimeScene, id);
  });
  return result;
}

PhSceneNode *PhPropertyModel::resolveNodeById(const std::string &sceneId,
                                              const std::string &nodeId) const {
  return resolveSceneObjectById<PhSceneNode>(sceneId, nodeId);
}

PhObject *
PhPropertyModel::resolveObjectById(const std::string &sceneId,
                                   const std::string &objectId) const {
  return resolveSceneObjectById<PhObject>(sceneId, objectId);
}

std::string PhPropertyModel::sceneIdForCurrentEdit() const {
  if (!_nodeId.empty())
    return hasSceneId(_sceneId) ? _sceneId : std::string{};
  if (!_objectId.empty())
    return hasSceneId(_sceneId) ? _sceneId : std::string{};
  if (!_sceneId.empty())
    return hasSceneId(_sceneId) ? _sceneId : std::string{};
  return {};
}

std::shared_ptr<PhSceneRuntime>
PhPropertyModel::runtimeForSceneId(const std::string &sceneId) const {
  auto &sceneServer = PhEditor::engine().getSubsystem<PhSceneServer>();
  return sceneServer.findRuntimeForSceneId(sceneId);
}

void PhPropertyModel::postSceneMutationTask(const std::string &sceneId,
                                            std::function<void(PhScene &)> task,
                                            std::function<void()> refresh) {
  if (!hasSceneId(sceneId) || !task)
    return;

  if (auto runtime = runtimeForSceneId(sceneId)) {
    QPointer<PhPropertyModel> guard(this);
    if (runtime->isThreaded()) {
      // Completion, not the task body: the refresh rebuilds from the published
      // object directory, and the step publishes after its tasks have run.
      // Queuing from inside the task reads the directory from the step before
      // the mutation -- an added component would not be in it.
      runtime->postTask(std::move(task), [guard, refresh]() {
        if (!guard || !refresh)
          return;
        QMetaObject::invokeMethod(
            guard,
            [guard, refresh]() {
              if (guard)
                refresh();
            },
            Qt::QueuedConnection);
      });
      return;
    }

    runtime->postTask(std::move(task));
    runtime->flush();
    if (refresh)
      refresh();
    return;
  }
}

void PhPropertyModel::refreshAfterRuntimePropertyEdit(
    const std::shared_ptr<PhSceneRuntime> &runtime,
    std::function<void()> nonThreadedRefresh) {
  if (!runtime)
    return;
  if (runtime->isThreaded()) {
    QPointer<PhPropertyModel> guard(this);
    // The component inspector reads the runtime's readonly object directory.
    // Refresh only after the step has published the property edit; queuing the
    // GUI callback from inside an ordinary task lets it race the publish and
    // occasionally restores the old dropdown value.
    runtime->postTask([](PhScene &) {},
                      [guard]() {
                        if (guard)
                          QMetaObject::invokeMethod(
                              guard,
                              [guard]() {
                                if (guard)
                                  guard->refreshSelection();
                              },
                              Qt::QueuedConnection);
                      });
    return;
  }

  runtime->flush();
  if (nonThreadedRefresh)
    nonThreadedRefresh();
}

void PhPropertyModel::setAssetServer(PhAssetServer *as) { _as = as; }
void PhPropertyModel::setResourceServer(PhResourceServer *rs) { _rs = rs; }
void PhPropertyModel::setCommandServer(PhCommandServer *cs) {
  if (_cs && _historyCallbackId)
    _cs->historyChanged().disconnect(_historyCallbackId);

  _cs = cs;
  _historyCallbackId = 0;

  if (_cs) {
    QPointer<PhPropertyModel> guard(this);
    _historyCallbackId =
        _cs->historyChanged().connect([guard](const PhHistoryChangedEvent &) {
          if (guard)
            QMetaObject::invokeMethod(
                guard,
                [guard]() {
                  if (!guard)
                    return;
                  guard->refreshFromHistory();
                  // A command executed on this thread (not by a runtime task)
                  // is undone here too and returns before the runtime has
                  // stepped, so the directory just read may still hold the
                  // value from before it -- the same as what the panel shows,
                  // which then never changes. Read again once the runtime has
                  // published the step after the command.
                  auto runtime = guard->runtimeForSceneId(guard->_sceneId);
                  if (!runtime || !runtime->isThreaded())
                    return;
                  runtime->postTask([](PhScene &) {},
                                    [guard]() {
                                      QMetaObject::invokeMethod(
                                          guard,
                                          [guard]() {
                                            if (guard)
                                              guard->refreshFromHistory();
                                          },
                                          Qt::QueuedConnection);
                                    });
                },
                Qt::QueuedConnection);
        });
  }
}

void PhPropertyModel::refreshFromHistory() {
  // A command landed (e.g. a value edited on the graph canvas, or undo/redo):
  // refresh the selection so its properties mirror the change. Suppressed
  // mid-gesture — a rebuild would tear down the field being edited.
  if (_editGestureActive)
    return;
  if (!_objectId.empty())
    refreshObjectSnapshot(true);
  if (!_nodeId.empty())
    refreshSelection();
  // Scene-level properties (e.g. frame rate) edited via undo/redo must re-sync
  // too, so their fields mirror the restored value.
  if (!_sceneId.empty())
    refreshSceneSnapshot(true);
}

void PhPropertyModel::setHiddenComponentCount(int hidden) {
  if (hidden == _hiddenComponentCount)
    return;
  _hiddenComponentCount = hidden;
  emit mixedChanged();
}

int PhPropertyModel::mergeSelection(const PhSceneObjectDirectory *directory,
                                    PhNodeSnapshot &snapshot) const {
  std::vector<QVariantList> transforms;
  std::vector<QVariantList> components;
  for (const auto &id : _selectionOthers) {
    std::optional<PhNodeSnapshot> other;
    if (directory)
      other = buildNodeSnapshot(*directory, id);
    else if (auto *node = resolveNodeById(_sceneId, id))
      other = buildNodeSnapshot(node);
    if (!other)
      continue;
    snapshot.isTagMixed |= other->tag != snapshot.tag;
    transforms.push_back(std::move(other->transformRows));
    components.push_back(std::move(other->components));
  }
  markMixedRows(snapshot.transformRows, transforms);
  return components.empty()
             ? 0
             : keepCommonComponents(snapshot.components, components);
}

void PhPropertyModel::refreshNodeSnapshot(bool emitChanged) {
  if (_nodeId.empty()) {
    _nodeNameSnapshot.clear();
    _nodeTagSnapshot.clear();
    _nodeTagMixedSnapshot = false;
    _nodeTypeNameSnapshot.clear();
    _nodeActiveSnapshot = false;
    _nodeLockedSnapshot = false;
    _nodeSelfLockedSnapshot = false;
    _nodeTransformLockedSnapshot = false;
    _nodeOfModelSnapshot = false;
    _transformRowsSnapshot.clear();
    _componentsSnapshot.clear();
    _absentComponentsSnapshot.clear();
    if (emitChanged)
      emitNodeChanged();
    return;
  }

  const std::string nodeId = _nodeId;
  auto apply = [this](PhNodeSnapshot snapshot) {
    _nodeNameSnapshot = std::move(snapshot.name);
    _nodeTagSnapshot = std::move(snapshot.tag);
    _nodeTagMixedSnapshot = snapshot.isTagMixed;
    _nodeTypeNameSnapshot = std::move(snapshot.typeName);
    _nodeActiveSnapshot = snapshot.active;
    // Keep the optimistic lock value until the directory catches up, so a
    // lagging snapshot can't revert a just-applied toggle.
    if (_nodeLockPending) {
      if (snapshot.locked == *_nodeLockPending)
        _nodeLockPending.reset();
      else
        snapshot.locked = *_nodeLockPending;
    }
    _nodeLockedSnapshot = snapshot.locked;
    _nodeSelfLockedSnapshot = snapshot.selfLocked;
    _nodeTransformLockedSnapshot = snapshot.transformLocked;
    _nodeOfModelSnapshot = snapshot.ofModel;
    _transformRowsSnapshot = std::move(snapshot.transformRows);
    _componentsSnapshot = std::move(snapshot.components);
    // Of several nodes the panel shows what they share; these are one node's.
    _absentComponentsSnapshot = _selectionOthers.empty()
                                    ? std::move(snapshot.absentComponents)
                                    : QVariantList();
  };

  auto runtime = runtimeForSceneId(_sceneId);
  if (runtime) {
    // Primary source for both threaded and non-threaded runtimes: the published
    // object directory mirror.
    if (auto directory = runtime->latestObjectDirectory()) {
      if (auto snapshot = buildNodeSnapshot(*directory, nodeId)) {
        const int hidden = mergeSelection(directory.get(), *snapshot);
        apply(std::move(*snapshot));
        setHiddenComponentCount(hidden);
        if (emitChanged)
          emitNodeChanged();
        return;
      }
    }

    // Directory has not published this node yet. Threaded runtimes resolve the
    // node in a runtime task and refresh asynchronously.
    if (runtime->isThreaded()) {
      refreshNodeAfterQueuedTasks();
      return;
    }
  }

  // Non-threaded fallback: resolve synchronously inside a runtime task.
  PhNodeSnapshot snapshot =
      buildNodeSnapshot(resolveNodeById(_sceneId, nodeId));
  const int hidden = mergeSelection(nullptr, snapshot);
  apply(std::move(snapshot));
  setHiddenComponentCount(hidden);
  if (emitChanged)
    emitNodeChanged();
}

void PhPropertyModel::refreshNodeAfterQueuedTasks() {
  auto runtime = runtimeForSceneId(_sceneId);
  if (!runtime || _nodeId.empty())
    return;
  QPointer<PhPropertyModel> guard(this);
  runtime->postTask([guard, nodeId = _nodeId](PhScene &runtimeScene) {
    PhNodeSnapshot snapshot =
        buildNodeSnapshot(findSceneNodeById<PhSceneNode>(runtimeScene, nodeId));
    if (!guard)
      return;
    QMetaObject::invokeMethod(
        guard,
        [guard, nodeId, snapshot = std::move(snapshot)]() mutable {
          if (!guard || guard->_nodeId != nodeId)
            return;
          guard->_transformRowsSnapshot = std::move(snapshot.transformRows);
          guard->_componentsSnapshot = std::move(snapshot.components);
          guard->_absentComponentsSnapshot =
              guard->_selectionOthers.empty()
                  ? std::move(snapshot.absentComponents)
                  : QVariantList();
          guard->emitNodeChanged();
        },
        Qt::QueuedConnection);
  });
}

void PhPropertyModel::refreshObjectAfterQueuedTasks() {
  auto runtime = runtimeForSceneId(_sceneId);
  if (!runtime || _objectId.empty())
    return;
  QPointer<PhPropertyModel> guard(this);
  runtime->postTask([guard](PhScene &) {
    if (guard)
      QMetaObject::invokeMethod(
          guard,
          [guard] {
            if (guard)
              guard->refreshObjectSnapshot(true);
          },
          Qt::QueuedConnection);
  });
}

void PhPropertyModel::refreshObjectSnapshot(bool emitChanged) {
  if (_objectId.empty()) {
    _objectNameSnapshot.clear();
    _objectTypeNameSnapshot.clear();
    _objectLockedSnapshot = false;
    _objectSelfLockedSnapshot = false;
    _objectErrorSnapshot.clear();
    _objectPropertiesSnapshot.clear();
    _objectInputsSnapshot.clear();
    _objectOutputsSnapshot.clear();
    _objectPortValuesSnapshot.clear();
    _objectHasPorts = false;
    if (_objectPortTimer)
      _objectPortTimer->stop();
    if (emitChanged)
      emit objectChanged();
    return;
  }

  const std::string objectId = _objectId;
  const std::string sceneId = _sceneId;
  if (auto runtime = runtimeForSceneId(_sceneId);
      runtime && runtime->isThreaded()) {
    QPointer<PhPropertyModel> guard(this);
    runtime->postTask([guard, sceneId, objectId,
                       others = _selectionOthers](PhScene &runtimeScene) {
      ObjectSnapshot snapshot =
          buildObjectSnapshot(findSceneObjectById(runtimeScene, objectId));
      markMixedObjectRows(snapshot, others, [&](const std::string &id) {
        return findSceneObjectById(runtimeScene, id);
      });
      if (!guard)
        return;
      QMetaObject::invokeMethod(
          guard,
          [guard, sceneId, objectId, snapshot = std::move(snapshot)]() mutable {
            if (!guard || guard->_sceneId != sceneId ||
                guard->_objectId != objectId)
              return;
            guard->_objectNameSnapshot = std::move(snapshot.name);
            guard->_objectTypeNameSnapshot = std::move(snapshot.typeName);
            guard->_objectLockedSnapshot = snapshot.locked;
            guard->_objectSelfLockedSnapshot = snapshot.selfLocked;
            guard->_objectErrorSnapshot = std::move(snapshot.error);
            guard->_objectPropertiesSnapshot = std::move(snapshot.properties);
            guard->_objectInputsSnapshot = std::move(snapshot.inputs);
            guard->_objectOutputsSnapshot = std::move(snapshot.outputs);
            ++guard->_objectRevision;
            guard->syncObjectPortTimer();
            guard->emitObjectChanged();
          },
          Qt::QueuedConnection);
    });
    return;
  }

  ObjectSnapshot snapshot =
      buildObjectSnapshot(resolveObjectById(_sceneId, objectId));
  markMixedObjectRows(snapshot, _selectionOthers, [&](const std::string &id) {
    return resolveObjectById(_sceneId, id);
  });
  _objectNameSnapshot = std::move(snapshot.name);
  _objectTypeNameSnapshot = std::move(snapshot.typeName);
  _objectLockedSnapshot = snapshot.locked;
  _objectSelfLockedSnapshot = snapshot.selfLocked;
  _objectErrorSnapshot = std::move(snapshot.error);
  _objectPropertiesSnapshot = std::move(snapshot.properties);
  _objectInputsSnapshot = std::move(snapshot.inputs);
  _objectOutputsSnapshot = std::move(snapshot.outputs);
  ++_objectRevision;
  syncObjectPortTimer();
  if (emitChanged)
    emitObjectChanged();
}

void PhPropertyModel::syncObjectPortTimer() {
  _objectHasPorts =
      !_objectInputsSnapshot.isEmpty() || !_objectOutputsSnapshot.isEmpty();
  if (!_objectPortTimer)
    return;
  if (_objectHasPorts && !_objectPortTimer->isActive())
    _objectPortTimer->start();
  else if (!_objectHasPorts && _objectPortTimer->isActive())
    _objectPortTimer->stop();
}

void PhPropertyModel::refreshObjectPortValues() {
  if (_objectId.empty() || !_objectHasPorts)
    return;

  const std::string objectId = _objectId;
  const std::string sceneId = _sceneId;
  if (auto runtime = runtimeForSceneId(_sceneId);
      runtime && runtime->isThreaded()) {
    QPointer<PhPropertyModel> guard(this);
    runtime->postTask([guard, sceneId, objectId](PhScene &runtimeScene) {
      QVariantMap values =
          buildObjectPortValues(findSceneObjectById(runtimeScene, objectId));
      if (!guard)
        return;
      QMetaObject::invokeMethod(
          guard,
          [guard, sceneId, objectId, values = std::move(values)]() mutable {
            if (!guard || guard->_sceneId != sceneId ||
                guard->_objectId != objectId ||
                guard->_objectPortValuesSnapshot == values)
              return;
            guard->_objectPortValuesSnapshot = std::move(values);
            emit guard->objectPortValuesChanged();
          },
          Qt::QueuedConnection);
    });
    return;
  }

  QVariantMap values =
      buildObjectPortValues(resolveObjectById(_sceneId, objectId));
  if (_objectPortValuesSnapshot == values)
    return;
  _objectPortValuesSnapshot = std::move(values);
  emit objectPortValuesChanged();
}

void PhPropertyModel::refreshSceneSnapshot(bool emitChanged) {
  const std::string sceneId = _sceneId;
  if (!hasSceneId(sceneId)) {
    _sceneNameSnapshot.clear();
    _sceneTypeSnapshot.clear();
    _sceneRunningSnapshot = false;
    _scenePausedSnapshot = false;
    _scenePropertiesSnapshot.clear();
    if (emitChanged)
      emit sceneChanged();
    return;
  }

  if (auto runtime = runtimeForSceneId(sceneId)) {
    if (!runtime->isThreaded()) {
      SceneSnapshot snapshot;
      runtime->runTaskSync([&snapshot](PhScene &scene) {
        snapshot = buildSceneSnapshot(&scene);
      });
      _sceneNameSnapshot = std::move(snapshot.name);
      _sceneTypeSnapshot = std::move(snapshot.typeName);
      _sceneRunningSnapshot = snapshot.running;
      _scenePausedSnapshot = snapshot.paused;
      _scenePlaysSnapshot = snapshot.plays;
      _scenePropertiesSnapshot = std::move(snapshot.properties);
      if (emitChanged)
        emitSceneChanged();
      return;
    }

    QPointer<PhPropertyModel> guard(this);
    runtime->postTask([guard, sceneId](PhScene &runtimeScene) {
      SceneSnapshot snapshot = buildSceneSnapshot(&runtimeScene);
      if (!guard)
        return;
      QMetaObject::invokeMethod(
          guard,
          [guard, sceneId, snapshot = std::move(snapshot)]() mutable {
            if (!guard || guard->_sceneId != sceneId)
              return;
            guard->_sceneNameSnapshot = std::move(snapshot.name);
            guard->_sceneTypeSnapshot = std::move(snapshot.typeName);
            guard->_sceneRunningSnapshot = snapshot.running;
            guard->_scenePausedSnapshot = snapshot.paused;
            guard->_scenePlaysSnapshot = snapshot.plays;
            guard->_scenePropertiesSnapshot = std::move(snapshot.properties);
            guard->emitSceneChanged();
          },
          Qt::QueuedConnection);
    });
    return;
  }

  _sceneNameSnapshot.clear();
  _sceneTypeSnapshot.clear();
  _sceneRunningSnapshot = false;
  _scenePausedSnapshot = false;
  _scenePropertiesSnapshot.clear();
  if (emitChanged)
    emit sceneChanged();
}

void PhPropertyModel::setNodeId(const std::string &sceneId,
                                const std::string &nodeId) {
  const std::string nextSceneId =
      !nodeId.empty() && hasSceneId(sceneId) ? sceneId : std::string{};
  const std::string nextNodeId = !nextSceneId.empty() ? nodeId : std::string{};
  // Clearing an already-clear axis is a no-op: never stomp a sibling inspector
  // that a preceding setX() in the same selection update just set.
  if (_sceneId == nextSceneId && _nodeId == nextNodeId && !_resource &&
      _objectId.empty())
    return;
  finishEdit(false);
  clearResourcePropertyChangeConnection();
  const bool hadResource = _resource != nullptr;
  const bool hadScene = !_sceneId.empty();
  const bool hadObject = !_objectId.empty();
  _resource.reset();
  _nodeId = nextNodeId;
  _objectId.clear();
  _sceneId = nextSceneId;
  _nodeLockPending.reset();
  auto *node = resolveNodeById(nextSceneId, nextNodeId);
  _revision = node ? node->propertyRevision() : 0;
  _pendingRevision = _revision;
  _resourceRefreshPending = false;
  refreshNodeSnapshot(false);
  refreshObjectSnapshot(false);
  refreshSceneSnapshot(false);
  if (hadResource)
    emit resourceChanged();
  if (hadScene)
    emit sceneChanged();
  if (hadObject)
    emit objectChanged();
  emit nodeChanged();
  emit revisionChanged();
}

quintptr PhPropertyModel::nodeKey() const { return objectIdKey(_nodeId); }

void PhPropertyModel::clearResourcePropertyChangeConnection() {
  if (_resource && _resourcePropertyChangeConnectionId != 0) {
    _resource->propertyChanged().disconnect(
        _resourcePropertyChangeConnectionId);
  }
  _resourcePropertyChangeConnectionId = 0;
}

void PhPropertyModel::attachResourcePropertyChangeConnection() {
  if (!_resource) {
    return;
  }

  QPointer<PhPropertyModel> guard(this);
  PhResource *resource = _resource.get();
  _resourcePropertyChangeConnectionId = resource->propertyChanged().connect(
      [guard](const PhPropertyChangeEvent &event) {
        if (!guard) {
          return;
        }

        auto *changedObject = event.object;
        const auto revision = event.revision;
        QMetaObject::invokeMethod(
            guard,
            [guard, changedObject, revision]() {
              if (!guard || guard->_resource.get() != changedObject) {
                return;
              }
              guard->scheduleResourceRefresh(revision);
            },
            Qt::QueuedConnection);
      });
}

void PhPropertyModel::refreshFromNodeChange(uint64_t revision) {
  _pendingRevision = revision;
  if (revision <= _revision) {
    return;
  }
  _revision = revision;
  refreshNodeSnapshot(false);
  emitNodeChanged();
  emitRevisionChanged();
}

void PhPropertyModel::refreshFromLocalEdit() {
  auto *node = resolveNodeById(_sceneId, _nodeId);
  const uint64_t objectRevision = node ? node->propertyRevision() : 0;
  refreshFromNodeChange(std::max(_revision + 1, objectRevision));
}

void PhPropertyModel::refreshFromResourceChange(uint64_t revision) {
  _resourceRefreshPending = false;
  _pendingRevision = revision;
  if (revision <= _revision) {
    return;
  }
  _revision = revision;
  emitResourceChanged();
  emitRevisionChanged();
  followFades();
}

// A variable on its way somewhere says so as it sets out, and not again.
void PhPropertyModel::followFades() {
  const auto *variables =
      dynamic_cast<const PhVariablesResource *>(_resource.get());
  if (!variables || !variables->isFading() || _followingFades)
    return;
  _followingFades = true;
  QTimer::singleShot(100, this, [this] {
    _followingFades = false;
    emitResourceChanged();
    followFades();
  });
}

void PhPropertyModel::refreshFromResourceLocalEdit() {
  const uint64_t objectRevision = _resource ? _resource->propertyRevision() : 0;
  refreshFromResourceChange(std::max(_revision + 1, objectRevision));
}

void PhPropertyModel::scheduleResourceRefresh(uint64_t revision) {
  if (revision <= _revision)
    return;
  _pendingRevision = std::max(_pendingRevision, revision);
  if (_resourceRefreshPending) {
    return;
  }

  _resourceRefreshPending = true;
  QMetaObject::invokeMethod(
      this, [this]() { refreshFromResourceChange(_pendingRevision); },
      Qt::QueuedConnection);
}

void PhPropertyModel::setResource(std::shared_ptr<PhResource> resource) {
  setSelectionCount(0);
  if (_resource == resource &&
      (!resource || (_nodeId.empty() && _objectId.empty()))) {
    return;
  }

  finishEdit(false);
  clearResourcePropertyChangeConnection();
  const bool hadNode = !_nodeId.empty();
  const bool hadScene = !_sceneId.empty();
  const bool hadObject = !_objectId.empty();

  _nodeId.clear();
  _objectId.clear();
  _sceneId.clear();
  _resourceAssetPath.clear();
  _resource = std::move(resource);
  _scriptRunStatus.clear();
  _scriptRunOutput.clear();
  _scriptRunValue.clear();
  _scriptRunError.clear();
  _revision = _resource ? _resource->propertyRevision() : 0;
  _pendingRevision = _revision;
  _resourceRefreshPending = false;
  refreshNodeSnapshot(false);
  refreshObjectSnapshot(false);
  refreshSceneSnapshot(false);
  attachResourcePropertyChangeConnection();

  if (hadNode)
    emit nodeChanged();
  if (hadScene)
    emit sceneChanged();
  if (hadObject)
    emit objectChanged();
  emit resourceChanged();
  emit scriptRunResultChanged();
  emit revisionChanged();
}

void PhPropertyModel::setResourceFromAssetPath(const QString &assetPath) {
  auto &as = _as ? *_as : PhEditor::engine().getSubsystem<PhAssetServer>();
  auto &rs = _rs ? *_rs : PhEditor::engine().getSubsystem<PhResourceServer>();
  if (assetPath.isEmpty()) {
    if (_resource)
      setResource(nullptr);
    return;
  }
  setSelectionCount(0);

  const PhAsset *asset = as.findByPath(assetPath.toStdString());
  if (!asset || !asset->isValid()) {
    // "<path>#<localId>": a container subresource (mesh / material / texture
    // inside a 3D model). Resolve through the published global id.
    if (PhSubAsset::isSubAsset(assetPath.toStdString())) {
      if (auto sub = resolveAssetResource(assetPath)) {
        setResource(std::move(sub));
        _resourceAssetPath = assetPath;
        emit headerChanged();
        updatePreview();
        return;
      }
    }
    setResource(nullptr);
    return;
  }

  if (!rs.isCreated(asset->id))
    as.openAsset(assetPath.toStdString());

  setResource(rs.findById(asset->id));
  _resourceAssetPath =
      assetPath; // setResource() cleared it; restore for header
  emit headerChanged();
  updatePreview();
}

namespace {

constexpr int kPreviewSize = 512;
// For a shape that is worked out as it is first looked at.
constexpr std::chrono::milliseconds kShapeTimeout{500};
constexpr const char *kLivePreviewKey = "property/preview";

// Radians of orbit per pixel dragged.
constexpr float kOrbitSensitivity = 0.01f;

QString versionedFileUrl(const QString &filePath) {
  if (filePath.isEmpty())
    return {};
  return QUrl::fromLocalFile(filePath).toString() + "?v=" +
         QString::number(
             QFileInfo(filePath).lastModified().toMSecsSinceEpoch());
}

} // namespace

void PhPropertyModel::updatePreview() {
  QString kind, source, info;
  const QString assetPath =
      headerHasAssetPath() ? _resourceAssetPath : QString();
  // Interactive sessions never survive a selection change; reset up front so
  // no branch below can leave a stale orbit/video session running.
  if (assetPath != _previewAssetPath)
    resetInteractivePreview();
  auto &as = _as ? *_as : PhEditor::engine().getSubsystem<PhAssetServer>();
  auto &ts = PhEditor::engine().getSubsystem<PhPreviewServer>();
  const PhAsset *asset =
      (!assetPath.isEmpty()) ? as.findByPath(assetPath.toStdString()) : nullptr;
  // Container subresource: synthesize an asset keyed by the published global
  // id, backed by the owner's source file (drives cache freshness).
  PhAsset subAsset;
  const std::string assetRef = assetPath.toStdString();
  if (!asset && PhSubAsset::isSubAsset(assetRef) && _resource) {
    if (const PhAsset *owner = as.findByPath(PhSubAsset::ownerOf(assetRef))) {
      subAsset.id =
          PhSubAsset::makeId(owner->id, PhSubAsset::localOf(assetRef));
      auto *typeInfo = _resource->typeInfo();
      subAsset.typeName = typeInfo ? typeInfo->name() : std::string{};
      subAsset.mode = owner->mode;
      subAsset.source = owner->source;
      asset = &subAsset;
    }
  }
  if (asset) {
    // The preview server owns surface resolution: the bound provider first,
    // then the type's declared metadata. One answer for every consumer.
    kind = QString::fromStdString(ts.previewSurfaceFor(*asset));
    const QFileInfo sourceInfo(
        QString::fromStdString(PhAssetServer::resolveSource(*asset)));
    if (sourceInfo.isFile())
      info = sourceInfo.fileName() + QStringLiteral("  •  ") +
             QLocale().formattedDataSize(sourceInfo.size());
    // Live render of the inspected (possibly unsaved) material: this runs
    // again on every resource edit via headerChanged, so the ball follows the
    // sliders.
    if (kind == QStringLiteral("material") && renderMaterialPreview()) {
      _previewAssetPath = assetPath;
      _previewKind = kind;
      _previewInfo = info;
      emit previewChanged();
      return;
    }
    // A model with other variants than its picture has is shown as it is taken.
    const auto model =
        kind == QStringLiteral("scene3d")
            ? std::dynamic_pointer_cast<PhSceneContainer3dResource>(_resource)
            : nullptr;
    if (model && model->variants() != _previewVariants) {
      _orbitPreview.reset();
      _previewVariants = model->variants();
      _previewAssetPath = assetPath;
      _previewKind = kind;
      _previewInfo = info;
      if (orbitSession()) {
        publishOrbitFrame();
        return;
      }
    }
    // An emitter's follows its edits too: the moment on show, worked out again
    // as edited. A playing one takes the edit with its next step. And a solid.
    if ((kind == QStringLiteral("particles") && !_animationPlaying) ||
        kind == QStringLiteral("solid")) {
      _previewAssetPath = assetPath;
      _previewKind = kind;
      _previewInfo = info;
      if (PhScene3dPreview *session = orbitSession()) {
        _previewDuration = session->duration();
        session->setTime(_animationPosition);
        publishOrbitFrame();
        emit playbackChanged();
        return;
      }
    }
    if (kind == QStringLiteral("texture")) {
      // Live texture (video / webcam / render target): leased while
      // selected and polled for new frames; static thumbnails would only
      // ever show a stale first frame.
      if (auto texture =
              std::dynamic_pointer_cast<PhTextureResource>(_resource)) {
        if (_previewTexture.shared() != texture) {
          resetInteractivePreview();
          _previewTexture = PhLease(texture);
          _lastTextureFrame = nullptr;
          _textureFeed->setTexture(texture);
          if (!_textureTimer) {
            _textureTimer = new QTimer(this);
            _textureTimer->setInterval(33);
            connect(_textureTimer, &QTimer::timeout, this,
                    &PhPropertyModel::stepTexturePreview);
          }
          _textureTimer->start();
        }
        if (assetPath != _previewAssetPath || kind != _previewKind ||
            info != _previewInfo) {
          _previewAssetPath = assetPath;
          _previewKind = kind;
          _previewInfo = info;
          _previewSource.clear();
          emit previewChanged();
        }
        stepTexturePreview();
        return;
      }
    }
    if (kind == QStringLiteral("media")) {
      // Any media input or device with a picture, not a camera in particular:
      // holding it is what starts whatever it is, and the frames come back
      // through the same playback a Media Player uses.
      if (_resource && (!_previewMedia ||
                        _previewMedia->source().get() != _resource.get())) {
        auto playback = std::make_unique<PhMediaPlayback>();
        if (playback->setSource(_resource)) {
          resetInteractivePreview();
          _previewMedia = std::move(playback);
          _mediaThumbnailStored = false;
          _previewMedia->setActive(true);
          if (!_mediaTimer) {
            _mediaTimer = new QTimer(this);
            _mediaTimer->setInterval(33);
            connect(_mediaTimer, &QTimer::timeout, this,
                    &PhPropertyModel::stepMediaPreview);
          }
          _mediaTimer->start();
        }
      }
      if (_previewMedia) {
        if (assetPath != _previewAssetPath || kind != _previewKind ||
            info != _previewInfo) {
          _previewAssetPath = assetPath;
          _previewKind = kind;
          _previewInfo = info;
          _previewSource.clear();
          emit previewChanged();
        }
        stepMediaPreview();
        return;
      }
    }
    // A clip's length is known before anything plays it.
    if (kind == QStringLiteral("animation"))
      if (auto clip =
              std::dynamic_pointer_cast<PhAnimationClipResource>(_resource))
        _previewDuration = clip->duration();
    if (ts.supports(*asset)) {
      QPointer<PhPropertyModel> self(this);
      const std::string cached = ts.requestThumbnail(
          *asset, kPreviewSize, [self, assetPath](const std::string &file) {
            if (file.empty() || !self)
              return;
            const QString path = QString::fromStdString(file);
            QMetaObject::invokeMethod(
                self,
                [self, assetPath, path] {
                  if (!self || self->_previewAssetPath != assetPath ||
                      self->_orbitPreview || self->_videoPlaying)
                    return;
                  self->_previewSource = versionedFileUrl(path);
                  emit self->previewChanged();
                },
                Qt::QueuedConnection);
          });
      source = versionedFileUrl(QString::fromStdString(cached));
    } else {
      // Not previewable at all: hide the footer.
      kind.clear();
      info.clear();
    }
  }
  // A live session (orbit / playing video) owns the source for the same
  // selection; don't stomp it with the static thumbnail on header refreshes.
  if (assetPath == _previewAssetPath && (_orbitPreview || _videoPlaying))
    source = _previewSource;
  if (assetPath == _previewAssetPath && kind == _previewKind &&
      source == _previewSource && info == _previewInfo)
    return;
  _previewAssetPath = assetPath;
  _previewKind = kind;
  _previewSource = source;
  _previewInfo = info;
  emit previewChanged();
}

QObject *PhPropertyModel::previewTextureFeed() const { return _textureFeed; }

bool PhPropertyModel::renderMaterialPreview() {
  auto material = std::dynamic_pointer_cast<PhMaterial3dResource>(_resource);
  if (!material)
    return false;
  material->load();
  if (!_materialPreview)
    _materialPreview = std::make_unique<PhMaterial3dPreview>();
  if (const auto *entry = findPreviewShape(_previewShape))
    _materialPreview->setShape(entry->shape);
  auto frame = _materialPreview->render(material, kPreviewSize);
  if (!frame)
    return false;
  PhLiveImageProvider::publish(kLivePreviewKey, std::move(frame));
  _previewSource = PhLiveImageProvider::urlFor(kLivePreviewKey);
  return true;
}

QVariantList PhPropertyModel::previewShapes() const {
  QVariantList shapes;
  for (const auto &entry : kPreviewShapes)
    shapes.append(QVariantMap{{"name", QString::fromLatin1(entry.name)},
                              {"icon", QString::fromLatin1(entry.icon)}});
  return shapes;
}

void PhPropertyModel::renewPreview(const QString &assetPath) {
  if (!_previewAssetPath.isEmpty() &&
      QDir::fromNativeSeparators(_previewAssetPath) ==
          QDir::fromNativeSeparators(assetPath))
    updatePreview();
}

void PhPropertyModel::setPreviewShape(const QString &shape) {
  if (shape == _previewShape || !findPreviewShape(shape))
    return;
  _previewShape = shape;
  if (auto *ui = phUiState()) {
    ui->materialPreviewShape = shape.toStdString();
    phPersistUiState();
  }
  emit previewShapeChanged();
  if (_previewKind == QStringLiteral("material") && renderMaterialPreview())
    emit previewChanged();
}

void PhPropertyModel::resetInteractivePreview() {
  _orbitPreview.reset();
  _previewVariants.clear();
  // The next material starts from the home view too; the shape is the user's
  // and stays.
  if (_materialPreview)
    _materialPreview->resetView();
  _videoDecoder.reset();
  if (_videoTimer)
    _videoTimer->stop();
  _videoPlaying = false;
  _videoPosition = 0.0;
  if (_audioTimer)
    _audioTimer->stop();
  _audioPlayback.reset(); // stops + unregisters the voice
  _audioPlaying = false;
  _audioPosition = 0.0;
  if (_animationTimer)
    _animationTimer->stop();
  _animationPlaying = false;
  _animationPosition = 0.0;
  _previewDuration = 0.0;
  if (_previewTexture) {
    _textureFeed->setTexture(nullptr);
    _previewTexture.reset();
  }
  _lastTextureFrame = nullptr;
  if (_textureTimer)
    _textureTimer->stop();
  // Closes what it opened and lets go of the resource.
  _previewMedia.reset();
  _mediaThumbnailStored = false;
  if (_mediaTimer)
    _mediaTimer->stop();
  PhLiveImageProvider::unpublish(kLivePreviewKey);
}

void PhPropertyModel::stepTexturePreview() {
  if (!_previewTexture)
    return;
  // Owners normally pump streaming textures once per frame; with no scene
  // displaying this texture the preview is the owner (idempotent when a scene
  // also updates it).
  _previewTexture->update();
  // Drawn by the engine straight into the panel's textures where it can be.
  // The read-back below is then needed once, for the thumbnail and for
  // something to show until the first of those pictures arrives -- not thirty
  // times a second with the render lock held, as it was.
  if (_textureFeed->step() && _lastTextureFrame)
    return;
  auto frame = _previewTexture->acquireImage();
  if (!frame || !frame->isValid() || frame.get() == _lastTextureFrame)
    return;
  // First frame of the selection: snapshot it into the thumbnail cache so the
  // asset browser gains a thumbnail for content offline providers cannot
  // reach (webcam, render targets). 128 matches the browser's request size.
  if (!_lastTextureFrame) {
    auto &as = _as ? *_as : PhEditor::engine().getSubsystem<PhAssetServer>();
    auto &ts = PhEditor::engine().getSubsystem<PhPreviewServer>();
    const PhAsset *asset = as.findByPath(_previewAssetPath.toStdString());
    if (asset)
      ts.storeThumbnail(*asset, 128, frame);
  }
  _lastTextureFrame = frame.get();
  PhLiveImageProvider::publish(kLivePreviewKey, std::move(frame));
  _previewSource = PhLiveImageProvider::urlFor(kLivePreviewKey);
  emit previewChanged();
}

void PhPropertyModel::stepMediaPreview() {
  if (!_previewMedia)
    return;
  // The playback asks a live input again every step (a swapped device), and
  // a positioned source needs a playhead driven, which is why a movie declares
  // the "video" surface instead. The frame is pooled: holding the frame's own
  // view of its pixels keeps that buffer out of circulation while it is shown.
  const PhVideoFrame captured = _previewMedia->acquire();
  if (!captured.isValid() || !captured.image)
    return;
  auto frame = captured.image;
  if (!_mediaThumbnailStored) {
    auto &as = _as ? *_as : PhEditor::engine().getSubsystem<PhAssetServer>();
    auto &ts = PhEditor::engine().getSubsystem<PhPreviewServer>();
    const PhAsset *asset = as.findByPath(_previewAssetPath.toStdString());
    if (asset)
      ts.storeThumbnail(*asset, 128, frame);
    _mediaThumbnailStored = true;
  }
  PhLiveImageProvider::publish(kLivePreviewKey, std::move(frame));
  _previewSource = PhLiveImageProvider::urlFor(kLivePreviewKey);
  emit previewChanged();
}

void PhPropertyModel::orbitPreview(qreal dx, qreal dy) {
  // Drag right -> orbit right (the shape appears to turn with the cursor).
  const float yaw = static_cast<float>(dx) * kOrbitSensitivity;
  const float pitch = static_cast<float>(dy) * kOrbitSensitivity;
  if (_previewKind == QStringLiteral("material")) {
    if (!_materialPreview)
      return;
    _materialPreview->rotate(yaw, pitch);
    if (renderMaterialPreview())
      emit previewChanged();
    return;
  }
  PhScene3dPreview *session = orbitSession();
  if (!session)
    return;
  session->rotate(yaw, pitch);
  publishOrbitFrame();
}

PhScene3dPreview *PhPropertyModel::orbitSession() {
  if (_orbitPreview && _orbitPreview->isOpen())
    return _orbitPreview.get();
  auto preview = std::make_unique<PhScene3dPreview>();
  if (_previewKind == QStringLiteral("mesh")) {
    // A mesh has no file of its own -- inside a container it is a published
    // subresource, so the inspected resource is what the session frames.
    auto mesh = std::dynamic_pointer_cast<PhMesh3dResource>(_resource);
    if (!mesh)
      return nullptr;
    mesh->load(); // bounds come from the geometry; framing needs them
    if (!preview->openMesh(std::move(mesh)))
      return nullptr;
  } else if (_previewKind == QStringLiteral("scene3d")) {
    auto &as = _as ? *_as : PhEditor::engine().getSubsystem<PhAssetServer>();
    const PhAsset *asset = as.findByPath(_previewAssetPath.toStdString());
    if (!asset)
      return nullptr;
    if (!preview->open(PhAssetServer::resolveSource(*asset), _previewVariants))
      return nullptr;
  } else if (_previewKind == QStringLiteral("animation")) {
    // On the model the clip came with: the container it was published from.
    auto clip = std::dynamic_pointer_cast<PhAnimationClipResource>(_resource);
    auto container =
        clip ? std::dynamic_pointer_cast<PhSceneContainer3dResource>(
                   PhResourceContainer::ownerOf(*clip))
             : nullptr;
    if (!container || !preview->openAnimation(*container, std::move(clip)))
      return nullptr;
    preview->setTime(_animationPosition);
  } else if (_previewKind == QStringLiteral("particles")) {
    if (!_resource)
      return nullptr;
    _resource->load();
    if (auto graph =
            std::dynamic_pointer_cast<PhParticleGraphResource>(_resource)) {
      if (!preview->openParticleGraph(std::move(graph)))
        return nullptr;
    } else if (!preview->openParticles(
                   std::dynamic_pointer_cast<PhParticleResource>(_resource))) {
      return nullptr;
    }
    _animationPosition = preview->stillTime();
  } else if (_previewKind == QStringLiteral("solid")) {
    auto graph = std::dynamic_pointer_cast<PhGeometryGraphResource>(_resource);
    if (!graph)
      return nullptr;
    graph->load();
    if (!preview->openGeometryGraph(std::move(graph)))
      return nullptr;
    preview->settle(kShapeTimeout);
  } else {
    return nullptr;
  }
  _orbitPreview = std::move(preview);
  return _orbitPreview.get();
}

void PhPropertyModel::publishOrbitFrame() {
  if (!_orbitPreview)
    return;
  if (auto frame = _orbitPreview->render(kPreviewSize)) {
    PhLiveImageProvider::publish(kLivePreviewKey, std::move(frame));
    _previewSource = PhLiveImageProvider::urlFor(kLivePreviewKey);
    emit previewChanged();
  }
}

void PhPropertyModel::resetPreviewView() {
  if (_previewKind == QStringLiteral("material")) {
    if (!_materialPreview)
      return;
    _materialPreview->resetView();
    if (renderMaterialPreview())
      emit previewChanged();
    return;
  }
  // No session yet: the thumbnail on show is already the home view.
  if (!_orbitPreview)
    return;
  _orbitPreview->resetView();
  publishOrbitFrame();
}

void PhPropertyModel::setVideoPreviewPlaying(bool playing) {
  if (playing == _videoPlaying)
    return;
  if (playing) {
    if (_previewKind != QStringLiteral("video"))
      return;
    if (!_videoDecoder) {
      auto &as = _as ? *_as : PhEditor::engine().getSubsystem<PhAssetServer>();
      const PhAsset *asset = as.findByPath(_previewAssetPath.toStdString());
      if (!asset)
        return;
      auto decoder = std::make_unique<PhMediaDecoder>();
      if (!decoder->open(PhAssetServer::resolveSource(*asset), true, false) ||
          !decoder->info().hasVideo)
        return;
      _videoDecoder = std::move(decoder);
      _previewDuration = _videoDecoder->info().duration;
    }
    if (!_videoTimer) {
      _videoTimer = new QTimer(this);
      connect(_videoTimer, &QTimer::timeout, this,
              &PhPropertyModel::stepVideoPreview);
    }
    const double fps = _videoDecoder->info().frameRate;
    _videoTimer->setInterval(fps > 1.0 ? static_cast<int>(1000.0 / fps) : 33);
    _videoTimer->start();
  } else if (_videoTimer) {
    _videoTimer->stop();
  }
  _videoPlaying = playing;
  emit playbackChanged();
}

void PhPropertyModel::stepVideoPreview() {
  if (!_videoDecoder)
    return;
  double pts = 0.0;
  auto frame = _videoDecoder->readVideoFrame(&pts);
  if (!frame) {
    // Loop the preview.
    _videoDecoder->seek(0.0);
    frame = _videoDecoder->readVideoFrame(&pts);
  }
  if (!frame)
    return;
  _videoPosition = pts;
  PhLiveImageProvider::publish(kLivePreviewKey, std::move(frame));
  _previewSource = PhLiveImageProvider::urlFor(kLivePreviewKey);
  emit previewChanged();
  emit playbackChanged();
}

void PhPropertyModel::seekVideoPreview(double seconds) {
  if (!_videoDecoder)
    return;
  double landed = seconds;
  _videoDecoder->seek(seconds, &landed);
  double pts = landed;
  if (auto frame = _videoDecoder->readVideoFrame(&pts)) {
    _videoPosition = pts;
    PhLiveImageProvider::publish(kLivePreviewKey, std::move(frame));
    _previewSource = PhLiveImageProvider::urlFor(kLivePreviewKey);
    emit previewChanged();
  }
  emit playbackChanged();
}

void PhPropertyModel::stopVideoPreview() {
  if (_videoTimer)
    _videoTimer->stop();
  _videoPlaying = false;
  seekVideoPreview(0.0); // rewind to the first frame
}

void PhPropertyModel::setAudioPreviewPlaying(bool playing) {
  if (playing) {
    if (!_audioPlayback) {
      auto clip = std::dynamic_pointer_cast<PhAudioClipResource>(_resource);
      if (!clip)
        return;
      clip->load();
      auto player = std::make_shared<PhAudioPlayer>();
      player->setClip(clip);
      player->open();
      if (!player->isOpen())
        return;
      _audioPlayback = std::move(player);
      _previewDuration = _audioPlayback->duration();
    }
    _audioPlayback->play();
    if (!_audioTimer) {
      _audioTimer = new QTimer(this);
      _audioTimer->setInterval(33);
      connect(_audioTimer, &QTimer::timeout, this,
              &PhPropertyModel::stepAudioPreview);
    }
    _audioTimer->start();
    _audioPlaying = true;
  } else if (_audioPlayback) {
    _audioPlayback->pause();
    if (_audioTimer)
      _audioTimer->stop();
    _audioPlaying = false;
  }
  emit playbackChanged();
}

void PhPropertyModel::playAudioPreview() { setAudioPreviewPlaying(true); }

void PhPropertyModel::seekAudioPreview(double seconds) {
  if (!_audioPlayback)
    return;
  _audioPlayback->seek(seconds);
  _audioPosition = _audioPlayback->position();
  emit playbackChanged();
}

void PhPropertyModel::stepAudioPreview() {
  if (!_audioPlayback)
    return;
  _audioPosition = _audioPlayback->position();
  if (!_audioPlayback->isPlaying()) {
    // Reached the end: the voice paused itself.
    _audioPlaying = false;
    if (_audioTimer)
      _audioTimer->stop();
  }
  emit playbackChanged();
}

void PhPropertyModel::stopAudioPreview() {
  if (_audioTimer)
    _audioTimer->stop();
  if (_audioPlayback)
    _audioPlayback->stop();
  _audioPlaying = false;
  _audioPosition = 0.0;
  emit playbackChanged();
}

double PhPropertyModel::previewPosition() const {
  if (_previewKind == QStringLiteral("animation"))
    return _animationPosition;
  if (_previewKind == QStringLiteral("particles"))
    return _animationPosition > _previewDuration && _previewDuration > 0.0
               ? std::fmod(_animationPosition, _previewDuration)
               : _animationPosition;
  return _audioPlayback ? _audioPosition : _videoPosition;
}

void PhPropertyModel::setAnimationPreviewPlaying(bool playing) {
  if (playing == _animationPlaying)
    return;
  if (playing) {
    if ((_previewKind != QStringLiteral("animation") &&
         _previewKind != QStringLiteral("particles")) ||
        !orbitSession())
      return;
    if (!_animationTimer) {
      _animationTimer = new QTimer(this);
      _animationTimer->setInterval(33);
      connect(_animationTimer, &QTimer::timeout, this,
              &PhPropertyModel::stepAnimationPreview);
    }
    _animationClock.start();
    _animationTimer->start();
  } else if (_animationTimer) {
    _animationTimer->stop();
  }
  _animationPlaying = playing;
  emit playbackChanged();
}

void PhPropertyModel::stepAnimationPreview() {
  if (!_orbitPreview)
    return;
  _animationPosition += static_cast<double>(_animationClock.restart()) / 1000.0;
  _previewDuration = _orbitPreview->duration();
  // Particles go on past it: starting over would cut off those alive.
  if (_previewDuration > 0.0 && _previewKind == QStringLiteral("animation"))
    _animationPosition = std::fmod(_animationPosition, _previewDuration);
  _orbitPreview->setTime(_animationPosition);
  publishOrbitFrame();
  emit playbackChanged();
}

void PhPropertyModel::seekAnimationPreview(double seconds) {
  PhScene3dPreview *session = orbitSession();
  if (!session)
    return;
  _animationPosition = std::clamp(seconds, 0.0, _previewDuration);
  session->setTime(_animationPosition);
  publishOrbitFrame();
  emit playbackChanged();
}

void PhPropertyModel::stopAnimationPreview() {
  if (_animationTimer)
    _animationTimer->stop();
  _animationPlaying = false;
  if (PhScene3dPreview *session = orbitSession())
    seekAnimationPreview(session->stillTime());
}

void PhPropertyModel::setPreviewExpanded(bool expanded) {
  if (_previewExpanded == expanded)
    return;
  _previewExpanded = expanded;
  if (auto *ui = phUiState()) {
    ui->propertyPreviewExpanded = expanded;
    phPersistUiState();
  }
  emit previewExpandedChanged();
}

void PhPropertyModel::setLabelRatio(double ratio) {
  if (_labelRatio == ratio)
    return;
  _labelRatio = ratio;
  if (auto *ui = phUiState()) {
    ui->propertyLabelRatio = ratio;
    phPersistUiState();
  }
  emit labelRatioChanged();
}

void PhPropertyModel::setCardCollapsed(const QString &key, bool collapsed) {
  if (key.isEmpty() || _collapsedCards.contains(key) == collapsed)
    return;
  if (collapsed)
    _collapsedCards.append(key);
  else
    _collapsedCards.removeAll(key);
  if (auto *ui = phUiState()) {
    ui->collapsedPropertyCards.clear();
    for (const QString &card : _collapsedCards)
      ui->collapsedPropertyCards.push_back(card.toStdString());
    phPersistUiState();
  }
  emit collapsedCardsChanged();
}

void PhPropertyModel::setAllCardsCollapsed(bool collapsed) {
  QStringList keys{QStringLiteral("Transform")};
  for (const QVariant &c : _componentsSnapshot)
    keys.append(c.toMap().value("typeName").toString());
  for (const QString &key : keys)
    setCardCollapsed(key, collapsed);
}

void PhPropertyModel::setSceneId(const std::string &sceneId) {
  setSelectionCount(0);
  const std::string nextSceneId =
      !sceneId.empty() && hasSceneId(sceneId) ? sceneId : std::string{};
  if (_sceneId == nextSceneId && _nodeId.empty() && !_resource &&
      _objectId.empty()) {
    refreshSceneSnapshot(false);
    emit sceneChanged();
    return;
  }
  finishEdit(false);
  clearResourcePropertyChangeConnection();
  const bool hadNode = !_nodeId.empty();
  const bool hadResource = _resource != nullptr;
  const bool hadObject = !_objectId.empty();
  _resource.reset();
  _nodeId.clear();
  _objectId.clear();
  _sceneId = nextSceneId;
  _nodeLockPending.reset();
  refreshNodeSnapshot(false);
  refreshObjectSnapshot(false);
  refreshSceneSnapshot(false);
  if (hadNode)
    emit nodeChanged();
  if (hadResource)
    emit resourceChanged();
  if (hadObject)
    emit objectChanged();
  emit sceneChanged();
}

QString PhPropertyModel::sceneName() const {
  return !_sceneId.empty() ? _sceneNameSnapshot : QString();
}

bool PhPropertyModel::isInspectingSceneId(const std::string &sceneId) const {
  return !sceneId.empty() && sceneId == _sceneId;
}

void PhPropertyModel::setObjectId(const std::string &sceneId,
                                  const std::string &objectId) {
  const std::string nextSceneId =
      !objectId.empty() && hasSceneId(sceneId) ? sceneId : std::string{};
  const std::string nextObjectId =
      !nextSceneId.empty() ? objectId : std::string{};
  if (_sceneId == nextSceneId && _objectId == nextObjectId && _nodeId.empty() &&
      !_resource)
    return;
  finishEdit(false);
  // Generic object selection is exclusive with every other inspector,
  // including the scene section: a graph node's own properties (inputs /
  // outputs / detail params) stand alone, without the scene playback bar.
  const bool hadNode = !_nodeId.empty();
  const bool hadResource = _resource != nullptr;
  const bool hadScene = !_sceneId.empty();
  if (hadResource)
    clearResourcePropertyChangeConnection();
  _resource.reset();
  _nodeId.clear();
  _objectId = nextObjectId;
  _sceneId = nextSceneId;
  _nodeLockPending.reset();
  refreshNodeSnapshot(false);
  refreshObjectSnapshot(false);
  refreshSceneSnapshot(false);
  if (hadNode)
    emit nodeChanged();
  if (hadResource)
    emit resourceChanged();
  if (hadScene)
    emit sceneChanged();
  emit objectChanged();
}

std::array<std::string, 2> PhPropertyModel::activeIds() const {
  return {_nodeId, _objectId};
}

void PhPropertyModel::refreshSelectionSnapshots() {
  if (!_nodeId.empty())
    refreshNodeSnapshot(true);
  else if (!_objectId.empty())
    refreshObjectSnapshot(true);
}

void PhPropertyModel::setSelectionCount(int count) {
  if (_selectionCount == count)
    return;
  _selectionCount = count;
  emit selectionCountChanged();
}

void PhPropertyModel::setSelection(
    const PhSelectionModel::Selection &selection) {
  using Kind = PhSelectionModel::Kind;
  // Set after the content: showing a scene or a resource resets it.
  struct CountScope {
    PhPropertyModel *model;
    int count;
    ~CountScope() { model->setSelectionCount(count); }
  } countScope{this, static_cast<int>(selection.objectIds().size())};
  std::vector<std::string> others;
  if (selection.kind == Kind::Node || selection.kind == Kind::GraphNode)
    for (const auto &id : selection.objectIds())
      if (id != selection.activeId())
        others.push_back(id);
  const bool othersChanged = others != _selectionOthers;
  _selectionOthers = std::move(others);
  // The same active object with different company: its rows are the same, but
  // what they say about the others is not. A new active one refreshes anyway.
  struct OthersScope {
    PhPropertyModel *model;
    bool othersChanged;
    std::array<std::string, 2> active;
    ~OthersScope() {
      if (model->_selectionOthers.empty())
        model->setHiddenComponentCount(0);
      if (othersChanged && active == model->activeIds())
        model->refreshSelectionSnapshots();
    }
  } othersScope{this, othersChanged, activeIds()};
  switch (selection.kind) {
  case Kind::Node:
    setNodeId(selection.sceneId, selection.activeId());
    return;
  case Kind::GraphNode:
    setObjectId(selection.sceneId, selection.activeId());
    return;
  case Kind::Scene:
    setSceneId(selection.sceneId);
    return;
  case Kind::None:
    setSceneId({});
    return;
  }
}

// ── Unified identity header ─────────────────────────────────────────────────

PhPropertyModel::HeaderKind PhPropertyModel::headerKind() const {
  if (!_nodeId.empty())
    return HeaderKind::Node;
  if (!_objectId.empty())
    return HeaderKind::Object;
  if (_resource)
    return HeaderKind::Resource;
  if (!_sceneId.empty())
    return HeaderKind::Scene;
  return HeaderKind::None;
}

bool PhPropertyModel::hasHeader() const {
  return headerKind() != HeaderKind::None;
}

namespace {
std::optional<PhScene::SceneType> sceneTypeOf(const std::string &sceneId) {
  auto &scenes = PhEditor::engine().getSubsystem<PhSceneServer>();
  return scenes.findSceneTypeForId(sceneId);
}
} // namespace

QString PhPropertyModel::headerIcon() const {
  switch (headerKind()) {
  case HeaderKind::Node:
    switch (sceneTypeOf(_sceneId).value_or(PhScene::SceneType::Custom)) {
    case PhScene::SceneType::Scene3D:
      return "box";
    case PhScene::SceneType::Scene2D:
      return "square-rotated";
    default:
      return "rectangle";
    }
  case HeaderKind::Object:
    return "point";
  case HeaderKind::Scene: {
    const QString &t = _sceneTypeSnapshot;
    if (t.contains("3d", Qt::CaseInsensitive))
      return "cube";
    if (t.contains("2d", Qt::CaseInsensitive))
      return "square-rotated";
    if (t.contains("Graph", Qt::CaseInsensitive))
      return "binary-tree";
    if (t.contains("Composite", Qt::CaseInsensitive))
      return "square";
    return "stack";
  }
  case HeaderKind::Resource: {
    const QString t = resourceTypeName();
    if (t.contains("Texture", Qt::CaseInsensitive))
      return "photo";
    if (t.contains("Mesh", Qt::CaseInsensitive))
      return "vector-triangle";
    if (t.contains("Material", Qt::CaseInsensitive))
      return "sphere";
    if (t.contains("Font", Qt::CaseInsensitive))
      return "typography";
    return "package";
  }
  case HeaderKind::None:
    return {};
  }
  return {};
}

// Same scene-kind tints the outliner badge uses, resolved from the theme.
static QString sceneTypeColor(const char *token) {
  auto *theme = PhEditor::instance().theme();
  const QColor c =
      theme ? theme->color(QStringLiteral("sceneType.") + QLatin1String(token))
            : QColor();
  return c.isValid() ? c.name() : QStringLiteral("#858585");
}

QString PhPropertyModel::headerColor() const {
  switch (headerKind()) {
  case HeaderKind::Node:
    switch (sceneTypeOf(_sceneId).value_or(PhScene::SceneType::Custom)) {
    case PhScene::SceneType::Scene3D:
      return sceneTypeColor("scene3d");
    case PhScene::SceneType::Scene2D:
      return sceneTypeColor("scene2d");
    default:
      return sceneTypeColor("sceneComposite");
    }
  case HeaderKind::Object:
    return sceneTypeColor("graph");
  case HeaderKind::Scene: {
    const QString &t = _sceneTypeSnapshot;
    if (t.contains("3d", Qt::CaseInsensitive))
      return sceneTypeColor("scene3d");
    if (t.contains("2d", Qt::CaseInsensitive))
      return sceneTypeColor("scene2d");
    if (t.contains("Graph", Qt::CaseInsensitive))
      return sceneTypeColor("graph");
    if (t.contains("Composite", Qt::CaseInsensitive))
      return sceneTypeColor("sceneComposite");
    return sceneTypeColor("unknown");
  }
  case HeaderKind::Resource:
  case HeaderKind::None:
    return sceneTypeColor("unknown");
  }
  return sceneTypeColor("unknown");
}

QString PhPropertyModel::headerSceneName() const {
  switch (headerKind()) {
  case HeaderKind::Node:
  case HeaderKind::Object:
    return _sceneNameSnapshot;
  default:
    break;
  }
  return {};
}

QString PhPropertyModel::headerTypeName() const {
  switch (headerKind()) {
  case HeaderKind::Node:
    return phStripTypePrefix(_nodeTypeNameSnapshot);
  case HeaderKind::Object:
    return phStripTypePrefix(objectTypeName());
  case HeaderKind::Resource:
    return typeLabel(_resource ? _resource->typeInfo() : nullptr)
        .value_or(phDisplayTypeName(resourceTypeName()));
  case HeaderKind::Scene:
    return typeLabel(PhTypeRegistry::findType(_sceneTypeSnapshot.toStdString()))
        .value_or(_scenePlaysSnapshot ? phStripTypePrefix(_sceneTypeSnapshot)
                                      : phDisplayTypeName(_sceneTypeSnapshot));
  case HeaderKind::None:
    return {};
  }
  return {};
}

QString PhPropertyModel::headerName() const {
  switch (headerKind()) {
  case HeaderKind::Node:
    return name();
  case HeaderKind::Object:
    return objectRawName();
  case HeaderKind::Resource:
    return resourceName();
  case HeaderKind::Scene:
    return sceneName();
  case HeaderKind::None:
    return {};
  }
  return {};
}

void PhPropertyModel::applyHeaderProperty(std::string name, PhVariant value,
                                          bool toSelection) {
  switch (headerKind()) {
  case HeaderKind::Node:
    applySceneObjectProperty(
        _sceneId, _nodeId, std::move(name), std::move(value),
        [this] { refreshFromLocalEdit(); }, toSelection);
    break;
  case HeaderKind::Object:
    applySceneObjectProperty(
        _sceneId, _objectId, std::move(name), std::move(value),
        [this] { refreshObjectSnapshot(true); }, toSelection);
    break;
  default:
    break;
  }
}

QString PhPropertyModel::headerRenamePath() const {
  QString path;
  if (headerKind() == HeaderKind::Resource) {
    path = _resourceAssetPath;
  } else if (headerKind() == HeaderKind::Scene) {
    // A scene is registered under the path of the asset it was opened from.
    for (const auto &info :
         PhEditor::engine().getSubsystem<PhSceneServer>().sceneInfos())
      if (info.id == _sceneId)
        path = QString::fromStdString(info.name);
  }
  auto &as = _as ? *_as : PhEditor::engine().getSubsystem<PhAssetServer>();
  // Only a file of its own can be renamed: a subresource answers to no path.
  if (path.isEmpty() || !as.findByPath(path.toStdString()) ||
      !as.isWritable(path.toStdString()))
    return {};
  return path;
}

void PhPropertyModel::setHeaderName(const QString &name) {
  if (const QString path = headerRenamePath(); !path.isEmpty()) {
    if (!name.trimmed().isEmpty() && name != headerName())
      emit assetRenameRequested(path, name);
    else
      emit headerChanged(); // put the field back
    return;
  }
  // A name is the active object's own: a selection all renamed alike is not
  // what typing into one name field means.
  applyHeaderProperty("name", PhVariant(name.toStdString()), false);
}

bool PhPropertyModel::headerNameEditable() const {
  if (headerLocked())
    return false;
  switch (headerKind()) {
  case HeaderKind::Node:
    return !_nodeOfModelSnapshot;
  case HeaderKind::Object:
    return true;
  case HeaderKind::Resource:
  case HeaderKind::Scene:
    return !headerRenamePath().isEmpty();
  case HeaderKind::None:
    return false;
  }
  return false;
}

bool PhPropertyModel::headerLocked() const {
  switch (headerKind()) {
  case HeaderKind::Node:
    return !_nodeId.empty() && _nodeLockedSnapshot;
  case HeaderKind::Object:
    return !_objectId.empty() && _objectLockedSnapshot;
  default:
    return false;
  }
}

bool PhPropertyModel::headerTransformLocked() const {
  switch (headerKind()) {
  case HeaderKind::Node:
    return !_nodeId.empty() && _nodeTransformLockedSnapshot;
  default:
    return false;
  }
}

void PhPropertyModel::setHeaderTransformLocked(bool locked) {
  if (headerKind() != HeaderKind::Node)
    return;
  // Shown at once; the edit's refresh confirms it.
  _nodeTransformLockedSnapshot = locked;
  emit headerChanged();
  applyHeaderProperty("transformLocked", PhVariant(locked));
}

bool PhPropertyModel::headerHasActive() const {
  return headerKind() == HeaderKind::Node;
}

bool PhPropertyModel::headerActive() const {
  return headerKind() == HeaderKind::Node && active();
}

void PhPropertyModel::setHeaderActive(bool active) {
  applyHeaderProperty("active", PhVariant(active));
}

bool PhPropertyModel::headerHasLock() const {
  const auto k = headerKind();
  return k == HeaderKind::Node || k == HeaderKind::Object;
}

bool PhPropertyModel::headerLockInherited() const {
  switch (headerKind()) {
  case HeaderKind::Node:
    return !_nodeId.empty() && _nodeLockedSnapshot && !_nodeSelfLockedSnapshot;
  case HeaderKind::Object:
    return !_objectId.empty() && _objectLockedSnapshot &&
           !_objectSelfLockedSnapshot;
  default:
    return false;
  }
}

void PhPropertyModel::setHeaderLocked(bool locked) {
  // An inherited lock can only be cleared on the locking ancestor.
  if (headerLockInherited())
    return;
  // Optimistically reflect the new state so rapid toggles read the requested
  // value (not the stale snapshot from before the async edit applies). The
  // post-edit refresh confirms it.
  switch (headerKind()) {
  case HeaderKind::Node:
    _nodeLockedSnapshot = locked;
    _nodeLockPending = locked;
    break;
  case HeaderKind::Object:
    // Objects read straight from the live scene object (no directory lag), so
    // optimistic update + the post-edit refresh is enough; no pending needed.
    _objectLockedSnapshot = locked;
    _objectSelfLockedSnapshot = locked;
    break;
  default:
    break;
  }
  emit headerChanged();
  applyHeaderProperty("locked", PhVariant(locked));
  confirmHeaderLockFromRuntime();
}

void PhPropertyModel::confirmHeaderLockFromRuntime() {
  if (headerKind() != HeaderKind::Node)
    return;
  auto runtime = runtimeForSceneId(_sceneId);
  if (!runtime)
    return;
  const std::string nodeId = _nodeId;
  QPointer<PhPropertyModel> guard(this);
  runtime->postTask([guard, nodeId](PhScene &scene) {
    auto *node = findSceneNodeById<PhSceneNode>(scene, nodeId);
    if (!node || !guard)
      return;
    const bool effective = node->isLockedInHierarchy();
    const bool self = node->isLocked();
    QMetaObject::invokeMethod(
        guard,
        [guard, nodeId, effective, self]() {
          if (!guard || guard->_nodeId != nodeId)
            return;
          guard->_nodeLockedSnapshot = effective;
          guard->_nodeSelfLockedSnapshot = self;
          guard->_nodeLockPending.reset();
          guard->refreshHeader();
        },
        Qt::QueuedConnection);
  });
}

bool PhPropertyModel::headerHasTag() const {
  return headerKind() == HeaderKind::Node;
}

QString PhPropertyModel::headerTag() const {
  return headerKind() == HeaderKind::Node ? tag() : QString();
}

void PhPropertyModel::setHeaderTag(const QString &tag) {
  applyHeaderProperty("tag", PhVariant(tag.toStdString()));
}

bool PhPropertyModel::headerTagMixed() const {
  return headerKind() == HeaderKind::Node && _nodeTagMixedSnapshot;
}

QVariantList PhPropertyModel::sceneTags() const {
  std::map<std::string, int> counts;
  const auto runtime = runtimeForSceneId(_sceneId);
  if (const auto directory =
          runtime ? runtime->latestObjectDirectory() : nullptr)
    for (const PhSceneObjectDirectoryEntry &entry : directory->objects)
      if (!entry.tag.empty())
        ++counts[entry.tag];
  QVariantList tags;
  for (const auto &[tag, count] : counts)
    tags << QVariantMap{{"tag", QString::fromStdString(tag)}, {"count", count}};
  return tags;
}

void PhPropertyModel::selectTagged(const QString &tag) {
  const auto runtime = runtimeForSceneId(_sceneId);
  const auto directory = runtime ? runtime->latestObjectDirectory() : nullptr;
  if (!directory || tag.isEmpty())
    return;
  std::vector<std::string> ids;
  for (const PhSceneObjectDirectoryEntry &entry : directory->objects)
    if (entry.tag == tag.toStdString() && !entry.hiddenInHierarchy)
      ids.push_back(entry.id);
  if (!ids.empty())
    emit nodesRequested(_sceneId, ids);
}

bool PhPropertyModel::headerHasAssetPath() const {
  return headerKind() == HeaderKind::Resource && !_resourceAssetPath.isEmpty();
}

QString PhPropertyModel::headerAssetPath() const {
  return headerHasAssetPath() ? _resourceAssetPath : QString();
}

void PhPropertyModel::refreshHeader() { emit headerChanged(); }

void PhPropertyModel::refreshSelection() {
  if (!_nodeId.empty()) {
    refreshNodeSnapshot(false);
    emitNodeChanged();
  }
  // The published directory lags an external lock change (e.g. from the
  // Outliner) by a frame, so confirm it straight from the live object.
  confirmHeaderLockFromRuntime();
  if (!_objectId.empty()) {
    refreshObjectSnapshot(false);
    emitObjectChanged();
  }
  if (_resource)
    emitResourceChanged();
  if (!_sceneId.empty()) {
    refreshSceneSnapshot(false);
    emitSceneChanged();
  }
}

void PhPropertyModel::followAssetRename(const QString &oldPath,
                                        const QString &newPath) {
  const std::string shown = _resourceAssetPath.toStdString();
  if (!shown.empty() && PhSubAsset::ownerOf(shown) == oldPath.toStdString()) {
    _resourceAssetPath = QString::fromStdString(
        PhSubAsset::makeId(newPath.toStdString(), PhSubAsset::localOf(shown)));
    updatePreview();
  }
  refreshSelection();
  emit headerChanged();
}

void PhPropertyModel::revealAssetPath() {
  if (_resourceAssetPath.isEmpty())
    return;
  auto &as = _as ? *_as : PhEditor::engine().getSubsystem<PhAssetServer>();
  // Strip any subresource fragment: the owner asset backs the data file.
  const PhAsset *asset =
      as.findByPath(PhSubAsset::ownerOf(_resourceAssetPath.toStdString()));
  if (!asset)
    return;
  const QString src =
      QString::fromStdString(PhAssetServer::resolveSource(*asset));
  QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(src).absolutePath()));
}

QString PhPropertyModel::objectName() const {
  if (_objectId.empty())
    return {};
  return _objectNameSnapshot.isEmpty() ? objectTypeName() : _objectNameSnapshot;
}

QString PhPropertyModel::objectRawName() const {
  return !_objectId.empty() ? _objectNameSnapshot : QString();
}

QString PhPropertyModel::objectTypeName() const {
  return !_objectId.empty() ? _objectTypeNameSnapshot : QString();
}

QVariantList PhPropertyModel::objectProperties() const {
  return !_objectId.empty() ? _objectPropertiesSnapshot : QVariantList{};
}

QVariantList PhPropertyModel::objectInputs() const {
  return !_objectId.empty() ? _objectInputsSnapshot : QVariantList{};
}

QVariantList PhPropertyModel::objectOutputs() const {
  return !_objectId.empty() ? _objectOutputsSnapshot : QVariantList{};
}

QVariantMap PhPropertyModel::objectPortValues() const {
  return !_objectId.empty() ? _objectPortValuesSnapshot : QVariantMap{};
}

// Every edit of the inspected object takes this one path: built on the
// object's runtime thread from the object found there, inside the open gesture
// if there is one.
void PhPropertyModel::applyObjectEdit(
    std::function<std::optional<PhScenePropertyEdit>(PhObject *)> make) {
  if (_objectId.empty())
    return;
  auto runtime = runtimeForSceneId(_sceneId);
  if (!runtime)
    return;
  const std::string objectId = _objectId;
  const uint64_t sessionId =
      _sceneEditSessionActive && _sceneEditSessionSceneId == _sceneId
          ? _sceneEditSessionId
          : 0;
  postEdit(
      runtime, sessionId,
      [objectId](PhScene &scene) {
        return findSceneObjectById(scene, objectId);
      },
      std::move(make));
  refreshAfterRuntimePropertyEdit(runtime,
                                  [this] { refreshObjectSnapshot(true); });
}

void PhPropertyModel::newObjectAsset(const QString &name,
                                     const QString &typeName) {
  const QString id = PhEditor::instance().newAsset(typeName);
  if (id.isEmpty())
    return;
  applyObjectEdit([name = name.toStdString(), id = id.toStdString(),
                   resource = resolveResourceById(id)](PhObject *object) {
    return phMakeNewAssetEdit(object, name, id, resource);
  });
}

void PhPropertyModel::setObjectProperty(const QString &name,
                                        const QVariant &value) {
  applyObjectEdit([name = name.toStdString(),
                   value = phPlainQmlValue(value)](PhObject *object) {
    return phMakeValueEdit(object, name, value);
  });
}

QVariantList PhPropertyModel::holeCandidates(const QString &text) {
  QVariantList found;
  // A wire goes into one node: several selected have none to offer.
  if (auto runtime = runtimeForSceneId(_sceneId);
      runtime && !_objectId.empty() && _selectionOthers.empty())
    runtime->runTaskSync(
        [&](PhScene &scene) {
          if (const auto *node = dynamic_cast<PhGraphNode *>(
                  findSceneObjectById(scene, _objectId)))
            found = PhGraphHoles::candidates(*node, text);
        },
        PhSceneRuntime::Publish::WithNextStep);
  return found;
}

void PhPropertyModel::describeHoles(const QString &name, const QString &text) {
  auto runtime = runtimeForSceneId(_sceneId);
  if (!runtime || _objectId.empty())
    return;
  QPointer<PhPropertyModel> guard(this);
  runtime->postTask([guard, name, text, id = _objectId](PhScene &scene) {
    const auto *node =
        dynamic_cast<PhGraphNode *>(findSceneObjectById(scene, id));
    if (!node || !guard)
      return;
    QMetaObject::invokeMethod(
        guard,
        [guard, name, id, told = PhGraphHoles::describe(*node, text)] {
          if (guard && guard->_objectId == id)
            emit guard->holesDescribed(name, told);
        },
        Qt::QueuedConnection);
  });
}

QVariantMap PhPropertyModel::insertHole(const QString &name,
                                        const QString &text, int start, int end,
                                        const QString &portId,
                                        const QString &path) {
  QVariantMap now;
  auto runtime = runtimeForSceneId(_sceneId);
  if (!runtime || !_cs || _objectId.empty())
    return now;
  runtime->runTaskSync([&](PhScene &scene) {
    if (auto *node =
            dynamic_cast<PhGraphNode *>(findSceneObjectById(scene, _objectId)))
      now = PhGraphHoles::insert(*node, *_cs, name, text, start, end, portId,
                                 path);
  });
  refreshObjectSnapshot(true);
  return now;
}

qulonglong PhPropertyModel::runsRevision() const {
  const auto *runs = PhEditor::engine().findSubsystem<PhGraphRunServer>();
  return (runs ? runs->revision() : 0) + PhGraphRunView::looks();
}

void PhPropertyModel::setObjectRefProperty(const QString &name,
                                           const QString &objectId) {
  // Resolved here because it may open an asset; an object id resolves to
  // nothing, and the edit then stores the id itself.
  auto resource = resolveResourceById(objectId);
  applyObjectEdit([name = name.toStdString(), id = objectId.toStdString(),
                   resource](PhObject *object) {
    return phMakeRefEdit(object, name, id, resource);
  });
}

void PhPropertyModel::setObjectRefPropertyFromAsset(const QString &name,
                                                    const QString &assetPath) {
  auto resource = resolveAssetResource(assetPath);
  if (!resource)
    return;
  applyObjectEdit([name = name.toStdString(), resource](PhObject *object) {
    return phMakeRefEdit(object, name, resource->id(), resource);
  });
}

void PhPropertyModel::setObjectRefListElement(const QString &name, int index,
                                              const QString &objectId) {
  auto resource = resolveResourceById(objectId);
  applyObjectEdit([name = name.toStdString(), index,
                   id = objectId.toStdString(), resource](PhObject *object) {
    return phMakeRefListElementEdit(object, name, index, id, resource);
  });
}

void PhPropertyModel::appendObjectListElement(const QString &name,
                                              const QVariant &value) {
  applyObjectEdit([name = name.toStdString(),
                   row = phListRowFromQml(value)](PhObject *object) {
    return phMakeListResizeEdit(object, name, /*append=*/true, -1, row);
  });
}

void PhPropertyModel::removeObjectListElementAt(const QString &name,
                                                int index) {
  applyObjectEdit([name = name.toStdString(), index](PhObject *object) {
    return phMakeListResizeEdit(object, name, /*append=*/false, index);
  });
}

void PhPropertyModel::setObjectListElementValue(const QString &name, int index,
                                                const QVariant &value) {
  const QVariant plain = phPlainQmlValue(value);
  applyObjectEdit([name = name.toStdString(), index, plain,
                   referred = phReferredByRowEdit(plain)](PhObject *object) {
    return phMakeListValueEdit(object, name, index, plain, referred);
  });
}

void PhPropertyModel::moveObjectListElement(const QString &name, int from,
                                            int to) {
  applyObjectEdit([name = name.toStdString(), from, to](PhObject *object) {
    return phMakeListMoveEdit(object, name, from, to);
  });
}

void PhPropertyModel::setObjectListElementKey(const QString &name, int index,
                                              const QString &key) {
  applyObjectEdit([name = name.toStdString(), index,
                   key = key.toStdString()](PhObject *object) {
    return phMakeMapKeyEdit(object, name, index, key);
  });
}

bool PhPropertyModel::scenePlays() const {
  return !_sceneId.empty() && _scenePlaysSnapshot;
}

bool PhPropertyModel::sceneRunning() const {
  return !_sceneId.empty() && _sceneRunningSnapshot;
}

bool PhPropertyModel::scenePaused() const {
  return !_sceneId.empty() && _scenePausedSnapshot;
}

void PhPropertyModel::startScene() {
  if (!hasSceneId(_sceneId))
    return;

  auto &sceneServer = PhEditor::engine().getSubsystem<PhSceneServer>();

  if (_scenePausedSnapshot) {
    sceneServer.resumeScene(_sceneId);
    refreshSceneSnapshot(true);
    return;
  }

  if (sceneServer.startScene(_sceneId))
    refreshSceneSnapshot(true);
}

void PhPropertyModel::stopScene() {
  if (!hasSceneId(_sceneId))
    return;

  auto &sceneServer = PhEditor::engine().getSubsystem<PhSceneServer>();
  if (sceneServer.stopScene(_sceneId))
    refreshSceneSnapshot(true);
}

void PhPropertyModel::pauseScene() {
  if (!hasSceneId(_sceneId))
    return;

  auto &sceneServer = PhEditor::engine().getSubsystem<PhSceneServer>();

  if (_sceneRunningSnapshot && !_scenePausedSnapshot) {
    if (sceneServer.pauseScene(_sceneId))
      refreshSceneSnapshot(true);
  } else if (_scenePausedSnapshot) {
    if (sceneServer.resumeScene(_sceneId))
      refreshSceneSnapshot(true);
  }
}

void PhPropertyModel::stepScene() {
  if (!hasSceneId(_sceneId))
    return;

  auto &sceneServer = PhEditor::engine().getSubsystem<PhSceneServer>();
  if (sceneServer.stepScene(_sceneId))
    refreshSceneSnapshot(true);
}

// sceneProperties() and setSceneProperty() are defined below the anonymous
// namespace so they can use phVariantTypeName / phVariantToQVariant /
// phVariantFromQVariant.

QString PhPropertyModel::resourceName() const {
  if (!_resource) {
    return {};
  }
  const std::string &name = _resource->name();
  return QString::fromStdString(name.empty() ? _resource->id() : name);
}

QString PhPropertyModel::resourceTypeName() const {
  if (!_resource) {
    return {};
  }
  auto *typeInfo = _resource->typeInfo();
  return typeInfo ? QString::fromStdString(typeInfo->name())
                  : QString("Unknown");
}

QVariantList PhPropertyModel::resourceProperties() const {
  return phResourceProperties(_resource.get());
}

QVariantList PhPropertyModel::resourceActions() const {
  QVariantList actions;
  PhTypeInfo *type = _resource ? _resource->typeInfo() : nullptr;
  if (!type)
    return actions;
  for (const PhAssetAction &action : PhAssetActions::forType(type->name())) {
    if (action.parameterCount != 0 || !action.condition.empty())
      continue;
    QVariantMap row;
    row[QStringLiteral("method")] = QString::fromStdString(action.methodName);
    row[QStringLiteral("label")] = QString::fromStdString(action.label);
    row[QStringLiteral("step")] = QString::fromStdString(action.step);
    actions.append(row);
  }
  return actions;
}

void PhPropertyModel::runResourceAction(const QString &method) {
  PhTypeInfo *type = _resource ? _resource->typeInfo() : nullptr;
  if (!type)
    return;
  // Set as an edit: what a preset had before is what undo brings back.
  if (const auto *preset =
          dynamic_cast<const PhVariablesPresetResource *>(_resource.get());
      preset && method == QLatin1StringView("store")) {
    applyResourceProperty(_resource.get(), "values", preset->captured());
    refreshFromResourceLocalEdit();
    return;
  }
  if (const auto *panel =
          dynamic_cast<const PhControlPanelResource *>(_resource.get());
      panel && method == QLatin1StringView("fill")) {
    applyResourceProperty(
        _resource.get(), "controls",
        PhVariant(
            std::make_shared<std::vector<PhPanelControl>>(panel->filled())));
    refreshFromResourceLocalEdit();
    return;
  }
  for (const PhAssetAction &action : PhAssetActions::forType(type->name()))
    if (action.methodName == method.toStdString()) {
      PhAssetActions::invoke(action, *_resource);
      return;
    }
}

bool PhPropertyModel::hasProcedure() const {
  return dynamic_cast<PhProcedureResource *>(_resource.get()) != nullptr;
}

QVariantList PhPropertyModel::procedureSteps() const {
  QVariantList steps;
  auto *procedure = dynamic_cast<PhProcedureResource *>(_resource.get());
  if (!procedure)
    return steps;
  const QString appliedTo = QString::fromStdString(procedure->appliedTo());
  int number = 0;
  for (const PhProcedureStep &step : procedure->steps()) {
    QVariantMap row;
    row[QStringLiteral("name")] = QString::fromStdString(step.name);
    row[QStringLiteral("number")] = ++number;
    row[QStringLiteral("title")] = QString::fromStdString(step.title);
    row[QStringLiteral("help")] = QString::fromStdString(step.help);
    row[QStringLiteral("state")] =
        step.state == PhProcedureState::Done    ? QStringLiteral("Done")
        : step.state == PhProcedureState::Ready ? QStringLiteral("Ready")
                                                : QStringLiteral("NotReady");
    row[QStringLiteral("targetType")] = QString::fromStdString(step.targetType);
    QVariantList commands;
    for (const std::string &command : step.commands) {
      const PhTypeInfo *type = PhTypeRegistry::findType(command);
      QVariantMap entry;
      entry[QStringLiteral("type")] = QString::fromStdString(command);
      entry[QStringLiteral("label")] =
          typeLabel(type).value_or(QString::fromStdString(command));
      commands.append(entry);
    }
    row[QStringLiteral("commands")] = commands;
    if (!step.targetType.empty()) {
      const QVariantList targets =
          procedureTargets(QString::fromStdString(step.targetType));
      row[QStringLiteral("targets")] = targets;
      // The one it was last applied to, else the first there is.
      QString chosen;
      for (const QVariant &target : targets)
        if (target.toMap().value("id").toString() == appliedTo)
          chosen = appliedTo;
      if (chosen.isEmpty() && !targets.isEmpty())
        chosen = targets.front().toMap().value("id").toString();
      row[QStringLiteral("target")] = chosen;
    }
    steps.append(row);
  }
  return steps;
}

QVariantList PhPropertyModel::procedureTargets(const QString &typeName) const {
  QVariantList targets;
  auto &scenes = PhEditor::engine().getSubsystem<PhSceneServer>();
  // One type, or several separated by spaces.
  std::vector<PhTypeInfo *> wanted;
  for (const QString &name : typeName.split(' ', Qt::SkipEmptyParts))
    if (PhTypeInfo *type = PhTypeRegistry::findType(name.toStdString()))
      wanted.push_back(type);
  if (wanted.empty())
    return targets;
  for (const PhSceneInfo &info : scenes.sceneInfos()) {
    const PhSceneObjectDirectory directory = scenes.getObjectDirectory(info.id);
    std::unordered_map<std::string, std::string> names;
    QSet<std::string> hidden;
    for (const auto &entry : directory.objects) {
      names[entry.id] = entry.name;
      if (entry.hiddenInHierarchy)
        hidden.insert(entry.id);
    }
    // A scene is known by its file's name.
    const std::string sceneName =
        std::filesystem::path(info.name).stem().string();
    for (const auto &entry : directory.objects) {
      PhTypeInfo *type = PhTypeRegistry::findType(entry.typeName);
      if (!type || std::ranges::none_of(wanted, [type](PhTypeInfo *one) {
            return type->isDerivedFrom(one);
          }))
        continue;
      // The editor's own furniture (its camera) is nothing to apply to.
      if (entry.hiddenInHierarchy || hidden.contains(entry.parentId))
        continue;
      // A component is known by its node.
      const auto node = names.find(entry.parentId);
      const std::string owner =
          entry.objectKind == PhSceneObjectKind::Component &&
                  node != names.end()
              ? node->second
              : entry.name;
      QVariantMap row;
      row[QStringLiteral("id")] = QString::fromStdString(entry.id);
      row[QStringLiteral("label")] =
          QString::fromStdString(sceneName + " / " + owner);
      targets.append(row);
    }
  }
  return targets;
}

void PhPropertyModel::runProcedureCommand(const QString &command,
                                          const QString &targetId) {
  if (!hasProcedure() || targetId.isEmpty())
    return;
  std::string why;
  if (!phExecuteCommand(
          command.toStdString(),
          PhArchive::object(
              {{"args",
                PhArchive::array(
                    {PhArchive::object({{"$ref", _resource->id()}}),
                     PhArchive::object({{"$ref", targetId.toStdString()}})})}}),
          &why))
    PH_LOG_WARN("{}: {}", command.toStdString(), why);
}

bool PhPropertyModel::previewPaintable() const {
  return std::dynamic_pointer_cast<PhPaintMaskResource>(_resource) != nullptr;
}

double PhPropertyModel::paintAspect() const {
  const auto mask = std::dynamic_pointer_cast<PhPaintMaskResource>(_resource);
  return mask && mask->height() > 0
             ? static_cast<double>(mask->width()) / mask->height()
             : 1.0;
}

double PhPropertyModel::paintBrushFraction() const {
  const auto mask = std::dynamic_pointer_cast<PhPaintMaskResource>(_resource);
  return mask && mask->width() > 0
             ? static_cast<double>(mask->brushSize()) / mask->width()
             : 0.05;
}

void PhPropertyModel::paintStroke(const QVariantList &points, bool black) {
  const auto mask = std::dynamic_pointer_cast<PhPaintMaskResource>(_resource);
  if (!mask || points.isEmpty())
    return;
  std::vector<PhVector2f> uv;
  uv.reserve(static_cast<size_t>(points.size()));
  for (const QVariant &point : points) {
    const QPointF p = point.toPointF();
    uv.emplace_back(static_cast<float>(p.x()), static_cast<float>(p.y()));
  }
  // Worked out here, set as an edit: the picture before it is what undo
  // brings back.
  applyResourceProperty(_resource.get(), "picture",
                        PhVariant(mask->paintedWith(uv, black)));
  refreshFromResourceLocalEdit();
}

quintptr PhPropertyModel::resourceKey() const {
  return reinterpret_cast<quintptr>(_resource.get());
}

bool PhPropertyModel::hasScriptResource() const {
  return std::dynamic_pointer_cast<PhScriptResource>(_resource) != nullptr;
}

void PhPropertyModel::setResourceProperty(const QString &name,
                                          const QVariant &value) {
  if (!_resource)
    return;

  // A value the resource's graph declares: no property of its own by that name.
  if (name.startsWith(QLatin1StringView(kMemberRow))) {
    // What a variable is now is played with, not edited: only that one is set,
    // others may be on their way somewhere, and there is nothing to undo.
    static const std::string kNow = std::string(kMemberRow) + "current/";
    if (auto *variables = dynamic_cast<PhVariablesResource *>(_resource.get());
        variables && name.startsWith(QLatin1StringView(kNow))) {
      const std::string row = name.toStdString();
      const std::string variable = row.substr(kNow.size());
      if (const auto edit =
              phMakeValueEdit(variables, row, phPlainQmlValue(value)))
        if (const auto all =
                edit->value.getAs<std::map<std::string, PhVariant>>();
            all && variables->has(variable)) {
          const auto given = all->find(variable);
          variables->setValue(variable, given == all->end() ? PhVariant()
                                                            : given->second);
        }
      refreshFromResourceLocalEdit();
      return;
    }
    applyResourceListEdit([name = name.toStdString(),
                           value = phPlainQmlValue(value)](PhObject *object) {
      return phMakeValueEdit(object, name, value);
    });
    return;
  }

  PhVariant phValue;
  auto *prop = phResolveAndConvert(_resource.get(), name.toStdString(),
                                   phPlainQmlValue(value), phValue);
  // Nor are these edited: which snapshot the buttons are about, and what a
  // table is now.
  if (prop && prop->meta(PhMeta::Transient) &&
      (dynamic_cast<PhSnapshotsResource *>(_resource.get())
           ? prop->name() != "remembers"
           : dynamic_cast<PhTableResource *>(_resource.get()) != nullptr)) {
    _resource->setProperty(prop->name(), phValue);
    refreshFromResourceLocalEdit();
    return;
  }
  if (!prop)
    return;
  applyResourceProperty(_resource.get(), name.toStdString(), phValue);
  refreshFromResourceLocalEdit();
}

void PhPropertyModel::setResourceRefProperty(const QString &name,
                                             const QString &objectId) {
  if (assignRefProperty(_resource.get(), name, objectId))
    refreshFromResourceLocalEdit();
}

void PhPropertyModel::setResourceRefPropertyFromAsset(
    const QString &name, const QString &assetPath) {
  if (assignRefPropertyFromAsset(_resource.get(), name, assetPath))
    refreshFromResourceLocalEdit();
}

// The list rows of a resource, the same edits as an object's and the same undo
// as its other properties.
void PhPropertyModel::applyResourceListEdit(
    const std::function<std::optional<PhScenePropertyEdit>(PhObject *)> &make) {
  if (!_resource)
    return;
  auto edit = make(_resource.get());
  if (!edit)
    return;
  applyResourceProperty(_resource.get(), edit->name, std::move(edit->value));
  refreshFromResourceLocalEdit();
}

void PhPropertyModel::setResourceRefListElement(const QString &name, int index,
                                                const QString &objectId) {
  auto resource = resolveResourceById(objectId);
  applyResourceListEdit([name = name.toStdString(), index,
                         id = objectId.toStdString(),
                         resource](PhObject *object) {
    return phMakeRefListElementEdit(object, name, index, id, resource);
  });
}

void PhPropertyModel::setResourceRefListElementFromAsset(
    const QString &name, int index, const QString &assetPath) {
  auto resource = resolveAssetResource(assetPath);
  if (!resource)
    return;
  applyResourceListEdit(
      [name = name.toStdString(), index, resource](PhObject *object) {
        return phMakeRefListElementEdit(object, name, index, resource->id(),
                                        resource);
      });
}

void PhPropertyModel::appendResourceListElement(const QString &name,
                                                const QVariant &value) {
  applyResourceListEdit([name = name.toStdString(),
                         row = phListRowFromQml(value)](PhObject *object) {
    return phMakeListResizeEdit(object, name, /*append=*/true, -1, row);
  });
}

void PhPropertyModel::removeResourceListElementAt(const QString &name,
                                                  int index) {
  applyResourceListEdit([name = name.toStdString(), index](PhObject *object) {
    return phMakeListResizeEdit(object, name, /*append=*/false, index);
  });
}

void PhPropertyModel::setResourceListElementValue(const QString &name,
                                                  int index,
                                                  const QVariant &value) {
  const QVariant plain = phPlainQmlValue(value);
  applyResourceListEdit(
      [name = name.toStdString(), index, plain,
       referred = phReferredByRowEdit(plain)](PhObject *object) {
        return phMakeListValueEdit(object, name, index, plain, referred);
      });
}

void PhPropertyModel::moveResourceListElement(const QString &name, int from,
                                              int to) {
  applyResourceListEdit(
      [name = name.toStdString(), from, to](PhObject *object) {
        return phMakeListMoveEdit(object, name, from, to);
      });
}

void PhPropertyModel::setResourceListElementKey(const QString &name, int index,
                                                const QString &key) {
  applyResourceListEdit([name = name.toStdString(), index,
                         key = key.toStdString()](PhObject *object) {
    return phMakeMapKeyEdit(object, name, index, key);
  });
}

namespace {

// The object a component row stands for. Its id rather than the object: the row
// was built from a snapshot, and the object belongs to another thread.
QString phScriptedObjectId(const QVariantList &snapshot, int index) {
  return snapshot.value(index).toMap().value("objectId").toString();
}

} // namespace

void PhPropertyModel::editComponentScript(int index) {
  PhEditor::instance().revealResource(
      _componentsSnapshot.value(index).toMap().value("scriptAsset").toString());
}

void PhPropertyModel::removeComponentScript(int index) {
  removeObjectScript(phScriptedObjectId(_componentsSnapshot, index));
}

void PhPropertyModel::reassignComponentScript(int index) {
  reassignObjectScript(phScriptedObjectId(_componentsSnapshot, index));
}

// Point the slot at another script.
//
// The values authored against the old class stay on the object -- they are its
// data, not the class's -- so a class that declares the same members finds them
// again. That is the whole point: a script whose file was deleted is repaired
// here, where removing the component and adding another would take everything
// the author had set with it.
void PhPropertyModel::reassignObjectScript(const QString &objectId) {
  auto &assets = PhEditor::engine().getSubsystem<PhAssetServer>();
  auto &scripting = PhEditor::engine().getSubsystem<PhScriptingServer>();
  if (objectId.isEmpty())
    return;

  const QString assetsRoot =
      QString::fromStdString(PhFilePath::toUtf8(PhFilePath::assetsRoot()));
  const QString chosen = PhEditor::instance().pickPath(
      QStringLiteral("open"), tr("Reassign Script"), tr("Scripts (*.py *.cs)"),
      assetsRoot);
  if (chosen.isEmpty())
    return;

  auto script = std::dynamic_pointer_cast<PhScriptResource>(
      assets.openAsset(chosen.toStdString()));
  if (!script) {
    PhEditor::instance().warn(
        tr("Reassign Script"),
        tr("That file is not a script asset of this project."));
    return;
  }

  const std::vector<PhScriptClass> classes = scripting.classesOfScript(script);
  if (classes.empty()) {
    const std::string why = scripting.scriptDiagnostic(script);
    PhEditor::instance().warn(
        tr("Reassign Script"),
        why.empty() ? tr("That script declares no class the engine can host.")
                    : QString::fromStdString(why));
    return;
  }

  // Which class, when the file publishes more than one. Asked rather than
  // guessed, the same way a drop asks.
  std::string className = classes.front().name;
  if (classes.size() > 1) {
    QMenu menu(qobject_cast<QWidget *>(parent()));
    for (const PhScriptClass &cls : classes)
      menu.addAction(QString::fromStdString(cls.name));
    QAction *picked = menu.exec(QCursor::pos());
    if (!picked)
      return;
    className = picked->text().toStdString();
  }

  const std::string id = objectId.toStdString();
  QPointer<PhPropertyModel> guard(this);
  postSceneMutationTask(
      _sceneId,
      [id, script, className](PhScene &) {
        PhObject *object = PhObjectRegistry::find(id).get();
        if (!object)
          return;
        PhScriptHost &host = PhScriptHost::ensure(*object);
        host.setScriptAsset(PhRef<PhScriptResource>(script));
        host.setScriptClass(className);
        object->reloadScript();
      },
      [guard] {
        if (guard)
          guard->emitNodeChanged();
      });
}

void PhPropertyModel::removeObjectScript(const QString &objectId) {
  const std::string id = objectId.toStdString();
  if (id.empty())
    return;

  QPointer<PhPropertyModel> guard(this);
  postSceneMutationTask(
      _sceneId,
      [id](PhScene &) {
        PhObject *object = PhObjectRegistry::find(id).get();
        if (!object)
          return;
        // The source, not just the instance: the object goes back to being an
        // ordinary component of its own type, and its class is nobody's now.
        PhScriptHost &host = PhScriptHost::ensure(*object);
        host.setScriptSource({});
        host.unload();
      },
      [guard] {
        if (guard)
          guard->emitNodeChanged();
      });
}

void PhPropertyModel::runScriptResource() {
  auto script = std::dynamic_pointer_cast<PhScriptResource>(_resource);
  if (!script)
    return;

  const PhScriptResult result = script->run();
  _scriptRunStatus =
      result.success ? QStringLiteral("ok") : QStringLiteral("error");
  _scriptRunOutput = QString::fromStdString(result.output);
  _scriptRunValue =
      QString::fromStdString(scriptValueDisplayText(result.value));
  _scriptRunError = QString::fromStdString(result.error);
  if (!result.diagnostic.empty()) {
    if (!_scriptRunError.isEmpty())
      _scriptRunError += QStringLiteral("\n");
    _scriptRunError += QString::fromStdString(result.diagnostic);
  }
  emit scriptRunResultChanged();
}

void PhPropertyModel::runScriptResourceWithCode(const QString &code) {
  auto script = std::dynamic_pointer_cast<PhScriptResource>(_resource);
  if (!script)
    return;
  if (script->text() != code.toStdString()) {
    script->setText(code.toStdString());
    refreshFromResourceLocalEdit();
  }
  runScriptResource();
}

QVariantList PhPropertyModel::completeScriptResource(const QString &code,
                                                     int cursor) const {
  QVariantList items;
  auto script = std::dynamic_pointer_cast<PhScriptResource>(_resource);
  if (!script)
    return items;

  auto &server = PhEditor::engine().getSubsystem<PhScriptingServer>();

  const PhScriptCompletionResult result =
      server.complete(code.toStdString(), script->language(), cursor);
  if (!result.success)
    return items;

  for (const PhScriptCompletion &item : result.items) {
    QVariantMap data;
    data.insert(QStringLiteral("text"), QString::fromStdString(item.text));
    data.insert(QStringLiteral("display"),
                QString::fromStdString(item.display));
    data.insert(QStringLiteral("detail"), QString::fromStdString(item.detail));
    data.insert(QStringLiteral("kind"), QString::fromStdString(item.kind));
    data.insert(QStringLiteral("replacementStart"),
                static_cast<qlonglong>(item.replacementStart));
    data.insert(QStringLiteral("replacementEnd"),
                static_cast<qlonglong>(item.replacementEnd));
    items.push_back(data);
  }
  return items;
}

QString PhPropertyModel::name() const {
  return !_nodeId.empty() ? _nodeNameSnapshot : QString();
}

bool PhPropertyModel::active() const {
  return !_nodeId.empty() ? _nodeActiveSnapshot : false;
}

QString PhPropertyModel::tag() const {
  return !_nodeId.empty() ? _nodeTagSnapshot : QString();
}

void PhPropertyModel::setTransformProperty(const QString &name,
                                           const QVariant &value) {
  if (_nodeId.empty() || !hasSceneId(_sceneId))
    return;
  auto runtime = runtimeForSceneId(_sceneId);
  if (!runtime)
    return;
  const std::string nodeId = _nodeId;
  postEdit(
      runtime, editSessionIdFor(_sceneId),
      [nodeId](PhScene &scene) { return findSceneObjectById(scene, nodeId); },
      [propertyName = name.toStdString(),
       value = phPlainQmlValue(value)](PhObject *object) {
        return phMakeValueEdit(object, propertyName, value);
      });
  refreshAfterRuntimePropertyEdit(runtime, [this] { refreshFromLocalEdit(); });
}

QVariantList PhPropertyModel::transformRows() const {
  return _transformRowsSnapshot;
}

namespace {

// One line of a PhMeta::OptionsMethod list. A line is either a bare value,
// shown as itself, or "value\tlabel": what is stored apart from what is shown
// -- an id under a name, so two things of one name stay two choices and a
// rename does not change what was chosen.
void appendOption(const QString &line, QVariantList &options,
                  QVariantList &labels) {
  const qsizetype tab = line.indexOf('\t');
  if (tab < 0) {
    options.append(line);
    labels.append(line);
    return;
  }
  options.append(line.left(tab));
  labels.append(line.mid(tab + 1));
}

// The choices of an OptionsMethod on a row: what is stored, and what is shown.
// False without any.
bool applyOptions(QVariantMap &pm, const std::string &listed) {
  QVariantList options;
  QVariantList labels;
  for (const QString &line :
       QString::fromStdString(listed).split('\n', Qt::SkipEmptyParts))
    appendOption(line, options, labels);
  if (options.isEmpty())
    return false;
  pm["options"] = options;
  pm["optionLabels"] = labels;
  return true;
}

// The choices a resource reference offers when its object says which fit
// (PhMeta::OptionsMethod): the candidates the picker lists and drops are
// checked against, and what the empty reference means -- the line with no id
// ("\tDefault (...)") -- shown in place of "None".
void applyRefOptions(QVariantMap &pm, const std::string &listed) {
  QVariantList candidates;
  QVariantList ids;
  for (const auto &line :
       QString::fromStdString(listed).split('\n', Qt::SkipEmptyParts)) {
    QVariantList id;
    QVariantList label;
    appendOption(line, id, label);
    if (id[0].toString().isEmpty()) {
      pm["emptyName"] = label[0];
      continue;
    }
    candidates.append(QVariantMap{{"id", id[0]}, {"name", label[0]}});
    ids.append(id[0]);
  }
  pm["candidates"] = candidates;
  pm["candidateIds"] = ids;
}

// Map a container's element std::type_info to the editor "kind" string used by
// the QML list editor. Empty when the element is not a directly-editable scalar
// (the list then renders read-only). Mirrors phVariantTypeName's scalar set.

// The editor a property gets when it has no value yet, from what it says it is.
//
// Matched against the registry rather than by type name: a primitive is
// registered under its demangled name, which is "long" for int64_t here and
// something else again on another compiler.
QString phDeclaredTypeName(const PhPropertyInfo *prop) {
  const PhTypeInfo *type = prop ? prop->type() : nullptr;
  if (!type)
    return {};
  if (type == PhTypeRegistry::getType<bool>())
    return "bool";
  if (type == PhTypeRegistry::getType<float>())
    return "float";
  if (type == PhTypeRegistry::getType<double>())
    return "double";
  if (type == PhTypeRegistry::getType<std::string>())
    return "string";
  // Everything integral the inspector edits with one number field.
  for (const PhTypeInfo *integral :
       {PhTypeRegistry::getType<int8_t>(), PhTypeRegistry::getType<int16_t>(),
        PhTypeRegistry::getType<int32_t>(), PhTypeRegistry::getType<int64_t>(),
        PhTypeRegistry::getType<uint8_t>(), PhTypeRegistry::getType<uint16_t>(),
        PhTypeRegistry::getType<uint32_t>(),
        PhTypeRegistry::getType<uint64_t>()})
    if (type == integral)
      return "int";
  return QString::fromStdString(type->name());
}

// One spelling of a matrix cell, used by both directions of the conversion and
// by the field that edits them.
QString phMatrixCellKey(int row, int col) {
  return QStringLiteral("m%1%2").arg(row).arg(col);
}

// A square matrix, cell by cell. Written once over the side length rather than
// three times: nothing about carrying one across depends on how big it is.
template <typename Matrix, int N>
QVariantMap phMatrixToMap(const PhVariant &v) {
  QVariantMap cells;
  auto ptr = v.getAs<Matrix>();
  if (!ptr)
    return cells;
  for (int row = 0; row < N; ++row)
    for (int col = 0; col < N; ++col)
      cells[phMatrixCellKey(row, col)] = (*ptr)(row, col);
  return cells;
}

// The edited cells merged onto what is already there, so one cell commits as
// itself the way one channel of a vector does.
template <typename Matrix, int N>
std::shared_ptr<Matrix> phMatrixFromMap(const PhVariant &current,
                                        const QVariantMap &map) {
  auto made = std::make_shared<Matrix>();
  if (auto p = current.getAs<Matrix>())
    *made = *p;
  for (int row = 0; row < N; ++row)
    for (int col = 0; col < N; ++col) {
      const QString key = phMatrixCellKey(row, col);
      if (map.contains(key))
        (*made)(row, col) = map.value(key).toFloat();
    }
  return made;
}

// A value made of lists of values, which its editor sends back whole. It
// crosses as the engine's own JSON of it, both ways.
static bool isShapedValue(const std::type_info &type) {
  return type == typeid(PhAnimationChannel) || type == typeid(PhGradient) ||
         type == typeid(PhAudioFilterCurve);
}

// What a member of a struct reads as -- itself, in place -- as the value it is.
// Good for as long as the struct is.
static PhVariant asValue(const PhVariant &member) {
  return PhVariant::fromSharedPtr(
      std::shared_ptr<void>(std::shared_ptr<void>(), member.rawPtr()),
      &member.typeInfo());
}

QString phVariantTypeName(const PhVariant &v) {
  using VT = PhVariant::ValueType;
  switch (v.valueType()) {
  case VT::BOOL:
    return "bool";
  case VT::FLOAT:
    return "float";
  case VT::DOUBLE:
    return "double";
  case VT::INT8:
  case VT::INT16:
  case VT::INT32:
  case VT::INT64:
  case VT::UINT8:
  case VT::UINT16:
  case VT::UINT32:
  case VT::UINT64:
    return "int";
  case VT::STRING:
    return "string";
  case VT::OBJECT_SHARED:
  case VT::OBJECT_RAW: {
    const auto &ti = v.typeInfo();
    if (ti == typeid(PhColor))
      return "Color";
    if (ti == typeid(PhVector2f))
      return "Vector2f";
    if (ti == typeid(PhVector3f))
      return "Vector3f";
    if (ti == typeid(PhVector4f))
      return "Vector4f";
    if (ti == typeid(PhVector2i))
      return "Vector2i";
    if (ti == typeid(PhVector3i))
      return "Vector3i";
    if (ti == typeid(PhVector4i))
      return "Vector4i";
    if (ti == typeid(PhQuaternionf))
      return "Quaternionf";
    if (ti == typeid(PhMatrix2f))
      return "Matrix2f";
    if (ti == typeid(PhMatrix3f))
      return "Matrix3f";
    if (ti == typeid(PhMatrix4f))
      return "Matrix4f";
    if (ti == typeid(PhDiagnostic))
      return "Diagnostic";
    if (ti == typeid(PhAnimationChannel))
      return "AnimationChannel";
    if (ti == typeid(PhGradient))
      return "Gradient";
    if (ti == typeid(PhAudioFilterCurve))
      return "FilterCurve";
    return "object";
  }
  default:
    return "unknown";
  }
}

QVariantList phEnumValues(const PhEnumInfo *enumInfo) {
  QVariantList values;
  if (!enumInfo) {
    return values;
  }

  for (const auto &enumValue : enumInfo->values()) {
    QVariantMap entry;
    entry["name"] = QString::fromStdString(enumValue.name());
    entry["value"] = static_cast<qlonglong>(enumValue.value());
    values.append(entry);
  }
  return values;
}

QVariant phVariantToQVariant(const PhVariant &v) {
  using VT = PhVariant::ValueType;
  switch (v.valueType()) {
  case VT::BOOL:
    return QVariant(v.toBool());
  case VT::FLOAT:
    return QVariant(v.toFloat());
  case VT::DOUBLE:
    return QVariant(v.toDouble());
  case VT::INT8:
  case VT::INT16:
  case VT::INT32:
  case VT::INT64:
  case VT::UINT8:
  case VT::UINT16:
  case VT::UINT32:
  case VT::UINT64:
    return QVariant(static_cast<int>(v.toInteger()));
  case VT::STRING:
    return QVariant(QString::fromStdString(v.toString()));
  case VT::OBJECT_RAW:
    return v.rawPtr() ? phVariantToQVariant(asValue(v)) : QVariant();
  case VT::OBJECT_SHARED: {
    const auto &ti = v.typeInfo();
    if (ti == typeid(PhColor)) {
      if (auto ptr = v.getAs<PhColor>()) {
        QVariantMap m;
        m["r"] = ptr->r;
        m["g"] = ptr->g;
        m["b"] = ptr->b;
        m["a"] = ptr->a;
        return m;
      }
    }
    if (ti == typeid(PhVector2f)) {
      if (auto ptr = v.getAs<PhVector2f>()) {
        QVariantMap m;
        m["x"] = ptr->x();
        m["y"] = ptr->y();
        return m;
      }
    }
    if (ti == typeid(PhVector3f)) {
      if (auto ptr = v.getAs<PhVector3f>()) {
        QVariantMap m;
        m["x"] = ptr->x();
        m["y"] = ptr->y();
        m["z"] = ptr->z();
        return m;
      }
    }
    if (ti == typeid(PhVector4f)) {
      if (auto ptr = v.getAs<PhVector4f>()) {
        QVariantMap m;
        m["x"] = ptr->x();
        m["y"] = ptr->y();
        m["z"] = ptr->z();
        m["w"] = ptr->w();
        return m;
      }
    }
    if (ti == typeid(PhQuaternionf)) {
      if (auto ptr = v.getAs<PhQuaternionf>()) {
        QVariantMap m;
        m["x"] = ptr->x();
        m["y"] = ptr->y();
        m["z"] = ptr->z();
        m["w"] = ptr->w();
        return m;
      }
    }
    if (ti == typeid(PhDiagnostic)) {
      if (auto ptr = v.getAs<PhDiagnostic>()) {
        static const char *kSeverity[] = {"Ok", "Info", "Warning", "Error"};
        QVariantMap m;
        m["severity"] = QString(kSeverity[static_cast<int>(ptr->severity)]);
        m["message"] = QString::fromStdString(ptr->message);
        QVariantList actions;
        for (const std::string &action : ptr->actions)
          actions.append(QString::fromStdString(action));
        m["actions"] = actions;
        return m;
      }
    }
    if (isShapedValue(ti))
      return QJsonDocument::fromJson(
                 QByteArray::fromStdString(PhReflectionRpc::toJson(v).toJson()))
          .toVariant();
    // Keyed per cell rather than a flat list, so an edited cell commits as
    // itself and the rest is merged from what is already there.
    if (ti == typeid(PhMatrix2f))
      return phMatrixToMap<PhMatrix2f, 2>(v);
    if (ti == typeid(PhMatrix3f))
      return phMatrixToMap<PhMatrix3f, 3>(v);
    if (ti == typeid(PhMatrix4f))
      return phMatrixToMap<PhMatrix4f, 4>(v);
    if (ti == typeid(PhVector2i)) {
      if (auto ptr = v.getAs<PhVector2i>()) {
        QVariantMap m;
        m["x"] = ptr->x();
        m["y"] = ptr->y();
        return m;
      }
    }
    if (ti == typeid(PhVector3i)) {
      if (auto ptr = v.getAs<PhVector3i>()) {
        QVariantMap m;
        m["x"] = ptr->x();
        m["y"] = ptr->y();
        m["z"] = ptr->z();
        return m;
      }
    }
    if (ti == typeid(PhVector4i)) {
      if (auto ptr = v.getAs<PhVector4i>()) {
        QVariantMap m;
        m["x"] = ptr->x();
        m["y"] = ptr->y();
        m["z"] = ptr->z();
        m["w"] = ptr->w();
        return m;
      }
    }
    return QVariant();
  }
  default:
    return QVariant();
  }
}

QVariantMap phPropertyMetadata(const PhPropertyInfo *prop) {
  QVariantMap meta;
  for (const auto &[name, value] : prop->metadata())
    meta[QString::fromStdString(name)] = phVariantToQVariant(value);
  // Asked for each time: a plugin that comes or goes changes what is read.
  if (const std::string codecs = prop->meta(PhMeta::PathCodecs);
      !codecs.empty())
    meta["pathFilter"] = QString::fromStdString(
        prop->meta(PhMeta::PathFilter) + " (" + PhCodecPatterns(codecs) + ")");
  if (!meta.contains("editorVisible"))
    meta["editorVisible"] = true;
  return meta;
}

// Whether a row is shown: the unconditional PhMeta::EditorVisible, then the
// conditional PhMeta::EditorVisibleWhen, which names another property on the
// same object and shows the row while that one answers yes (true, or equal to
// PhMeta::EditorVisibleEquals when an expected value is given).
//
// The named property is looked up rather than evaluated here, so both callers
// below reach it the way they already reach every other value -- live through
// the type, or mirrored in a runtime's published directory -- and neither has
// to touch a scene object off its owning thread. A condition naming something
// that is not there hides the row: a row whose visibility nobody can decide is
// the row not to show.
//
// The condition has to be declared on the same type as the row it governs, and
// both lookups below are restricted to that type so they agree. Rows are per
// type here -- a base class contributes its own section -- so a directory entry
// mirrors one type's values and has nothing to answer a base class's name
// with. Reaching further live would make the panel and the published directory
// disagree, and only for the threaded one, which is the one nobody tests by
// hand.
template <typename PropertyValueLookup>
bool phPropertyEditorVisible(const PhPropertyInfo *property,
                             PropertyValueLookup &&lookup) {
  if (!property->meta(PhMeta::EditorVisible))
    return false;

  const std::string condition = property->meta(PhMeta::EditorVisibleWhen);
  if (condition.empty())
    return true;

  const PhVariant value = lookup(condition);
  if (!value.isValid())
    return false;

  const PhVariant expected = property->meta(PhMeta::EditorVisibleEquals);
  if (expected.isValid())
    return value == expected;
  return value.isBool() && value.toBool();
}

// The value of the property named by PhMeta::WidgetSource, resolved into the
// row so a widget can be told what it depends on instead of reaching for a
// sibling itself: a pin picker needs the device whose pins it should list.
//
// Same lookup as the visibility condition above, for the same reason -- live
// through the type, or mirrored in a runtime's published directory, and never
// a scene object touched off its owning thread. Invalid when nothing is
// declared, which is every row but a handful.
template <typename PropertyValueLookup>
QVariant phWidgetSourceValue(const PhPropertyInfo *property,
                             PropertyValueLookup &&lookup) {
  const std::string source = property->meta(PhMeta::WidgetSource);
  return source.empty() ? QVariant() : phVariantToQVariant(lookup(source));
}

// Addressable objects across all registered scenes, for the object-reference
// pickers of graph nodes (which reference scene objects by id). Mirrors the
// graph editor's own target enumeration so both panels offer the same choices.
struct SceneObjectRef {
  std::string id;
  std::string label;
};
std::vector<SceneObjectRef>
collectSceneObjectRefs(const PhTypeInfo *kind = nullptr) {
  std::vector<SceneObjectRef> out;
  auto &ss = PhEditor::engine().getSubsystem<PhSceneServer>();
  for (const auto &sceneInfo : ss.sceneInfos()) {
    // Scenes are registered by asset path; show a friendly file name instead.
    const QString rawName = QString::fromStdString(sceneInfo.name);
    const QString base = QFileInfo(rawName).completeBaseName();
    const QString prefix = base.isEmpty() ? rawName : base;
    auto runtime = ss.findRuntimeForSceneId(sceneInfo.id);
    if (!runtime)
      continue;
    auto directory = runtime->latestObjectDirectory();
    if (!directory)
      continue;
    for (const auto &entry : directory->objects) {
      // The editor's own: its camera, its grid.
      if (entry.hiddenInHierarchy)
        continue;
      if (kind) {
        const auto *type = PhTypeRegistry::findType(entry.typeName);
        if (!type || !type->isDerivedFrom(kind))
          continue;
      }
      const QString label =
          prefix + " / " + QString::fromStdString(entry.name) + " (" +
          phDisplayTypeName(QString::fromStdString(entry.typeName)) + ")";
      out.push_back({entry.id, label.toStdString()});
    }
  }
  return out;
}

// Friendly name for a scene-object reference stored as a bare id ("" -> None).
// A target outside every scene is a resource -- a Transport node playing a
// media texture on a material -- so it is named the way a resource field
// names it.
QString objectRefDisplayName(const std::string &id) {
  if (id.empty())
    return QString("None");
  for (const auto &ref : collectSceneObjectRefs())
    if (ref.id == id)
      return QString::fromStdString(ref.label);
  if (auto resource =
          PhEditor::engine().getSubsystem<PhResourceServer>().findById(id)) {
    if (!resource->name().empty())
      return QString::fromStdString(resource->name());
    if (const auto *asset =
            PhEditor::engine().getSubsystem<PhAssetServer>().findById(id);
        asset && !asset->originalName.empty())
      return QString::fromStdString(asset->originalName);
    if (auto *type = resource->typeInfo())
      return phDisplayTypeName(QString::fromStdString(type->name()));
  }
  return QString::fromStdString(id); // referent not currently addressable
}

// Settable property names of a scene object, by id — the choices for a graph
// node's "property" reference (which selects a property of its target object).
QVariantList objectEditablePropertyNames(const std::string &targetId) {
  QVariantList out;
  if (targetId.empty())
    return out;
  auto &ss = PhEditor::engine().getSubsystem<PhSceneServer>();
  for (const auto &sceneInfo : ss.sceneInfos()) {
    auto runtime = ss.findRuntimeForSceneId(sceneInfo.id);
    if (!runtime)
      continue;
    auto directory = runtime->latestObjectDirectory();
    if (!directory)
      continue;
    if (auto *entry = directory->findObject(targetId)) {
      for (const auto &prop : entry->editableProperties)
        out.append(QString::fromStdString(prop));
      return out;
    }
  }
  return out;
}

bool isGraphRef(const PhPropertyInfo *prop) {
  return !prop->meta(PhMeta::Ref).empty();
}

PhObject *objectFromRefVariant(const PhVariant &v);

// What a reference, or one row of a list of them, shows. One to a resource
// holds it; one to a scene's object holds its id, because an object survives
// neither a save nor the reload that rebuilds it.
QVariantMap heldReference(const PhVariant &element) {
  QVariantMap row;
  if (element.isString()) {
    const std::string &id = element.toString();
    row["id"] = QString::fromStdString(id);
    row["name"] = id.empty() ? QString("None") : objectRefDisplayName(id);
    return row;
  }
  if (auto *object = objectFromRefVariant(element)) {
    const std::string &id = object->id();
    const std::string &name = object->name();
    row["id"] = QString::fromStdString(id);
    row["name"] = QString::fromStdString(name.empty() ? id : name);
    return row;
  }
  row["id"] = QString();
  row["name"] = QString("None");
  return row;
}

// What a row of a list shows: its value, or the rows of its own properties.
QVariant listRowValue(const QString &kind, const PhVariant &element) {
  if (kind != "record")
    return phVariantToQVariant(element);
  void *record = element.isRawRef()      ? element.rawPtr()
                 : element.isObjectRef() ? element.objectRef().get()
                                         : nullptr;
  PhTypeInfo *type =
      record ? PhTypeRegistry::findType(&element.typeInfo()) : nullptr;
  return type ? QVariant(phReflectedPropertiesFor(record, type)) : QVariant();
}

// Whether a component's property holds an object id rather than a resource
// reference. Read from reflection through the snapshot's type name, so it needs
// neither the live object nor its runtime thread.
// The same question for a list's elements, answered from the snapshot.
bool isObjectRefListProperty(const QVariantList &components, int index,
                             const QString &propName) {
  if (index < 0 || index >= components.size())
    return false;
  auto *type = PhTypeRegistry::findType(
      components.at(index).toMap().value("typeName").toString().toStdString());
  return type && phIsObjectRefElement(type->resolveProperty(
                     propName.toStdString(), nullptr, nullptr));
}

bool isObjectRefProperty(const QVariantList &components, int index,
                         const QString &propName) {
  if (index < 0 || index >= components.size())
    return false;
  if (propName.startsWith(QLatin1StringView(kMemberRow)))
    return true;
  auto *type = PhTypeRegistry::findType(
      components.at(index).toMap().value("typeName").toString().toStdString());
  const auto *prop =
      type ? type->resolveProperty(propName.toStdString(), nullptr, nullptr)
           : nullptr;
  return phIsObjectRef(prop);
}

// A graph-node reference property (("ref", ...)) whose value is a bare string.
// An object ref becomes a scene-object picker; a property ref becomes a name
// picker over the chosen target's settable properties (objectRefId).
//
// An object ref that also declares a PhMeta::OptionsMethod takes its choices
// from it rather than from every object of every scene: the object knows which
// ones fit (a camera, a canvas that would not loop). `options` is that method's
// result, "id\tlabel" per line, or null when there is none.
void fillGraphRefProperty(QVariantMap &pm, const PhPropertyInfo *prop,
                          const std::string &value,
                          const std::string &objectRefId,
                          const std::string *options = nullptr) {
  // The stored id is an implementation detail of the reference UI, so drop a
  // trailing "Id" for display (targetId -> target).
  QString label = QString::fromStdString(prop->name());
  if (label.endsWith("Id"))
    label.chop(2);
  pm["label"] = label;

  if (prop->meta(PhMeta::Ref) == "object") {
    pm["typeName"] = QString("ref");
    pm["refTypeName"] = QString("Object");
    pm["value"] = QString::fromStdString(value);
    pm["valueName"] = objectRefDisplayName(value);
    if (options) {
      QVariantList candidates;
      QVariantList ids;
      QVariantList labels;
      for (const auto &line :
           QString::fromStdString(*options).split('\n', Qt::SkipEmptyParts))
        appendOption(line, ids, labels);
      for (qsizetype i = 0; i < ids.size(); ++i) {
        candidates.append(QVariantMap{{"id", ids[i]}, {"name", labels[i]}});
        if (ids[i].toString().toStdString() == value)
          pm["valueName"] = labels[i];
      }
      pm["candidates"] = candidates;
      pm["candidateIds"] = ids;
    }
  } else { // "property"
    pm["typeName"] = QString("stringOptions");
    pm["value"] = QString::fromStdString(value);
    pm["options"] = objectEditablePropertyNames(objectRefId);
  }
}

// The live object a refType property value points at. A PhRef getter yields a
// raw-pointer variant (the resolved object), which objectRef() -- built for
// shared/weak holders -- does not read; fall back to the raw pointer so an
// object reference (a joint on a coupling, say) shows its target rather than
// "None".
PhObject *objectFromRefVariant(const PhVariant &v) {
  if (auto sp = v.objectRef())
    return static_cast<PhObject *>(sp.get());
  if (v.isRawRef())
    return static_cast<PhObject *>(v.rawPtr());
  return nullptr;
}

// The id stored in this type's ("ref","object") property, if any — the target
// whose properties a sibling ("ref","property") picker should list.
std::string objectRefTargetId(void *object, PhTypeInfo *typeInfo) {
  for (size_t i = 0; i < typeInfo->propertyCount(); ++i) {
    auto *p = typeInfo->getPropertyAt(i);
    if (phIsObjectRef(p)) {
      auto v = p->getValue(object);
      return v.isString() ? v.toString() : std::string{};
    }
  }
  return {};
}

std::string objectRefTargetId(const PhSceneObjectDirectoryEntry &entry,
                              PhTypeInfo *typeInfo) {
  for (size_t i = 0; i < typeInfo->propertyCount(); ++i) {
    auto *p = typeInfo->getPropertyAt(i);
    if (phIsObjectRef(p)) {
      auto it = entry.propertyValues.find(p->name());
      if (it != entry.propertyValues.end() && it->second.isString())
        return it->second.toString();
    }
  }
  return {};
}

const PhSceneResourceReference *
resourceReferenceFor(const PhSceneObjectDirectoryEntry &entry,
                     std::string_view propertyName, int elementIndex = -1) {
  const auto it = std::find_if(
      entry.resourceReferences.begin(), entry.resourceReferences.end(),
      [propertyName, elementIndex](const PhSceneResourceReference &ref) {
        return ref.propertyName == propertyName &&
               ref.elementIndex == elementIndex;
      });
  return it == entry.resourceReferences.end() ? nullptr : &*it;
}

// The reflected type a row edits, as its tooltip names it: what the property
// is declared as, not which editor draws it. An enum is its enum, a reference
// the type it refers to, a container what it holds.
QString phRowTypeLabel(const QVariantMap &row, const PhPropertyInfo *prop) {
  const QString kind = row.value("typeName").toString();
  if (kind == "enum")
    return row.value("enumName").toString();
  if (kind == "ref")
    return row.value("refTypeName").toString();
  if (kind == "list") {
    const QString element = row.value("elementKind").toString() == "ref"
                                ? row.value("refTypeName").toString()
                                : row.value("elementKind").toString();
    // A map's rows are named, and the panel edits the names as strings.
    if (row.value("keyed").toBool())
      return element.isEmpty() ? QString("Map")
                               : QStringLiteral("Map<string, %1>").arg(element);
    return element.isEmpty() ? QString("List")
                             : QStringLiteral("List<%1>").arg(element);
  }
  QString declared = phDeclaredTypeName(prop);
  if (declared.isEmpty())
    declared = kind == "stringOptions" ? QString("string") : kind;
  // The unit a number is in (PhMeta::Unit): what a script writes it in.
  if (const std::string unit = prop ? prop->meta(PhMeta::Unit) : "";
      !unit.empty())
    declared += QStringLiteral(" (%1)").arg(QString::fromStdString(unit));
  return declared;
}

// Every row says its type, so the panel and the graph canvas name it the same.
void phLabelRowTypes(QVariantList &rows, PhTypeInfo *typeInfo) {
  for (auto &row : rows) {
    QVariantMap pm = row.toMap();
    if (pm.contains("typeLabel"))
      continue;
    pm["typeLabel"] = phRowTypeLabel(
        pm, typeInfo->findProperty(pm.value("name").toString().toStdString()));
    row = pm;
  }
}

// Any of the project's, by name; what is stored is the id, as a wire has it.
void offerAssets(QVariantMap &row) {
  const auto &assets = PhEditor::engine().getSubsystem<PhAssetServer>();
  QVariantList ids{QString()};
  QVariantList names{QObject::tr("None")};
  for (const std::string &path : assets.assetPaths())
    if (const PhAsset *asset = assets.findByPath(path)) {
      ids.append(QString::fromStdString(asset->id));
      names.append(QFileInfo(QString::fromStdString(path)).completeBaseName());
    }
  row["typeName"] = QStringLiteral("stringOptions");
  row["options"] = ids;
  row["optionLabels"] = names;
}

// The nodes of every open scene, for a value that names one by its id.
void offerNodes(QVariantMap &row, const QString &value, const QString &unset) {
  QVariantList candidates;
  QVariantList ids;
  row["valueName"] = value.isEmpty() ? QStringLiteral("None") : value;
  for (const auto &ref :
       collectSceneObjectRefs(PhTypeRegistry::getType<PhSceneNode>())) {
    const QString id = QString::fromStdString(ref.id);
    const QString name = QString::fromStdString(ref.label);
    candidates.append(QVariantMap{{"id", id}, {"name", name}});
    ids.append(id);
    if (id == value)
      row["valueName"] = name;
  }
  row["typeName"] = QStringLiteral("ref");
  row["refTypeName"] = QStringLiteral("SceneNode");
  row["value"] = value;
  row["emptyName"] = unset;
  row["candidates"] = candidates;
  row["candidateIds"] = ids;
}

// Whether a value of this pin type is one to type or to choose: not a
// picture, nor a sound.
bool isTypedKind(const std::string &kind) {
  static const std::unordered_set<std::string_view> kTyped = {
      "number", "channels", "bool", "string", "text",
      "json",   "asset",    "node", "any"};
  return kTyped.contains(kind);
}

// Channels, or as many as a shader's pin takes, of which one number is typed
// for all.
bool isNumberKind(std::string_view kind) {
  return kind == "number" || kind == "float" || kind == "floatN" ||
         kind == "channels";
}

// The names a shader graph's vectors and colours have their numbers by in a
// row's value; empty for a kind that is no list of numbers.
std::string_view channelsOf(std::string_view kind) {
  if (kind == "color")
    return "rgba";
  if (kind == "float2" || kind == "vec2")
    return "xy";
  if (kind == "float3" || kind == "vec3")
    return "xyz";
  if (kind == "float4")
    return "xyzw";
  return {};
}

// What a value names one of by its id: a texture, a material. Null for any
// other kind.
PhTypeInfo *resourceTypeOf(std::string_view kind) {
  if (kind == "picture")
    return PhTypeRegistry::getType<PhTextureResource>();
  if (kind == "material")
    return PhTypeRegistry::getType<PhMaterial3dResource>();
  return nullptr;
}

// Whether a value a graph declares (PhMeta::Widget "parameters") has a row.
bool isParameterKind(const std::string &kind) {
  return isTypedKind(kind) || isNumberKind(kind) || kind == "choice" ||
         kind == "gradient" || resourceTypeOf(kind) ||
         !channelsOf(kind).empty();
}

QVariantMap channelValues(std::string_view channels, const PhVariant &value) {
  QVariantMap numbers;
  const auto list = value.getAs<std::vector<PhVariant>>();
  for (size_t i = 0; i < channels.size(); ++i)
    numbers[QString(QLatin1Char(channels[i]))] =
        list && i < list->size() && (*list)[i].isNumeric()
            ? (*list)[i].toDouble()
            : 0.0;
  return numbers;
}

QVariantMap gradientValue(const PhVariant &value) {
  QVariantList stops;
  if (const auto gradient = PhGradient::fromPlain(value))
    for (const PhGradientStop &stop : gradient->stops())
      stops.append(QVariantMap{{"position", stop.position},
                               {"color", QVariantMap{{"r", stop.color.r},
                                                     {"g", stop.color.g},
                                                     {"b", stop.color.b},
                                                     {"a", stop.color.a}}}});
  return {{"stops", stops}};
}

// Nothing if it is none.
PhVariant gradientOf(const QVariant &typed) {
  std::vector<PhGradientStop> stops;
  for (const QVariant &each : typed.toMap().value("stops").toList()) {
    const QVariantMap stop = each.toMap(), color = stop.value("color").toMap();
    stops.push_back(
        {stop.value("position").toFloat(),
         PhColor(color.value("r").toFloat(), color.value("g").toFloat(),
                 color.value("b").toFloat(),
                 color.value("a", 1.0f).toFloat())});
  }
  return stops.empty() ? PhVariant() : PhGradient(std::move(stops)).toPlain();
}

// `unset` says what is there without one.
void offerResources(QVariantMap &row, const PhTypeInfo &type, const QString &id,
                    const QString &unset) {
  row["typeName"] = QStringLiteral("ref");
  row["refTypeName"] = QString::fromStdString(type.name());
  row["value"] = id;
  row["valueName"] = objectRefDisplayName(id.toStdString());
  row["emptyName"] = unset;
}

// A row that edits a value of a graph's pin type (PhGraphParameter::type), or
// one a shader graph declares (PhShaderGraphParameter::type).
QVariantMap typedRow(const std::string &rowName, const std::string &name,
                     const std::string &kind, const std::string &description,
                     const PhVariant &value,
                     const QString &unsetNode = QStringLiteral("None")) {
  QVariantMap row;
  row["name"] = QString::fromStdString(rowName);
  row["label"] = QString::fromStdString(name);
  row["typeLabel"] = QString::fromStdString(kind);
  row["readonly"] = false;
  row["meta"] =
      description.empty()
          ? QVariantMap{}
          : QVariantMap{{"description", QString::fromStdString(description)}};
  if (const auto channels = channelsOf(kind); !channels.empty()) {
    row["typeName"] = kind == "color"
                          ? QStringLiteral("Color")
                          : QStringLiteral("Vector%1f").arg(channels.size());
    row["value"] = channelValues(channels, value);
  } else if (isNumberKind(kind)) {
    row["typeName"] = QStringLiteral("double");
    row["value"] = value.isNumeric() ? value.toDouble() : 0.0;
  } else if (kind == "bool") {
    row["typeName"] = QStringLiteral("bool");
    row["value"] = value.isBool() && value.toBool();
  } else if (kind == "gradient") {
    row["typeName"] = QStringLiteral("Gradient");
    row["value"] = gradientValue(value);
  } else {
    row["typeName"] = QStringLiteral("string");
    row["value"] = QString::fromStdString(phValueText(value));
  }
  if (kind == "asset")
    offerAssets(row);
  else if (kind == "node")
    offerNodes(row, row["value"].toString(), unsetNode);
  else if (const PhTypeInfo *type = resourceTypeOf(kind))
    offerResources(row, *type, row["value"].toString(), QObject::tr("None"));
  return row;
}

// What was typed for a value of a pin type; for one that takes anything it is
// JSON when it reads as it, and text otherwise. An edit of a vector may bring
// only the numbers that changed: the others are `current`'s.
PhVariant valueOfKind(const std::string &kind, const QVariant &typed,
                      const PhVariant &current = {}) {
  if (const auto channels = channelsOf(kind); !channels.empty()) {
    QVariantMap numbers = channelValues(channels, current);
    numbers.insert(typed.toMap());
    auto list = std::make_shared<std::vector<PhVariant>>();
    for (const char channel : channels)
      list->emplace_back(
          numbers.value(QString(QLatin1Char(channel))).toDouble());
    return PhVariant(std::move(list));
  }
  if (isNumberKind(kind))
    return PhVariant(typed.toDouble());
  if (kind == "bool")
    return PhVariant(typed.toBool());
  if (kind == "gradient")
    return gradientOf(typed);
  const std::string text = typed.toString().toStdString();
  if (kind == "json" || kind == "any")
    if (auto value = phValueFromJson(text))
      return *value;
  return PhVariant(text);
}

using Members = std::map<std::string, PhVariant>;

std::string memberText(const Members &members, const char *name) {
  const auto found = members.find(name);
  return found != members.end() && found->second.isString()
             ? found->second.toString()
             : std::string();
}

// A row for each input the graph declares (the list PhMeta::WidgetSource
// names), showing the graph's own default until it is given one; for what only
// tells, a row for each member it has.
void appendMemberRows(const PhPropertyInfo *property, const PhVariant &value,
                      const PhVariant &declared, bool readOnly,
                      QVariantList &rows) {
  const std::string prefix = std::string(kMemberRow) + property->name() + "/";
  const auto given = value.getAs<Members>();
  if (const auto list = declared.getAs<std::vector<PhVariant>>()) {
    for (const PhVariant &item : *list) {
      const auto parameter = item.getAs<Members>();
      if (!parameter)
        continue;
      const std::string name = memberText(*parameter, "name");
      const std::string kind = memberText(*parameter, "type");
      if (!isParameterKind(kind))
        continue;
      PhVariant shown;
      if (given && given->contains(name))
        shown = given->at(name);
      else if (parameter->contains("default"))
        shown = parameter->at("default");
      QVariantMap row = typedRow(prefix + name, name, kind,
                                 memberText(*parameter, "description"), shown,
                                 QObject::tr("This node"));
      if (const std::string label = memberText(*parameter, "label");
          !label.empty())
        row["label"] = QString::fromStdString(label);
      if (const std::string empty = memberText(*parameter, "empty");
          resourceTypeOf(kind) && !empty.empty())
        row["emptyName"] = QString::fromStdString(empty);
      if (kind == "choice") {
        // One of the lines of "options", as PhMeta::OptionsMethod has them.
        QVariantList options;
        QVariantList labels;
        for (const QString &line :
             QString::fromStdString(memberText(*parameter, "options"))
                 .split('\n', Qt::SkipEmptyParts))
          appendOption(line, options, labels);
        row["typeName"] = QStringLiteral("stringOptions");
        row["options"] = options;
        row["optionLabels"] = labels;
      }
      row["readonly"] = readOnly;
      if (parameter->contains("min") && parameter->contains("max")) {
        QVariantMap meta = row["meta"].toMap();
        meta["min"] = parameter->at("min").toDouble();
        meta["max"] = parameter->at("max").toDouble();
        meta["widget"] = QStringLiteral("slider");
        row["meta"] = meta;
      }
      // A number that is one of a few, by their names.
      if (const auto found = parameter->find("choices");
          found != parameter->end())
        if (const auto choices =
                found->second.getAs<std::vector<PhVariant>>()) {
          QVariantList offered;
          for (const PhVariant &choice : *choices)
            if (const auto fields = choice.getAs<Members>();
                fields && fields->contains("value"))
              offered.append(QVariantMap{
                  {"name", QString::fromStdString(memberText(*fields, "name"))},
                  {"value", fields->at("value").toDouble()}});
          row["typeName"] = QStringLiteral("enum");
          row["enumValues"] = offered;
        }
      // One that belongs to a member of another property goes under it.
      qsizetype place = rows.size();
      if (const std::string after = memberText(*parameter, "after");
          !after.empty()) {
        const QString above =
            QString::fromStdString(std::string(kMemberRow) + after);
        for (qsizetype i = 0; i < rows.size(); ++i)
          if (rows[i].toMap().value("name").toString() == above)
            place = i + 1;
      }
      rows.insert(place, row);
    }
    return;
  }
  if (!given)
    return;
  for (const auto &[name, member] : *given) {
    QVariantMap row;
    row["name"] = QString::fromStdString(prefix + name);
    row["label"] = QString::fromStdString(name);
    row["typeName"] = QStringLiteral("string");
    row["typeLabel"] =
        member.isValid() ? phVariantTypeName(member) : QStringLiteral("any");
    row["readonly"] = true;
    row["meta"] = QVariantMap{};
    const QString text = phPortValueText(member);
    // An id on the wire says nothing to a person; what it names does.
    row["value"] = QUuid::fromString(text).isNull()
                       ? text
                       : objectRefDisplayName(text.toStdString());
    rows.append(row);
  }
}

// The edit of the property a member row is of, with that member changed.
// Nothing, as text taken away, leaves the member out: the graph's own default
// again. `dropped` is what was put on the row, if it was not chosen from its
// list.
std::optional<PhScenePropertyEdit>
makeMemberEdit(PhObject *object, std::string_view row, const QVariant &typed,
               const PhResource *dropped = nullptr) {
  row.remove_prefix(kMemberRow.size());
  const size_t slash = row.find('/');
  if (!object || slash == std::string_view::npos)
    return std::nullopt;
  const std::string propertyName(row.substr(0, slash));
  const std::string name(row.substr(slash + 1));
  auto *type = object->typeInfo();
  void *owner = object;
  const auto *property = type->resolveProperty(propertyName, object, &owner);
  if (!property || property->isReadOnly())
    return std::nullopt;
  std::string kind;
  PhVariant current; // the graph's own default, until one is given
  void *sourceOwner = object;
  if (const auto *source = type->resolveProperty(
          property->meta(PhMeta::WidgetSource), object, &sourceOwner))
    if (const auto list =
            source->getValue(sourceOwner).getAs<std::vector<PhVariant>>())
      for (const PhVariant &item : *list)
        if (const auto parameter = item.getAs<Members>();
            parameter && memberText(*parameter, "name") == name) {
          kind = memberText(*parameter, "type");
          if (parameter->contains("default"))
            current = parameter->at("default");
        }
  if (kind.empty())
    return std::nullopt;
  const PhTypeInfo *wanted = resourceTypeOf(kind);
  if (dropped && (!wanted || !dropped->typeInfo()->isOfferedFor(wanted)))
    return std::nullopt;
  const auto given = property->getValue(owner).getAs<Members>();
  auto changed = std::make_shared<Members>(given ? *given : Members());
  if (given && given->contains(name))
    current = given->at(name);
  PhVariant value = valueOfKind(kind, typed, current);
  if (typed.isValid() && !value.isValid())
    return std::nullopt;
  if (!typed.isValid() || (value.isString() && value.toString().empty()))
    changed->erase(name);
  else
    (*changed)[name] = std::move(value);
  return PhScenePropertyEdit{PhRef<PhObject>(object), propertyName,
                             PhVariant(std::move(changed))};
}

} // namespace

namespace {

// A row says which expressions its property has, by the names people gave the
// objects in them: {key, part ("X", empty for all of it), text, link, result,
// error, driving}. The text of a link is what it is linked to.
void appendExpressions(QVariantList &rows,
                       const std::vector<PhSceneObjectExpression> &expressions,
                       const PhExpressionNames &names) {
  for (QVariant &row : rows) {
    QVariantMap fields = row.toMap();
    const std::string name = fields.value("name").toString().toStdString();
    const std::string_view parts =
        fields.value("typeName").toString() == "Color" ? "RGBA" : "XYZW";
    QVariantList mine;
    for (const PhSceneObjectExpression &each : expressions) {
      const PhObjectExpressions::Target target(each.key);
      if (target.property != name)
        continue;
      QVariantMap map;
      map["key"] = QString::fromStdString(each.key);
      map["part"] =
          target.part < 0
              ? QString()
              : QString(QLatin1Char(parts[static_cast<size_t>(target.part)]));
      const auto linked = PhObjectExpressions::linkedTo(each.text);
      map["link"] = linked.has_value();
      map["text"] =
          QString::fromStdString(names.shown(linked ? *linked : each.text));
      map["result"] = phPortValueText(each.result);
      map["error"] = QString::fromStdString(each.error);
      map["driving"] = each.driving;
      mine.append(map);
    }
    if (mine.isEmpty())
      continue;
    fields["expressions"] = mine;
    row = fields;
  }
}

} // namespace

// Single reflection-driven property builder shared by every inspectable object
// (scene, resource, 2D/3D component) and by the settings panel. Produces a
// uniform descriptor list: {name, readonly, meta, typeName, value,
// (enum*/ref*/options)}. Declared in PhReflectedProperties.hpp; it takes a raw
// pointer because not everything reflected is a PhObject -- a settings section
// deliberately is not.
QVariantList phReflectedPropertiesFor(void *object, PhTypeInfo *typeInfo,
                                      bool withOptions) {
  QVariantList props;
  if (!object || !typeInfo) {
    return props;
  }

  // Pre-scan the object-ref target so a sibling "property" ref can list the
  // settable properties of the currently chosen object.
  const std::string objectRefId = objectRefTargetId(object, typeInfo);

  for (size_t i = 0; i < typeInfo->propertyCount(); ++i) {
    auto *prop = typeInfo->getPropertyAt(i);
    const auto siblingValue = [object, typeInfo](std::string_view name) {
      auto *sibling = typeInfo->findProperty(name);
      return sibling ? sibling->getValue(object) : PhVariant();
    };
    if (!phPropertyEditorVisible(prop, siblingValue))
      continue;
    auto val = prop->getValue(object);
    auto *enumInfo = prop->enumInfo();
    const std::string optionsMethod =
        withOptions ? prop->meta(PhMeta::OptionsMethod) : std::string();

    QVariantMap pm;
    pm["name"] = QString::fromStdString(prop->name());
    pm["readonly"] = prop->isReadOnly();
    pm["meta"] = phPropertyMetadata(prop);
    if (prop->meta(PhMeta::Widget) == "parameters") {
      appendMemberRows(prop, val,
                       siblingValue(prop->meta(PhMeta::WidgetSource)),
                       pm["readonly"].toBool(), props);
      continue;
    }
    pm["widgetSource"] = phWidgetSourceValue(prop, siblingValue);

    // Resource reference: serialized as an object id with a friendly name.
    if (const PhTypeInfo *referred = prop->refType()) {
      pm["typeName"] = QString("ref");
      pm["refTypeName"] = QString::fromStdString(referred->name());
      const QVariantMap held = heldReference(val);
      pm["value"] = held["id"];
      pm["valueName"] = held["name"];
      if (!optionsMethod.empty())
        if (auto listed = typeInfo->invoke(optionsMethod, object);
            listed.isString())
          applyRefOptions(pm, listed.toString());
      props.append(pm);
      continue;
    }

    // Graph-node reference (object target / property name), stored as a bare
    // string. Presented as a picker so the inspector matches the node editor.
    if (isGraphRef(prop)) {
      std::optional<std::string> options;
      if (!optionsMethod.empty())
        if (auto listed = typeInfo->invoke(optionsMethod, object);
            listed.isString())
          options = listed.toString();
      fillGraphRefProperty(pm, prop, val.isString() ? val.toString() : "",
                           objectRefId, options ? &*options : nullptr);
      props.append(pm);
      continue;
    }

    // Sequential container -> unified "list" descriptor. Elements are either
    // object references (PhPropertyInfo::elementRefType) or editable
    // scalar values. The list is resizable when the property is writable: each
    // add/remove/edit commits the whole container back through the command
    // system (the getter hands out a copy, so in-place edits are local).
    {
      void *cptr = val.isRawRef() ? val.rawPtr() : val.objectRef().get();
      auto *subType =
          cptr ? PhTypeRegistry::findType(&val.typeInfo()) : nullptr;
      auto *ci = subType && subType->isContainer() ? subType->containerInfo()
                                                   : nullptr;
      const bool isRefList = prop->elementRefType() != nullptr;
      if (ci && (isRefList || ci->type() == PhContainerType::Sequential ||
                 ci->type() == PhContainerType::Associative)) {
        pm["typeName"] = QString("list");
        const size_t count = ci->getSize(cptr);
        // A map is a list whose rows are named. Everything else about the row
        // -- which editor, whether it can be removed -- is the same question.
        const std::vector<PhVariant> keys = phContainerKeys(ci, cptr);
        if (ci->type() == PhContainerType::Associative) {
          QVariantList named;
          for (const PhVariant &key : keys)
            named.append(QString::fromStdString(key.toString()));
          pm["keyed"] = true;
          pm["keys"] = named;
        }
        QVariantList elems;

        if (isRefList) {
          pm["elementKind"] = QString("ref");
          pm["refTypeName"] =
              QString::fromStdString(prop->elementRefType()->name());
          for (size_t k = 0; k < count; ++k)
            elems.append(
                heldReference(phContainerElementAt(ci, cptr, k, keys)));
        } else {
          const QString kind = phElementKind(prop, ci);
          pm["elementKind"] = kind;
          for (size_t k = 0; k < count; ++k)
            elems.append(
                listRowValue(kind, phContainerElementAt(ci, cptr, k, keys)));
          if (kind == "string" && !optionsMethod.empty())
            if (auto listed = typeInfo->invoke(optionsMethod, object);
                listed.isString())
              applyOptions(pm, listed.toString());
          // No scalar editor for this element type -> show read-only.
          if (kind.isEmpty())
            pm["readonly"] = true;
        }

        pm["value"] = elems;
        pm["resizable"] = !prop->isReadOnly() && !pm["readonly"].toBool();
        props.append(pm);
        continue;
      }
    }

    if (enumInfo) {
      pm["typeName"] = QString("enum");
      pm["value"] = phVariantToQVariant(val);
      pm["enumName"] = QString::fromStdString(enumInfo->name());
      pm["enumValues"] = phEnumValues(enumInfo);
      props.append(pm);
      continue;
    }

    // The value names the type, but a property that has never been given one
    // still has a declared type -- and without a type name there is no editor
    // at all, so the row would appear with nothing to type into.
    pm["typeName"] =
        val.isValid() ? phVariantTypeName(val) : phDeclaredTypeName(prop);
    pm["value"] = phVariantToQVariant(val);

    // If the property declares PhMeta::OptionsMethod, call it to get a dynamic
    // list: a string becomes "stringOptions", an int keeps its type and
    // carries the choices (its numbers as text) for the editor to offer.
    const bool isInt = pm["typeName"] == "int";
    if (!optionsMethod.empty() && (pm["typeName"] == "string" || isInt)) {
      auto listed = typeInfo->invoke(optionsMethod, object);
      if (listed.isString() && applyOptions(pm, listed.toString()) && !isInt)
        pm["typeName"] = "stringOptions";
    }

    props.append(pm);
  }

  phLabelRowTypes(props, typeInfo);
  static PhTypeInfo *const objectType = PhTypeRegistry::getType<PhObject>();
  if (typeInfo->isDerivedFrom(objectType))
    if (const auto *self =
            static_cast<PhObject *>(typeInfo->castTo(object, objectType));
        self && self->expressions())
      if (const auto expressions = describeExpressions(*self);
          !expressions.empty())
        appendExpressions(props, expressions, PhExpressionNames(*self));
  return props;
}

namespace {

QVariantList phReflectedProperties(PhObject *object) {
  return object ? phReflectedPropertiesFor(object, object->typeInfo())
                : QVariantList{};
}

void appendGraphNodeRows(PhTypeInfo *type, void *object, PhTypeInfo *stopAt,
                         QVariantList &rows, QSet<QString> &seen) {
  if (!type || !object || stopAt->isDerivedFrom(type))
    return;
  for (const QVariant &row : phReflectedPropertiesFor(object, type))
    if (!seen.contains(row.toMap().value("name").toString())) {
      seen.insert(row.toMap().value("name").toString());
      rows.append(row);
    }
  for (const PhBaseClassInfo &base : type->baseClasses())
    appendGraphNodeRows(base.type(), base.cast(object), stopAt, rows, seen);
}

} // namespace

QString phPortValueText(const PhVariant &v) {
  if (!v.isValid())
    return {};
  if (auto vec3 = v.getAs<PhVector3f>())
    return QStringLiteral("(%1, %2, %3)")
        .arg(QString::number(vec3->x(), 'g', 4),
             QString::number(vec3->y(), 'g', 4),
             QString::number(vec3->z(), 'g', 4));
  if (auto vec2 = v.getAs<PhVector2f>())
    return QStringLiteral("(%1, %2)")
        .arg(QString::number(vec2->x(), 'g', 4),
             QString::number(vec2->y(), 'g', 4));
  if (auto dt = v.getAs<PhDateTime>())
    return QString::fromStdString(dt->toIso8601());
  if (auto img = v.getAs<PhImage>())
    return QStringLiteral("image %1x%2").arg(img->width()).arg(img->height());
  if (auto t = v.getAs<PhTensor>()) {
    QStringList dims;
    for (int64_t d : t->shape())
      dims << QString::number(d);
    return QStringLiteral("tensor [%1] %2")
        .arg(dims.join(','), QString::fromLatin1(phDTypeName(t->dtype())));
  }
  if (auto points = v.getAs<PhGpuPoints>())
    return QObject::tr("%1 points on the GPU").arg(points->count());
  if (auto channels = v.getAs<PhChannels>()) {
    // As many as there is room for: a DMX universe has 512.
    constexpr size_t kMostShown = 16;
    QStringList each;
    for (size_t i = 0; i < std::min(channels->size(), kMostShown); ++i)
      each << QStringLiteral("%1 %2").arg(
          QString::fromStdString((*channels->names())[i]),
          QString::number(channels->values()[i], 'g', 4));
    if (channels->size() > kMostShown)
      each << QObject::tr("… (%1 channels)").arg(channels->size());
    return each.join(QStringLiteral(", "));
  }
  if (v.isReal())
    return QString::number(v.toReal(), 'g', 6);
  if (v.isNull())
    return QStringLiteral("null");
  // A list or an object as the JSON it is.
  const std::string text = phValueText(v);
  return QString::fromStdString(text.empty() ? v.toString() : text);
}

namespace {

// What a row's name starts with when it is an input pin's value and not a
// property; the pin's name follows.
constexpr std::string_view kPinRow = "pin:";

// The inputs of a group, and of a node that is another graph, are its
// settings: one nothing is wired to is set here, and shows the graph's own
// default until then. So are the arguments of a method that is called, and
// what a variable is set to.
void appendPinRows(const PhGraphNode &node, QVariantList &rows) {
  const auto *part = dynamic_cast<const PhGraphPartNode *>(&node);
  // A variable takes a list of numbers for its vector or colour, and so does a
  // shader.
  const bool lists =
      dynamic_cast<const PhSetVariableNode *>(&node) || !node.isPlayed();
  std::unordered_set<const PhGraphPort *> wired;
  if (const auto *container = node.owningContainer())
    for (const auto *wire : container->connectionsForNode(&node))
      wired.insert(wire->toPort());
  for (const auto *pin : node.inputs()) {
    // A picture, a sound: nothing to type.
    if (pin->isExec() || wired.contains(pin) ||
        !(lists ? isParameterKind(pin->dataType())
                : isTypedKind(pin->dataType())) ||
        !pin->drivesProperty().empty())
      continue;
    const auto *parameter = part ? part->input(pin->name()) : nullptr;
    const PhVariant value = pin->value().isValid() || !parameter
                                ? pin->value()
                                : parameter->fallback;
    rows.append(typedRow(
        std::string(kPinRow) + pin->name(), pin->name(), pin->dataType(),
        parameter ? parameter->description : std::string(), value));
  }
}

} // namespace

QVariantList phGraphNodeProperties(PhGraphNode *node) {
  QVariantList rows;
  QSet<QString> seen;
  // A group's own ends say which side they are, and are not asked.
  if (!node || dynamic_cast<PhGraphInterfaceNode *>(node))
    return rows;
  appendGraphNodeRows(node->typeInfo(), node,
                      PhTypeRegistry::getType<PhGraphNode>(), rows, seen);
  if (dynamic_cast<const PhContainerNode *>(node) ||
      dynamic_cast<const PhCallMethodNode *>(node) ||
      dynamic_cast<const PhSetVariableNode *>(node))
    appendPinRows(*node, rows);
  // What a shader graph has for a graph of the project is another kind.
  if (!node->isPlayed() && dynamic_cast<const PhGraphPartNode *>(node))
    for (QVariant &row : rows) {
      QVariantMap map = row.toMap();
      QVariantMap meta = map.value("meta").toMap();
      if (meta.value("newAsset").toString().isEmpty())
        continue;
      meta["newAsset"] = QString::fromLatin1(
          PhGraphLibrary::assetTypeFor(node->graph()->family()));
      map["meta"] = meta;
      row = map;
    }
  return rows;
}

namespace {

// Bases first: what kind of thing it is, then what this one adds.
void appendResourceRows(PhTypeInfo *type, void *object, PhTypeInfo *stopAt,
                        QVariantList &rows, QSet<QString> &seen) {
  if (!type || !object || type == stopAt || !type->isDerivedFrom(stopAt))
    return;
  for (const PhBaseClassInfo &base : type->baseClasses())
    appendResourceRows(base.type(), base.cast(object), stopAt, rows, seen);
  for (const QVariant &row : phReflectedPropertiesFor(object, type)) {
    QVariantMap map = row.toMap();
    const QString name = map.value("name").toString();
    if (seen.contains(name))
      continue;
    seen.insert(name);
    if (const PhPropertyInfo *property = type->findProperty(name.toStdString());
        property)
      if (const std::string step = property->meta(PhMeta::ProcedureStep);
          !step.empty())
        map[QStringLiteral("step")] = QString::fromStdString(step);
    rows.append(map);
  }
}

} // namespace

QVariantList phResourceProperties(PhResource *resource) {
  QVariantList rows;
  QSet<QString> seen;
  if (resource)
    appendResourceRows(resource->typeInfo(), resource,
                       PhTypeRegistry::getType<PhResource>(), rows, seen);
  return rows;
}

QVariantList
phReflectedPropertiesFor(const PhSceneObjectDirectoryEntry &entry) {
  return phReflectedPropertiesFor(entry,
                                  PhTypeRegistry::findType(entry.typeName));
}

QVariantList phReflectedPropertiesFor(const PhSceneObjectDirectoryEntry &entry,
                                      PhTypeInfo *typeInfo) {
  QVariantList props;
  if (!typeInfo)
    return props;

  const std::string objectRefId = objectRefTargetId(entry, typeInfo);

  for (size_t i = 0; i < typeInfo->propertyCount(); ++i) {
    auto *prop = typeInfo->getPropertyAt(i);
    const auto siblingValue = [&entry](std::string_view name) {
      const auto value = entry.propertyValues.find(std::string(name));
      return value != entry.propertyValues.end() ? value->second : PhVariant();
    };
    if (!phPropertyEditorVisible(prop, siblingValue))
      continue;
    auto valueIt = entry.propertyValues.find(prop->name());
    PhVariant val =
        valueIt != entry.propertyValues.end() ? valueIt->second : PhVariant();
    auto *enumInfo = prop->enumInfo();

    QVariantMap pm;
    pm["name"] = QString::fromStdString(prop->name());
    // An object the backend cannot simulate is shown but not editable: the
    // values would look configured while having no effect.
    const auto unsupportedProperty =
        entry.unsupportedProperties.find(prop->name());
    const bool propertyUnsupported =
        unsupportedProperty != entry.unsupportedProperties.end();
    pm["readonly"] = prop->isReadOnly() || !entry.unsupportedFeature.empty() ||
                     propertyUnsupported;
    pm["meta"] = phPropertyMetadata(prop);
    if (prop->meta(PhMeta::Widget) == "parameters") {
      appendMemberRows(prop, val,
                       siblingValue(prop->meta(PhMeta::WidgetSource)),
                       pm["readonly"].toBool(), props);
      continue;
    }
    pm["widgetSource"] = phWidgetSourceValue(prop, siblingValue);
    if (!entry.unsupportedFeature.empty())
      pm["unsupportedReason"] =
          QObject::tr("Not supported by this physics backend (%1)")
              .arg(QString::fromStdString(entry.unsupportedFeature));
    else if (propertyUnsupported)
      pm["unsupportedReason"] =
          QObject::tr("Not supported by this physics backend (%1)")
              .arg(QString::fromStdString(unsupportedProperty->second));

    if (const PhTypeInfo *referred = prop->refType()) {
      pm["typeName"] = QString("ref");
      pm["refTypeName"] = QString::fromStdString(referred->name());
      if (const auto *ref = resourceReferenceFor(entry, prop->name())) {
        pm["value"] = QString::fromStdString(ref->resourceId);
        pm["valueName"] = QString::fromStdString(ref->resourceName);
      } else {
        const QVariantMap held = heldReference(val);
        pm["value"] = held["id"];
        pm["valueName"] = held["name"];
      }
      if (auto options = entry.propertyOptions.find(prop->name());
          options != entry.propertyOptions.end())
        applyRefOptions(pm, options->second);
      props.append(pm);
      continue;
    }

    if (isGraphRef(prop)) {
      // Choices the runtime resolved for us, as for a plain dropdown.
      const auto optionsIt = entry.propertyOptions.find(prop->name());
      fillGraphRefProperty(
          pm, prop, val.isString() ? val.toString() : "", objectRefId,
          optionsIt != entry.propertyOptions.end() ? &optionsIt->second
                                                   : nullptr);
      props.append(pm);
      continue;
    }

    {
      void *cptr = val.isRawRef() ? val.rawPtr() : val.objectRef().get();
      auto *subType =
          cptr ? PhTypeRegistry::findType(&val.typeInfo()) : nullptr;
      auto *ci = subType && subType->isContainer() ? subType->containerInfo()
                                                   : nullptr;
      const bool isRefList = prop->elementRefType() != nullptr;
      if (ci && (isRefList || ci->type() == PhContainerType::Sequential ||
                 ci->type() == PhContainerType::Associative)) {
        pm["typeName"] = QString("list");
        const size_t count = ci->getSize(cptr);
        // A map is a list whose rows are named. Everything else about the row
        // -- which editor, whether it can be removed -- is the same question.
        const std::vector<PhVariant> keys = phContainerKeys(ci, cptr);
        if (ci->type() == PhContainerType::Associative) {
          QVariantList named;
          for (const PhVariant &key : keys)
            named.append(QString::fromStdString(key.toString()));
          pm["keyed"] = true;
          pm["keys"] = named;
        }
        QVariantList elems;

        if (isRefList) {
          pm["elementKind"] = QString("ref");
          pm["refTypeName"] =
              QString::fromStdString(prop->elementRefType()->name());
          for (size_t k = 0; k < count; ++k)
            elems.append(
                heldReference(phContainerElementAt(ci, cptr, k, keys)));
        } else {
          const QString kind = phElementKind(prop, ci);
          pm["elementKind"] = kind;
          for (size_t k = 0; k < count; ++k)
            elems.append(
                listRowValue(kind, phContainerElementAt(ci, cptr, k, keys)));
          if (kind == "string")
            if (auto listed = entry.propertyOptions.find(prop->name());
                listed != entry.propertyOptions.end())
              applyOptions(pm, listed->second);
          if (kind.isEmpty())
            pm["readonly"] = true;
        }

        pm["value"] = elems;
        pm["resizable"] = !prop->isReadOnly() && !pm["readonly"].toBool();
        props.append(pm);
        continue;
      }
    }

    if (enumInfo) {
      pm["typeName"] = QString("enum");
      pm["value"] = phVariantToQVariant(val);
      pm["enumName"] = QString::fromStdString(enumInfo->name());
      pm["enumValues"] = phEnumValues(enumInfo);
      props.append(pm);
      continue;
    }

    // The declared type when there is nothing to read one from, the same way
    // the live path does it. Without this a property whose value did not make
    // it into the snapshot is drawn with no editor, which reads as the row
    // having gone missing rather than being empty.
    pm["typeName"] =
        val.isValid() ? phVariantTypeName(val) : phDeclaredTypeName(prop);
    pm["value"] = phVariantToQVariant(val);
    // What is not kept changes by itself: where a player is. Their fields leave
    // what is being typed alone, which that of a text does not.
    if (prop->meta(PhMeta::Transient) &&
        (pm["typeName"] == "float" || pm["typeName"] == "double" ||
         pm["typeName"] == "int" || pm["typeName"] == "bool"))
      pm["moves"] = true;

    // Dropdown choices the runtime resolved for us (PhMeta::OptionsMethod). The
    // live object is not reachable from here, so the directory carries them. An
    // int keeps its type and carries them, as on the live path.
    if (pm["typeName"] == "string") {
      auto optionsIt = entry.propertyOptions.find(prop->name());
      if (optionsIt != entry.propertyOptions.end()) {
        QVariantList options;
        QVariantList labels;
        for (const auto &option :
             QString::fromStdString(optionsIt->second).split('\n'))
          appendOption(option, options, labels);
        // One that can be made from here is a choice even before there is any.
        if (options.size() > 1 || !prop->meta(PhMeta::NewAsset).empty()) {
          pm["typeName"] = QString("stringOptions");
          pm["options"] = options;
          pm["optionLabels"] = labels;
        }
      }
    } else if (pm["typeName"] == "int") {
      auto optionsIt = entry.propertyOptions.find(prop->name());
      if (optionsIt != entry.propertyOptions.end())
        applyOptions(pm, optionsIt->second);
    }
    props.append(pm);
  }

  phLabelRowTypes(props, typeInfo);
  if (!entry.expressions.empty())
    appendExpressions(props, entry.expressions, PhExpressionNames(entry.id));
  return props;
}

std::optional<std::function<double(double)>>
phRelativeChange(const QVariant &value) {
  if (value.typeId() != QMetaType::QVariantMap)
    return std::nullopt;
  const QVariantMap map = value.toMap();
  const QString op = map.value("relative").toString();
  if (op.size() != 1 || !QStringLiteral("+-*/").contains(op))
    return std::nullopt;
  const double by = map.value("by").toDouble();
  const double lo = map.contains("min")
                        ? map.value("min").toDouble()
                        : -std::numeric_limits<double>::infinity();
  const double hi = map.contains("max")
                        ? map.value("max").toDouble()
                        : std::numeric_limits<double>::infinity();
  const char c = op.at(0).toLatin1();
  return [c, by, lo, hi](double current) {
    const double v = c == '+'   ? current + by
                     : c == '-' ? current - by
                     : c == '*' ? current * by
                                : current / by;
    // Dividing by zero leaves the value where it was rather than at infinity.
    return std::isfinite(v) ? std::clamp(v, lo, hi) : current;
  };
}

namespace {

// A number an edit carries: what it says, or -- a relative edit -- `current`
// changed by it.
double numberFrom(const QVariant &value, double current) {
  if (auto change = phRelativeChange(value))
    return (*change)(current);
  return value.toDouble();
}

int intFrom(const QVariant &value, int current) {
  if (auto change = phRelativeChange(value))
    return static_cast<int>(std::lround((*change)(current)));
  return value.toInt();
}

// One channel of a vector edit: the value it names, or the current one when
// the edit leaves that channel out.
float floatChannel(const QVariantMap &map, const char *key, float current) {
  return map.contains(key)
             ? static_cast<float>(numberFrom(map.value(key), current))
             : current;
}

int intChannel(const QVariantMap &map, const char *key, int current) {
  return map.contains(key) ? intFrom(map.value(key), current) : current;
}

} // namespace

bool phVariantFromQVariant(const PhVariant &current, const QVariant &value,
                           PhVariant &outValue) {
  using VT = PhVariant::ValueType;
  switch (current.valueType()) {
  case VT::BOOL:
    outValue = value.toBool();
    return true;
  case VT::FLOAT:
    outValue = static_cast<float>(numberFrom(value, current.toFloat()));
    return true;
  case VT::DOUBLE:
    outValue = numberFrom(value, current.toDouble());
    return true;
  case VT::INT8:
  case VT::INT16:
  case VT::INT32:
  case VT::INT64:
  case VT::UINT8:
  case VT::UINT16:
  case VT::UINT32:
  case VT::UINT64:
    outValue = static_cast<int32_t>(
        intFrom(value, static_cast<int>(current.toInteger())));
    return true;
  case VT::STRING:
    outValue = value.toString().toStdString();
    return true;
  case VT::OBJECT_RAW:
    return current.rawPtr() &&
           phVariantFromQVariant(asValue(current), value, outValue);
  case VT::OBJECT_SHARED: {
    const auto &ti = current.typeInfo();
    auto map = value.toMap();
    if (ti == typeid(PhColor)) {
      outValue = std::make_shared<PhColor>(
          map.value("r").toFloat(), map.value("g").toFloat(),
          map.value("b").toFloat(),
          map.contains("a") ? map.value("a").toFloat() : 1.0f);
      return true;
    }
    // Vectors merge per-channel: an edit map may carry only the changed
    // channel(s), so any missing channel keeps the property's current live
    // value (read here on the runtime thread) rather than collapsing to 0.
    if (ti == typeid(PhVector2f)) {
      PhVector2f c;
      if (auto p = current.getAs<PhVector2f>())
        c = *p;
      outValue = std::make_shared<PhVector2f>(floatChannel(map, "x", c.x()),
                                              floatChannel(map, "y", c.y()));
      return true;
    }
    if (ti == typeid(PhVector3f)) {
      PhVector3f c;
      if (auto p = current.getAs<PhVector3f>())
        c = *p;
      outValue = std::make_shared<PhVector3f>(floatChannel(map, "x", c.x()),
                                              floatChannel(map, "y", c.y()),
                                              floatChannel(map, "z", c.z()));
      return true;
    }
    if (ti == typeid(PhVector4f)) {
      PhVector4f c;
      if (auto p = current.getAs<PhVector4f>())
        c = *p;
      outValue = std::make_shared<PhVector4f>(
          floatChannel(map, "x", c.x()), floatChannel(map, "y", c.y()),
          floatChannel(map, "z", c.z()), floatChannel(map, "w", c.w()));
      return true;
    }
    if (ti == typeid(PhQuaternionf)) {
      PhQuaternionf c;
      if (auto p = current.getAs<PhQuaternionf>())
        c = *p;
      outValue = std::make_shared<PhQuaternionf>(
          floatChannel(map, "x", c.x()), floatChannel(map, "y", c.y()),
          floatChannel(map, "z", c.z()), floatChannel(map, "w", c.w()));
      return true;
    }
    if (ti == typeid(PhMatrix2f)) {
      outValue = phMatrixFromMap<PhMatrix2f, 2>(current, map);
      return true;
    }
    if (ti == typeid(PhMatrix3f)) {
      outValue = phMatrixFromMap<PhMatrix3f, 3>(current, map);
      return true;
    }
    if (ti == typeid(PhMatrix4f)) {
      outValue = phMatrixFromMap<PhMatrix4f, 4>(current, map);
      return true;
    }
    if (ti == typeid(PhVector2i)) {
      PhVector2i c;
      if (auto p = current.getAs<PhVector2i>())
        c = *p;
      outValue = std::make_shared<PhVector2i>(intChannel(map, "x", c.x()),
                                              intChannel(map, "y", c.y()));
      return true;
    }
    if (ti == typeid(PhVector3i)) {
      PhVector3i c;
      if (auto p = current.getAs<PhVector3i>())
        c = *p;
      outValue = std::make_shared<PhVector3i>(intChannel(map, "x", c.x()),
                                              intChannel(map, "y", c.y()),
                                              intChannel(map, "z", c.z()));
      return true;
    }
    if (ti == typeid(PhVector4i)) {
      PhVector4i c;
      if (auto p = current.getAs<PhVector4i>())
        c = *p;
      outValue = std::make_shared<PhVector4i>(
          intChannel(map, "x", c.x()), intChannel(map, "y", c.y()),
          intChannel(map, "z", c.z()), intChannel(map, "w", c.w()));
      return true;
    }
    return false;
  }
  default:
    return false;
  }
}

namespace {

PhComponent *componentAt(PhSceneNode *node, int index) {
  if (!node || index < 0 ||
      static_cast<size_t>(index) >= node->componentCount())
    return nullptr;
  return node->nodeComponents()[static_cast<size_t>(index)];
}

// Resolve a property by name on `target` and convert the incoming QVariant to a
// PhVariant honoring the property's declared type (enum vs scalar/object).
// Returns the property, or nullptr if missing, read-only, or unconvertible.
PhPropertyInfo *phResolveAndConvert(PhObject *target, const std::string &name,
                                    const QVariant &value, PhVariant &out) {
  if (!target)
    return nullptr;
  auto *typeInfo = target->typeInfo();
  if (!typeInfo)
    return nullptr;
  // resolveProperty walks base classes (e.g. frameRate on the PhScene base of a
  // PhScene3d) and adjusts the object pointer for the resolving type.
  void *resolved = target;
  auto *prop = typeInfo->resolveProperty(name, target, &resolved);
  if (!prop || prop->isReadOnly())
    return nullptr;
  auto *propType = prop->type();
  if (propType && propType->isEnum()) {
    out = static_cast<int64_t>(value.toLongLong());
    return prop;
  }
  const PhVariant current = prop->getValue(resolved);
  if (current.valueType() == PhVariant::ValueType::OBJECT_SHARED &&
      isShapedValue(current.typeInfo())) {
    const QByteArray json =
        QJsonDocument::fromVariant(value).toJson(QJsonDocument::Compact);
    try {
      out = PhReflectionRpc::fromJson(PhArchive::fromJson(json.toStdString()),
                                      *prop, resolved);
    } catch (const PhJsonRpcPeer::Error &error) {
      PH_LOG_WARN("{}: {}", name, error.message);
      return nullptr;
    }
    return prop;
  }
  if (!phVariantFromQVariant(current, value, out))
    return nullptr;
  return prop;
}

// What is wrong with this object's script, if anything, for the non-threaded
// path. Mirrors what describeSceneObject puts on a directory entry, so the
// panel reads one field whichever way it got its snapshot.
QString phObjectError(const PhObject *object) {
  const PhScriptHost *host = object ? PhScriptHost::find(*object) : nullptr;
  if (!host)
    return {};
  const QString diagnostic = QString::fromStdString(host->scriptDiagnostic());
  if (!host->scriptMissing())
    return diagnostic;
  return diagnostic.isEmpty() ? QObject::tr("The script is missing")
                              : diagnostic;
}

// What the panel says about the script an object runs: enough to see which
// class it is, which asset it is in, and whether it is broken.
// The same, from the readonly directory: a threaded scene is read through that
// rather than through the live object, and a row only the non-threaded path
// filled would be a row nobody ever saw.
void phFillScriptSlot(QVariantMap &m,
                      const PhSceneObjectDirectoryEntry &entry) {
  m["scriptClass"] = QString::fromStdString(entry.scriptClass);
  if (entry.scriptClass.empty())
    return;
  m["objectId"] = QString::fromStdString(entry.id);
  m["scriptAsset"] = QString::fromStdString(entry.scriptAsset);
  m["scriptMissing"] = entry.scriptMissing;
}

void phFillScriptSlot(QVariantMap &m, const PhObject *object) {
  const PhScriptHost *host = object ? PhScriptHost::find(*object) : nullptr;
  if (!host || host->scriptSource().empty()) {
    m["scriptClass"] = QString();
    return;
  }
  m["objectId"] = QString::fromStdString(object->id());
  m["scriptClass"] = QString::fromStdString(host->scriptClassName().empty()
                                                ? host->scriptClass()
                                                : host->scriptClassName());
  const auto *asset = host->scriptSource().asset.get();
  m["scriptAsset"] = asset ? QString::fromStdString(asset->id()) : QString();
  m["scriptMissing"] = host->scriptMissing();
}

// What a component's card shows besides its rows: its two switches, what its
// type says it is for (the title's tooltip), and whether a new one can be made
// to reset it to. One of a model's (ofModel) is what its file has it be.
void phFillCardState(QVariantMap &m, const std::string &id,
                     const std::string &typeName, bool enabled, bool locked,
                     bool ofModel) {
  m["componentId"] = QString::fromStdString(id);
  m["enabled"] = enabled;
  m["locked"] = locked;
  const PhTypeInfo *type = PhTypeRegistry::findType(typeName);
  m["description"] =
      type ? QString::fromStdString(type->meta(PhMeta::Description))
           : QString();
  m["ofModel"] = ofModel;
  m["canReset"] = !ofModel && type && type->constructorCount() > 0;
  QVariantList actions;
  for (const PhTypeInfo *each :
       type ? type->lineage() : std::vector<const PhTypeInfo *>())
    for (const PhMethodInfo &method : each->methods())
      if (const std::string label = method.meta(PhMeta::ComponentAction);
          !label.empty())
        actions.append(QVariantMap{
            {"method", QString::fromStdString(method.name())},
            {"label", QString::fromStdString(label)},
            {"toolTip",
             QString::fromStdString(method.meta(PhMeta::Description))}});
  m["actions"] = actions;
}

// A component's rows: those of the classes it derives from, then its own. A
// property moved to a base stays on the card. The kinds of component
// (Component3d, LayerComponent) say only which node it is on.
QVariantList
componentRows(PhTypeInfo *type,
              const std::function<QVariantList(PhTypeInfo *)> &rowsOf) {
  const auto *component = PhTypeRegistry::getType<PhComponent>();
  const auto isKind = [component](const PhTypeInfo *base) {
    return std::ranges::any_of(
        base->baseClasses(),
        [component](const auto &of) { return of.type() == component; });
  };
  QVariantList rows;
  QSet<QString> seen;
  if (!type)
    return rows;
  for (PhTypeInfo *base : type->lineage())
    if (base == type || (base != component && base->isDerivedFrom(component) &&
                         !isKind(base))) {
      QVariantList declared;
      for (const QVariant &row : rowsOf(base))
        if (const QString name = row.toMap().value("name").toString();
            !seen.contains(name)) {
          seen.insert(name);
          declared.append(row);
        }
      rows = declared + rows;
    }
  return rows;
}

QVariantList buildComponentSnapshot(PhSceneNode *node) {
  if (!node)
    return {};
  QVariantList list;
  auto comps = node->nodeComponents();
  for (int i = 0; i < static_cast<int>(comps.size()); ++i) {
    auto *comp = comps[i];
    if (!phIsListed(*comp))
      continue;
    auto *typeInfo = comp->typeInfo();

    QVariantMap m;
    m["index"] = i;
    // Raw reflected name alongside the display label: the Add Component menu
    // keys its conflict check off it (see PhComponentRules.hpp).
    m["typeName"] =
        typeInfo ? QString::fromStdString(typeInfo->name()) : QString();
    phFillCardState(m, comp->id(), typeInfo ? typeInfo->name() : std::string(),
                    comp->isEnabled(), comp->isLocked(),
                    comp->hasFlag(PhComponentFlag::OfModel));
    m["type"] =
        typeInfo ? phDisplayTypeName(QString::fromStdString(typeInfo->name()))
                 : QString("Unknown");
    m["error"] = phObjectError(comp);
    phFillScriptSlot(m, comp);
    m["properties"] = componentRows(typeInfo, [&](PhTypeInfo *base) {
      return phReflectedPropertiesFor(typeInfo->castTo(comp, base), base);
    });

    list.append(m);
  }
  return list;
}

QVariantList buildComponentSnapshot(const PhSceneObjectDirectory &directory,
                                    const std::string &nodeId) {
  QVariantList list;
  auto entries = directory.childObjects(nodeId, PhSceneObjectKind::Component);
  for (int i = 0; i < static_cast<int>(entries.size()); ++i) {
    const auto *entry = entries[i];
    if (!entry)
      continue;

    QVariantMap m;
    m["index"] =
        entry->siblingIndex >= 0 ? entry->siblingIndex : static_cast<int>(i);
    m["typeName"] = QString::fromStdString(entry->typeName);
    phFillCardState(m, entry->id, entry->typeName, entry->active, entry->locked,
                    entry->ofModel);
    m["type"] =
        entry->typeName.empty()
            ? QString("Unknown")
            : phDisplayTypeName(QString::fromStdString(entry->typeName));
    m["error"] = QString::fromStdString(entry->error);
    phFillScriptSlot(m, *entry);
    m["properties"] = componentRows(
        PhTypeRegistry::findType(entry->typeName), [&](PhTypeInfo *base) {
          return phReflectedPropertiesFor(*entry, base);
        });
    list.append(m);
  }
  return list;
}

// The Transform card's rows: the properties the node's type names
// (PhMeta::TransformProperties), in that order, out of `rows` -- the rows of
// the node's type and the kinds it derives from.
// Those in `decided` say so: a layout has them, and no edit takes.
QVariantList pickTransformRows(const PhTypeInfo *type, const QVariantList &rows,
                               const std::vector<std::string> &decided) {
  QVariantList picked;
  for (const std::string &name : phNodeTransformProperties(type)) {
    const QString wanted = QString::fromStdString(name);
    for (const QVariant &row : rows)
      if (QVariantMap fields = row.toMap();
          fields.value("name").toString() == wanted) {
        if (std::ranges::find(decided, name) != decided.end()) {
          fields["decided"] = true;
          QVariantMap meta = fields["meta"].toMap();
          meta["description"] =
              QObject::tr("The Layout this layer is in decides it.");
          fields["meta"] = meta;
        }
        picked.append(fields);
        break;
      }
  }
  return picked;
}

// The types from `type` down to (not including) the shared node base, each
// once, for the rows a node's kind declares.
std::vector<PhTypeInfo *> nodeKindChain(PhTypeInfo *type) {
  std::vector<PhTypeInfo *> chain;
  auto *shared = PhTypeRegistry::getType<PhSceneNode>();
  for (PhTypeInfo *at = type; at && at != shared;) {
    chain.push_back(at);
    PhTypeInfo *next = nullptr;
    for (const auto &base : at->baseClasses())
      if (base.type()->isDerivedFrom(shared)) {
        next = base.type();
        break;
      }
    at = next;
  }
  return chain;
}

// What the panel says of a component the node keeps for a plugin that is not
// loaded: which plugin makes it, and that it does nothing until that one is on.
// Shown by itself, with nothing to edit: its values are the file's.
QVariantMap absentComponentCard(const std::string &typeName) {
  const QString type = QString::fromStdString(typeName);
  const auto *plugins = PhEditor::engine().findSubsystem<PhPluginServer>();
  const QString plugin =
      plugins ? QString::fromStdString(plugins->pluginForType(typeName))
              : QString();
  QVariantMap card;
  card["typeName"] = type;
  card["type"] = phDisplayTypeName(type);
  card["plugin"] = plugin;
  card["message"] =
      plugin.isEmpty()
          ? QObject::tr("No plugin on this machine makes %1. It does nothing, "
                        "and keeps its values as saved.")
                .arg(type)
          : QObject::tr("%1 makes this component and is not on in this "
                        "project. Turn it on in Settings > Plugins to bring it "
                        "back; until then it does nothing, and keeps its "
                        "values as saved.")
                .arg(plugin);
  return card;
}

PhNodeSnapshot buildNodeSnapshot(PhSceneNode *node) {
  PhNodeSnapshot snapshot;
  if (!node)
    return snapshot;

  snapshot.name = QString::fromStdString(node->name());
  snapshot.tag = QString::fromStdString(node->tag());
  auto *type = node->typeInfo();
  snapshot.typeName =
      type ? QString::fromStdString(type->name()) : QString("Node");
  snapshot.active = node->isActive();
  snapshot.locked = node->isLockedInHierarchy();
  snapshot.selfLocked = node->isLocked();
  snapshot.transformLocked = node->isTransformLocked();
  snapshot.ofModel = node->hasFlag(PhNodeFlag::OfModel);
  QVariantList rows;
  for (PhTypeInfo *kind : nodeKindChain(type))
    rows.append(phReflectedPropertiesFor(type->castTo(node, kind), kind));
  const auto *layer = dynamic_cast<const PhLayer *>(node);
  snapshot.transformRows = pickTransformRows(
      type, rows,
      layer ? layer->placedProperties() : std::vector<std::string>{});
  snapshot.components = buildComponentSnapshot(node);
  for (const PhAbsentComponent &absent : node->absentComponents())
    snapshot.absentComponents.append(
        absentComponentCard(absent.archive.value("__type", std::string())));
  return snapshot;
}

std::optional<PhNodeSnapshot>
buildNodeSnapshot(const PhSceneObjectDirectory &directory,
                  const std::string &nodeId) {
  auto *entry = directory.findObject(nodeId);
  if (!entry || entry->objectKind != PhSceneObjectKind::Node)
    return std::nullopt;

  PhNodeSnapshot snapshot;
  snapshot.name = QString::fromStdString(entry->name);
  snapshot.tag = QString::fromStdString(entry->tag);
  snapshot.typeName = QString::fromStdString(entry->typeName);
  snapshot.active = entry->active;
  snapshot.locked = entry->lockedInHierarchy;
  snapshot.selfLocked = entry->locked;
  snapshot.transformLocked = entry->transformLocked;
  snapshot.ofModel = entry->ofModel;
  auto *type = PhTypeRegistry::findType(entry->typeName);
  QVariantList rows;
  for (PhTypeInfo *kind : nodeKindChain(type))
    rows.append(phReflectedPropertiesFor(*entry, kind));
  snapshot.transformRows =
      pickTransformRows(type, rows, entry->decidedProperties);
  snapshot.components = buildComponentSnapshot(directory, nodeId);
  for (const PhSceneAbsentComponent &absent : entry->absentComponents)
    snapshot.absentComponents.append(absentComponentCard(absent.typeName));
  return snapshot;
}

QVariantList portInfoList(const std::vector<PhGraphPort *> &ports) {
  QVariantList out;
  for (auto *p : ports) {
    QVariantMap m;
    m["id"] = QString::fromStdString(p->id());
    m["name"] = QString::fromStdString(p->name());
    m["dataType"] = QString::fromStdString(p->dataType());
    m["kind"] = p->isExec() ? QStringLiteral("exec") : QStringLiteral("data");
    m["value"] = phPortValueText(p->value());
    out.append(m);
  }
  return out;
}

// Live {portId: formatted value} for every port of a graph node (empty for
// non-graph objects). Read by the repaint timer to drive the value column.
QVariantMap buildObjectPortValues(PhObject *object) {
  QVariantMap out;
  auto *node = dynamic_cast<PhGraphNode *>(object);
  if (!node)
    return out;
  for (auto *p : node->allPorts()) {
    const QString v = phPortValueText(p->value());
    if (!v.isEmpty())
      out[QString::fromStdString(p->id())] = v;
  }
  return out;
}

ObjectSnapshot buildObjectSnapshot(PhObject *object) {
  ObjectSnapshot snapshot;
  if (!object)
    return snapshot;

  snapshot.name = QString::fromStdString(object->name());
  auto *typeInfo = object->typeInfo();
  snapshot.typeName =
      typeInfo ? QString::fromStdString(typeInfo->name()) : QString("Object");
  if (auto *so = dynamic_cast<PhNode *>(object)) {
    snapshot.locked = so->isLockedInHierarchy();
    snapshot.selfLocked = so->isLocked();
  }
  snapshot.error = phObjectError(object);
  auto *graphNode = dynamic_cast<PhGraphNode *>(object);
  snapshot.properties = graphNode ? phGraphNodeProperties(graphNode)
                                  : phReflectedProperties(object);
  if (auto *node = graphNode) {
    snapshot.inputs = portInfoList(node->inputs());
    snapshot.outputs = portInfoList(node->outputs());
  }
  return snapshot;
}

SceneSnapshot buildSceneSnapshot(PhScene *scene) {
  SceneSnapshot snapshot;
  if (!scene)
    return snapshot;

  // One open on a Graph is a Graph to whoever edits it, not the scene kind
  // that shows it.
  const auto edited = scene->editedResource();
  auto *typeInfo = edited ? edited->typeInfo() : scene->typeInfo();
  snapshot.typeName =
      typeInfo ? QString::fromStdString(typeInfo->name()) : QString("Scene");
  snapshot.name = scene->name().empty() ? snapshot.typeName
                                        : QString::fromStdString(scene->name());
  snapshot.running = scene->isRunning();
  snapshot.plays = scene->plays();
  snapshot.paused = scene->sceneState() == PhScene::SceneState::Paused;
  // A Graph open to be edited is no scene of the project's: how a scene
  // runs, plays and draws is nothing it has.
  auto *graphScene = dynamic_cast<PhGraphScene *>(scene);
  if (graphScene && graphScene->editsGraph())
    return snapshot;
  // How a graph runs is its own property, and the first thing about it.
  if (graphScene)
    for (const QVariant &row : phReflectedPropertiesFor(scene, typeInfo))
      if (!row.toMap().value("readonly").toBool())
        snapshot.properties.append(row);
  snapshot.properties +=
      phReflectedPropertiesFor(scene, PhTypeRegistry::getType<PhScene>());
  return snapshot;
}
} // namespace

QVariantList PhPropertyModel::sceneProperties() const {
  return !_sceneId.empty() ? _scenePropertiesSnapshot : QVariantList{};
}

void PhPropertyModel::setSceneProperty(const QString &name,
                                       const QVariant &value) {
  const std::string sceneId = _sceneId;
  if (!hasSceneId(sceneId))
    return;

  if (auto runtime = runtimeForSceneId(sceneId)) {
    const uint64_t sessionId =
        _sceneEditSessionActive && _sceneEditSessionSceneId == sceneId
            ? _sceneEditSessionId
            : 0;
    runtime->postPropertyEdit(
        sessionId,
        [propertyName = name.toStdString(),
         value = phPlainQmlValue(value)](PhScene &runtimeScene) mutable
            -> std::optional<PhScenePropertyEdit> {
          PhVariant phValue;
          auto *prop =
              phResolveAndConvert(&runtimeScene, propertyName, value, phValue);
          if (!prop)
            return std::nullopt;
          return PhScenePropertyEdit{PhRef<PhObject>(&runtimeScene),
                                     propertyName, std::move(phValue)};
        },
        _cs);
    refreshAfterRuntimePropertyEdit(runtime,
                                    [this] { refreshSceneSnapshot(true); });
    return;
  }
}

QVariantList PhPropertyModel::components() const { return _componentsSnapshot; }

QVariantList PhPropertyModel::absentComponents() const {
  return _absentComponentsSnapshot;
}

QStringList PhPropertyModel::componentTypes() const {
  auto *baseType = PhTypeRegistry::findType(phNodeComponentBase(
      PhTypeRegistry::findType(_nodeTypeNameSnapshot.toStdString())));
  if (!baseType)
    return {};
  QStringList result;
  for (auto *t : PhTypeRegistry::getAllDerivedTypes(baseType)) {
    // Editor overlays (gizmo, shape editors) are reflected so they can be
    // created by name, but the user never adds them by hand.
    if (t->constructorCount() > 0 && !t->meta(PhMeta::EditorOnly))
      result << QString::fromStdString(t->name());
  }
  return result;
}

namespace {
// Builds the Add Component menu from `types`, disabling the entries the node
// cannot take because a component already on it conflicts (PhComponentRules).
// `present` are the node's current raw type names, from the snapshot.
template <typename AddFn>
void phFillAddComponentMenu(QMenu &menu, const QStringList &types,
                            const QVariantList &present, AddFn add) {
  std::vector<const PhTypeInfo *> presentTypes;
  for (const QVariant &entry : present) {
    const QString name = entry.toMap().value("typeName").toString();
    if (!name.isEmpty())
      presentTypes.push_back(PhTypeRegistry::findType(name.toStdString()));
  }

  for (const QString &type : types) {
    const PhTypeInfo *info = PhTypeRegistry::findType(type.toStdString());
    const std::string conflict = phComponentConflict(info, presentTypes);
    const std::string missing =
        phComponentMissingRequirement(info, presentTypes);
    QAction *action = menu.addAction(phDisplayTypeName(type));
    if (conflict.empty() && missing.empty()) {
      QObject::connect(action, &QAction::triggered, &menu,
                       [add, type] { add(type); });
      continue;
    }
    // Kept visible but disabled, so the rule is discoverable rather than the
    // entry silently missing.
    action->setEnabled(false);
    action->setToolTip(
        !conflict.empty()
            ? QObject::tr("Conflicts with %1")
                  .arg(phDisplayTypeName(QString::fromStdString(conflict)))
            : QObject::tr("Requires %1")
                  .arg(phDisplayTypeName(QString::fromStdString(missing))));
  }
}
} // namespace

void PhPropertyModel::showAddComponentMenu() {
  const QString base = QString::fromStdString(phNodeComponentBase(
      PhTypeRegistry::findType(_nodeTypeNameSnapshot.toStdString())));
  if (base.isEmpty())
    return;
  auto *parentWidget = qobject_cast<QWidget *>(parent());
  QMenu menu(parentWidget);
  menu.setToolTipsVisible(true);
  phFillAddComponentMenu(menu, componentTypes(), _componentsSnapshot,
                         [this](const QString &type) { addComponent(type); });
  phAddNewScriptEntry(
      menu, tr("New Script"), phScriptBaseOptions(base),
      [this](const PhNewScript &script) {
        if (attachScriptAsset(script.assetPath))
          phOpenMadeAsset(script.assetPath);
      },
      [this] { emit assetsChanged(); });
  if (!menu.isEmpty())
    menu.exec(QCursor::pos());
}

bool PhPropertyModel::addToSelection(
    const std::vector<std::function<std::shared_ptr<PhComponent>()>> &makers,
    bool withCompanions) {
  if (_nodeId.empty() || makers.empty() || !hasSceneId(_sceneId))
    return false;
  std::vector<std::pair<std::string, std::shared_ptr<PhComponent>>> planned;
  std::vector<std::string> ids{_nodeId};
  ids.insert(ids.end(), _selectionOthers.begin(), _selectionOthers.end());
  for (const auto &id : ids)
    for (const auto &make : makers)
      if (auto component = make())
        planned.emplace_back(id, std::move(component));
  if (planned.empty())
    return false;

  auto *commandServer = _cs;
  postSceneMutationTask(
      _sceneId,
      [planned, commandServer, withCompanions](PhScene &scene) {
        PhCommandGroupScope group(commandServer, planned.size(),
                                  "Add Component");
        for (const auto &[id, component] : planned) {
          auto *node = findSceneNodeById<PhSceneNode>(scene, id);
          // Asked one at a time: an earlier one may be what a later one
          // conflicts with, or what it requires.
          if (!node || node->isLockedInHierarchy() ||
              !node->acceptsComponent(*component) ||
              !node->componentConflict(*component).empty() ||
              !phComponentMissingRequirement(component->typeInfo(),
                                             phPresentComponentTypes(*node))
                   .empty())
            continue;
          auto add = std::make_unique<PhAddComponentCommand>(
              node, component, SIZE_MAX, withCompanions);
          if (commandServer)
            commandServer->execute(std::move(add));
          else
            add->execute();
        }
      },
      [this] { refreshFromLocalEdit(); });
  return true;
}

void PhPropertyModel::removeFromSelection(int index) {
  if (_nodeId.empty() || index < 0 || !hasSceneId(_sceneId))
    return;
  std::vector<std::string> ids{_nodeId};
  ids.insert(ids.end(), _selectionOthers.begin(), _selectionOthers.end());
  auto *commandServer = _cs;
  const auto componentIndex = static_cast<size_t>(index);
  postSceneMutationTask(
      _sceneId,
      [ids, commandServer, componentIndex](PhScene &scene) {
        auto *active = findSceneNodeById<PhSceneNode>(scene, ids.front());
        if (!active || componentIndex >= active->componentCount())
          return;
        auto *removed = active->nodeComponents()[componentIndex];
        if (removed->isLockedInHierarchy() ||
            removed->hasFlag(PhComponentFlag::OfModel))
          return;
        const PhTypeInfo *type = removed->typeInfo();
        std::vector<std::pair<PhSceneNode *, size_t>> removals{
            {active, componentIndex}};
        for (size_t i = 1; i < ids.size(); ++i) {
          auto *node = findSceneNodeById<PhSceneNode>(scene, ids[i]);
          if (!node || node->isLockedInHierarchy())
            continue;
          const auto components = node->nodeComponents();
          for (size_t c = 0; c < components.size(); ++c)
            if (components[c] && components[c]->typeInfo() == type) {
              // A locked one stays, and so does that node's: also a model's.
              if (!components[c]->isLocked() &&
                  !components[c]->hasFlag(PhComponentFlag::OfModel))
                removals.emplace_back(node, c);
              break;
            }
        }
        PhCommandGroupScope group(commandServer, removals.size(),
                                  "Remove Component");
        for (const auto &[node, c] : removals) {
          if (commandServer)
            commandServer->execute(
                std::make_unique<PhRemoveComponentCommand>(node, c));
          else
            node->removeComponent(node->nodeComponents()[c]);
        }
      },
      [this] { refreshFromLocalEdit(); });
}

void PhPropertyModel::addComponent(const QString &typeName) {
  const std::string type = typeName.toStdString();
  addToSelection(
      {[type] { return phCreateComponentInstance<PhComponent>(type); }}, true);
}

void PhPropertyModel::removeComponentAt(int idx) { removeFromSelection(idx); }

QVariantList phRefCandidates(const QString &typeName, PhResourceServer *rs,
                             PhAssetServer *as) {
  // A reference to a scene's object is offered those of the open scenes that
  // are of its type; a graph node's target is any of them.
  auto *targetType = PhTypeRegistry::findType(typeName.toStdString());
  if (phIsScriptReferenceType(targetType)) {
    QVariantList result;
    for (const auto &ref :
         collectSceneObjectRefs(typeName == "Object" ? nullptr : targetType)) {
      QVariantMap entry;
      entry["id"] = QString::fromStdString(ref.id);
      entry["name"] = QString::fromStdString(ref.label);
      result.append(entry);
    }
    return result;
  }

  if (!rs)
    rs = PhEditor::engine().findSubsystem<PhResourceServer>();
  if (!rs)
    return {};

  QVariantList result;
  std::unordered_set<std::string> seen;

  // Resources already created in the ResourceServer
  for (const auto &id : rs->createdIds()) {
    auto resource = rs->findById(id);
    if (!resource)
      continue;
    auto *resType = resource->typeInfo();
    if (!resType)
      continue;
    if (resType->isOfferedFor(targetType)) {
      QVariantMap entry;
      entry["id"] = QString::fromStdString(resource->id());
      const auto &name = resource->name();
      entry["name"] =
          QString::fromStdString(name.empty() ? resource->id() : name);
      result.append(entry);
      seen.insert(resource->id());
    }
  }

  // Project assets of a matching type, not yet opened (loaded on assignment)
  if (!as)
    as = PhEditor::engine().findSubsystem<PhAssetServer>();
  if (as && targetType) {
    for (const auto *asset : as->allAssets()) {
      if (!asset || !asset->isValid() || seen.count(asset->id))
        continue;
      auto *assetType = PhTypeRegistry::findType(asset->typeName);
      if (!assetType || !assetType->isOfferedFor(targetType))
        continue;
      // Of a plugin running on that the project does not use: by its type, or
      // by the mount it is in.
      if (!PhTypeRegistry::isOffered(assetType) ||
          !as->isOffered(as->pathForId(asset->id)))
        continue;
      QVariantMap entry;
      entry["id"] = QString::fromStdString(asset->id);
      entry["name"] = QString::fromStdString(
          asset->originalName.empty() ? asset->id : asset->originalName);
      result.append(entry);
      seen.insert(asset->id);
    }
  }
  return result;
}

QVariantList PhPropertyModel::getRefCandidates(const QString &typeName) const {
  return phRefCandidates(typeName, _rs, _as);
}

static std::optional<PhScenePropertyEdit>
makeRefPropertyEdit(PhObject *comp, std::string propName,
                    std::shared_ptr<PhResource> resource);
static std::optional<PhScenePropertyEdit>
makeRefListElementEdit(PhObject *comp, std::string propName, int index,
                       std::shared_ptr<PhResource> resource);

// Both a drag-and-drop and a picker choice land here, so an id resolves the
// same way whichever way the user assigned it.
std::shared_ptr<PhResource> phResolveResourceById(const QString &objectId,
                                                  PhResourceServer *rs,
                                                  PhAssetServer *as) {
  if (objectId.isEmpty())
    return nullptr;

  if (!rs)
    rs = PhEditor::engine().findSubsystem<PhResourceServer>();
  if (!rs)
    return nullptr;

  if (auto resource = rs->findById(objectId.toStdString()))
    return resource;

  // Candidate may be a project asset not yet opened — load it on demand.
  if (!as)
    as = PhEditor::engine().findSubsystem<PhAssetServer>();
  if (as)
    as->openAssetById(objectId.toStdString());
  return rs->findById(objectId.toStdString());
}

std::shared_ptr<PhResource>
PhPropertyModel::resolveResourceById(const QString &objectId) {
  return phResolveResourceById(objectId, _rs, _as);
}

// Asset-path assignment goes through the same PhDropServer resolution a scene
// drop uses, so "<path>#<localId>" sub-asset handling lives in one place.
std::shared_ptr<PhResource> phResolveAssetResource(const QString &assetPath) {
  auto &drops = PhEditor::engine().getSubsystem<PhDropServer>();

  const std::string ref = assetPath.toStdString();
  PhDropPayload payload;
  payload.kind = PhDropPayload::Kind::Asset;
  payload.path = PhSubAsset::ownerOf(ref);
  payload.fragment = PhSubAsset::localOf(ref);
  return drops.resolveResource(payload);
}

std::shared_ptr<PhResource>
PhPropertyModel::resolveAssetResource(const QString &assetPath) {
  return phResolveAssetResource(assetPath);
}

// Permissive where the property does not say what it refers to.
static bool resourceMatches(PhTypeInfo *referred, const PhResource &resource) {
  return !referred || resource.typeInfo()->isOfferedFor(referred);
}

static std::optional<PhScenePropertyEdit>
makeRefPropertyEdit(PhObject *comp, std::string propName,
                    std::shared_ptr<PhResource> resource) {
  if (!comp)
    return std::nullopt;
  if (propName.starts_with(kMemberRow))
    return makeMemberEdit(
        comp, propName, QString::fromStdString(resource ? resource->id() : ""),
        resource.get());

  auto *typeInfo = comp->typeInfo();
  if (!typeInfo)
    return std::nullopt;

  auto *prop = typeInfo->resolveProperty(propName, comp, nullptr);
  if (!prop || prop->isReadOnly())
    return std::nullopt;
  if (resource && !resourceMatches(prop->refType(), *resource))
    return std::nullopt;

  auto *propType = prop->type();
  const std::type_info *valueType = nullptr;
  if (propType) {
    valueType = &propType->typeInfo();
  } else if (resource) {
    const PhResource &value = *resource;
    valueType = &typeid(value);
  }
  return PhScenePropertyEdit{
      PhRef<PhObject>(comp), std::move(propName),
      PhVariant::fromSharedPtr(std::static_pointer_cast<void>(resource),
                               valueType)};
}

static std::optional<PhScenePropertyEdit>
makeRefListElementEdit(PhObject *comp, std::string propName, int index,
                       std::shared_ptr<PhResource> resource) {
  if (!comp)
    return std::nullopt;
  auto *typeInfo = comp->typeInfo();
  if (!typeInfo)
    return std::nullopt;
  void *owner = comp;
  auto *prop = typeInfo->resolveProperty(propName, comp, &owner);
  if (!prop || prop->isReadOnly() || !prop->elementRefType())
    return std::nullopt;
  if (resource && !resourceMatches(prop->elementRefType(), *resource))
    return std::nullopt;

  PhVariant cur = prop->getValue(owner);
  void *ptr = cur.isRawRef()      ? cur.rawPtr()
              : cur.isObjectRef() ? cur.objectRef().get()
                                  : nullptr;
  auto *subType = ptr ? PhTypeRegistry::findType(&cur.typeInfo()) : nullptr;
  if (!subType || !subType->isContainer())
    return std::nullopt;
  auto *ci = subType->containerInfo();
  // Addressed the way its container addresses rows: a map has no setAt, and
  // calling one is not an error -- it simply does nothing.
  if (!phSetContainerElementAt(
          ci, ptr, index,
          PhVariant::fromSharedPtr(std::static_pointer_cast<void>(resource),
                                   &prop->elementRefType()->typeInfo())))
    return std::nullopt;
  return PhScenePropertyEdit{PhRef<PhObject>(comp), std::move(propName),
                             std::move(cur)};
}

std::shared_ptr<PhResource> phReferredByRowEdit(const QVariant &value) {
  const QVariantMap edit = value.toMap();
  if (edit.contains("ref"))
    return phResolveResourceById(edit["ref"].toString());
  if (edit.contains("asset"))
    return phResolveAssetResource(edit["asset"].toString());
  return nullptr;
}

// Sets one property of a row that is an object of its own.
static bool setRecordMember(PhTypeInfo *type, void *record,
                            const QVariantMap &edit,
                            const std::shared_ptr<PhResource> &referred) {
  void *owner = record;
  auto *prop = type->resolveProperty(edit["member"].toString().toStdString(),
                                     record, &owner);
  if (!prop || prop->isReadOnly())
    return false;
  if (PhTypeInfo *wanted = prop->refType()) {
    const bool cleared =
        edit.contains("ref") && edit["ref"].toString().isEmpty();
    if (referred ? !resourceMatches(wanted, *referred) : !cleared)
      return false;
    return prop->setValue(owner, PhVariant::fromSharedPtr(
                                     std::static_pointer_cast<void>(referred),
                                     &wanted->typeInfo()));
  }
  if (prop->enumInfo())
    return prop->setValue(
        owner, PhVariant(static_cast<int64_t>(edit["value"].toLongLong())));
  PhVariant value;
  return phVariantFromQVariant(prop->getValue(owner), edit["value"], value) &&
         prop->setValue(owner, value);
}

// Replace one scalar element's value (from the inspector), commit whole list.
//
// The one edit that stays here rather than in PhPropertyEdits: it is the only
// one that has to read a value QML wrote, and that conversion is this file's.
std::optional<PhVariant> phListElementFromQml(
    void *object, PhTypeInfo *type, const std::string &propName, int index,
    const QVariant &qvalue, const std::shared_ptr<PhResource> &referred) {
  PhVariant cur;
  void *ptr = nullptr;
  const PhPropertyInfo *prop = nullptr;
  auto *ci = phResolveListProperty(object, type, propName, cur, ptr, &prop);
  if (!ci || index < 0 || index >= static_cast<int>(ci->getSize(ptr)))
    return std::nullopt;
  const std::vector<PhVariant> keys = phContainerKeys(ci, ptr);
  PhVariant newElem;
  if (phElementKind(prop, ci) == "record") {
    newElem = phContainerElementAt(ci, ptr, static_cast<size_t>(index), keys);
    PhTypeInfo *record = newElem.isObjectRef()
                             ? PhTypeRegistry::findType(&newElem.typeInfo())
                             : nullptr;
    if (!record || !setRecordMember(record, newElem.objectRef().get(),
                                    qvalue.toMap(), referred))
      return std::nullopt;
  } else if (!phVariantFromQVariant(
                 phContainerElementAt(ci, ptr, static_cast<size_t>(index),
                                      keys),
                 qvalue, newElem))
    return std::nullopt;
  if (!phSetContainerElementAt(ci, ptr, index, newElem))
    return std::nullopt;
  return cur;
}

std::optional<PhScenePropertyEdit>
phMakeListValueEdit(PhObject *comp, std::string propName, int index,
                    const QVariant &qvalue,
                    const std::shared_ptr<PhResource> &referred) {
  auto value = comp ? phListElementFromQml(comp, comp->typeInfo(), propName,
                                           index, qvalue, referred)
                    : std::nullopt;
  return phAsPropertyEdit(comp, std::move(propName), std::move(value));
}

std::optional<PhScenePropertyEdit>
phMakeValueEdit(PhObject *object, std::string propName, const QVariant &value) {
  if (propName.starts_with(kPinRow)) {
    auto *node = dynamic_cast<PhGraphNode *>(object);
    auto *pin = node && !node->isLockedInHierarchy()
                    ? node->findInput(propName.substr(kPinRow.size()))
                    : nullptr;
    if (!pin)
      return std::nullopt;
    return PhScenePropertyEdit{
        PhRef<PhObject>(pin), "value",
        valueOfKind(pin->dataType(), value, pin->value())};
  }
  if (propName.starts_with(kMemberRow))
    return makeMemberEdit(object, propName, value);
  PhVariant converted;
  if (!phResolveAndConvert(object, propName, value, converted))
    return std::nullopt;
  return PhScenePropertyEdit{PhRef<PhObject>(object), std::move(propName),
                             std::move(converted)};
}

// An object reference stores the id it was given: there is no resource to
// resolve, and looking one up would find nothing and drop the edit.
std::optional<PhScenePropertyEdit>
phMakeRefEdit(PhObject *object, std::string propName, const std::string &id,
              std::shared_ptr<PhResource> resource) {
  if (propName.starts_with(kMemberRow))
    return makeMemberEdit(object, propName, QString::fromStdString(id),
                          resource.get());
  if (propName.starts_with(kPinRow))
    return phMakeValueEdit(object, std::move(propName),
                           QString::fromStdString(id));
  auto *typeInfo = object ? object->typeInfo() : nullptr;
  void *owner = object;
  auto *prop =
      typeInfo ? typeInfo->resolveProperty(propName, object, &owner) : nullptr;
  if (!prop || prop->isReadOnly())
    return std::nullopt;
  if (phIsObjectRef(prop) || isGraphRef(prop))
    return PhScenePropertyEdit{PhRef<PhObject>(object), std::move(propName),
                               PhVariant(id)};
  if (!id.empty() && !resource)
    return std::nullopt;
  if (resource && !resourceMatches(prop->refType(), *resource))
    return std::nullopt;
  auto *propType = prop->type();
  const std::type_info *valueType = nullptr;
  if (propType) {
    valueType = &propType->typeInfo();
  } else if (resource) {
    const PhResource &value = *resource;
    valueType = &typeid(value);
  }
  return PhScenePropertyEdit{
      PhRef<PhObject>(object), std::move(propName),
      PhVariant::fromSharedPtr(std::static_pointer_cast<void>(resource),
                               valueType)};
}

std::optional<PhScenePropertyEdit>
phMakeNewAssetEdit(PhObject *object, std::string propName,
                   const std::string &id,
                   std::shared_ptr<PhResource> resource) {
  auto *type = object ? object->typeInfo() : nullptr;
  const auto *prop =
      type ? type->resolveProperty(propName, nullptr, nullptr) : nullptr;
  if (prop && prop->refType())
    return phMakeRefEdit(object, std::move(propName), id, std::move(resource));
  return phMakeValueEdit(object, std::move(propName),
                         QString::fromStdString(id));
}

std::optional<PhScenePropertyEdit>
phMakeRefListElementEdit(PhObject *object, std::string propName, int index,
                         const std::string &id,
                         std::shared_ptr<PhResource> resource) {
  auto *typeInfo = object ? object->typeInfo() : nullptr;
  void *owner = object;
  auto *prop =
      typeInfo ? typeInfo->resolveProperty(propName, object, &owner) : nullptr;
  if (phIsObjectRefElement(prop))
    return phMakeListStringElementEdit(object, std::move(propName), index, id);
  if (!id.empty() && !resource)
    return std::nullopt;
  return makeRefListElementEdit(object, std::move(propName), index,
                                std::move(resource));
}

bool PhPropertyModel::assignRefProperty(PhObject *comp, const QString &propName,
                                        const QString &objectId) {
  auto resource = resolveResourceById(objectId);
  if (!objectId.isEmpty() && !resource)
    return false;

  auto edit = makeRefPropertyEdit(comp, propName.toStdString(), resource);
  if (!edit)
    return false;
  applyResourceProperty(edit->target.get(), std::move(edit->name),
                        std::move(edit->value));
  return true;
}

bool PhPropertyModel::assignRefPropertyFromAsset(PhObject *comp,
                                                 const QString &propName,
                                                 const QString &assetPath) {
  auto resource = resolveAssetResource(assetPath);
  if (!resource)
    return false;

  auto edit = makeRefPropertyEdit(comp, propName.toStdString(), resource);
  if (!edit)
    return false;
  applyResourceProperty(edit->target.get(), std::move(edit->name),
                        std::move(edit->value));
  return true;
}

void PhPropertyModel::setComponentRefListElement(int componentIndex,
                                                 const QString &propName,
                                                 int index,
                                                 const QString &objectId) {
  if (_nodeId.empty())
    return;
  // An object slot *is* the id: there is no resource to resolve, and looking
  // one up would find nothing and drop the edit on the floor.
  if (isObjectRefListProperty(_componentsSnapshot, componentIndex, propName)) {
    if (hasSceneId(_sceneId)) {
      if (auto runtime = runtimeForSceneId(_sceneId)) {
        const std::string nodeId = _nodeId;
        runtime->postPropertyEdit(
            0,
            [nodeId, componentIndex, propertyName = propName.toStdString(),
             index, id = objectId.toStdString()](
                PhScene &runtimeScene) -> std::optional<PhScenePropertyEdit> {
              return phMakeListStringElementEdit(
                  componentAt(
                      findSceneNodeById<PhSceneNode>(runtimeScene, nodeId),
                      componentIndex),
                  propertyName, index, id);
            },
            _cs);
        refreshAfterRuntimePropertyEdit(runtime,
                                        [this] { refreshFromLocalEdit(); });
      }
    }
    return;
  }
  std::shared_ptr<PhResource> resource; // empty id -> null clears the slot
  if (!objectId.isEmpty()) {
    resource = resolveResourceById(objectId);
    if (!resource)
      return;
  }

  if (hasSceneId(_sceneId)) {
    if (auto runtime = runtimeForSceneId(_sceneId)) {
      const std::string nodeId = _nodeId;
      runtime->postPropertyEdit(
          0,
          [nodeId, componentIndex, propertyName = propName.toStdString(), index,
           resource](
              PhScene &runtimeScene) -> std::optional<PhScenePropertyEdit> {
            return makeRefListElementEdit(
                componentAt(
                    findSceneNodeById<PhSceneNode>(runtimeScene, nodeId),
                    componentIndex),
                propertyName, index, resource);
          },
          _cs);
      refreshAfterRuntimePropertyEdit(runtime,
                                      [this] { refreshFromLocalEdit(); });
      return;
    }
  }
}

void PhPropertyModel::setComponentRefListElementFromAsset(
    int componentIndex, const QString &propName, int index,
    const QString &assetPath) {
  if (_nodeId.empty())
    return;
  auto resource = resolveAssetResource(assetPath);
  if (!resource)
    return;

  if (hasSceneId(_sceneId)) {
    if (auto runtime = runtimeForSceneId(_sceneId)) {
      const std::string nodeId = _nodeId;
      runtime->postPropertyEdit(
          0,
          [nodeId, componentIndex, propertyName = propName.toStdString(), index,
           resource](
              PhScene &runtimeScene) -> std::optional<PhScenePropertyEdit> {
            return makeRefListElementEdit(
                componentAt(
                    findSceneNodeById<PhSceneNode>(runtimeScene, nodeId),
                    componentIndex),
                propertyName, index, resource);
          },
          _cs);
      refreshAfterRuntimePropertyEdit(runtime,
                                      [this] { refreshFromLocalEdit(); });
      return;
    }
  }
}

// Shared driver for whole-list mutations (append/remove/scalar-edit) on a 3D
// component. Routes through the owning scene runtime; `make` builds the edit
// from the component resolved inside the runtime task. Mirrors the per-slot
// ref-list edit paths above.
void PhPropertyModel::applyComponentListEdit(
    int componentIndex, const QString &propName,
    std::function<std::optional<PhScenePropertyEdit>(PhObject *)> make) {
  if (_nodeId.empty())
    return;

  if (hasSceneId(_sceneId)) {
    if (auto runtime = runtimeForSceneId(_sceneId)) {
      const std::string nodeId = _nodeId;
      runtime->postPropertyEdit(
          0,
          [nodeId, componentIndex,
           make](PhScene &runtimeScene) -> std::optional<PhScenePropertyEdit> {
            return make(componentAt(
                findSceneNodeById<PhSceneNode>(runtimeScene, nodeId),
                componentIndex));
          },
          _cs);
      refreshAfterRuntimePropertyEdit(runtime,
                                      [this] { refreshFromLocalEdit(); });
      return;
    }
  }
}

void PhPropertyModel::appendComponentListElement(int componentIndex,
                                                 const QString &propName,
                                                 const QVariant &value) {
  applyComponentListEdit(componentIndex, propName,
                         [pn = propName.toStdString(),
                          row = phListRowFromQml(value)](PhObject *comp) {
                           return phMakeListResizeEdit(comp, pn,
                                                       /*append=*/true,
                                                       /*eraseIndex=*/-1, row);
                         });
}

void PhPropertyModel::removeComponentListElementAt(int componentIndex,
                                                   const QString &propName,
                                                   int index) {
  applyComponentListEdit(componentIndex, propName,
                         [pn = propName.toStdString(), index](PhObject *comp) {
                           return phMakeListResizeEdit(comp, pn,
                                                       /*append=*/false, index);
                         });
}

void PhPropertyModel::setComponentListElementKey(int componentIndex,
                                                 const QString &propName,
                                                 int index,
                                                 const QString &key) {
  applyComponentListEdit(componentIndex, propName,
                         [pn = propName.toStdString(), index,
                          k = key.toStdString()](PhObject *comp) {
                           return phMakeMapKeyEdit(comp, pn, index, k);
                         });
}

void PhPropertyModel::setComponentListElementValue(int componentIndex,
                                                   const QString &propName,
                                                   int index,
                                                   const QVariant &value) {
  const QVariant plain = phPlainQmlValue(value);
  applyComponentListEdit(
      componentIndex, propName,
      [pn = propName.toStdString(), index, plain,
       referred = phReferredByRowEdit(plain)](PhObject *comp) {
        return phMakeListValueEdit(comp, pn, index, plain, referred);
      });
}

void PhPropertyModel::moveComponentListElement(int componentIndex,
                                               const QString &propName,
                                               int from, int to) {
  applyComponentListEdit(
      componentIndex, propName,
      [pn = propName.toStdString(), from, to](PhObject *comp) {
        return phMakeListMoveEdit(comp, pn, from, to);
      });
}

void PhPropertyModel::setRefProperty(int componentIndex,
                                     const QString &propName,
                                     const QString &objectId) {
  if (_nodeId.empty())
    return;
  // An object reference (a script's exported PhObject, a graph node's target)
  // *is* the id: there is no resource to resolve, and looking one up would find
  // nothing and drop the edit on the floor.
  if (isObjectRefProperty(_componentsSnapshot, componentIndex, propName)) {
    setComponentProperty(componentIndex, propName, objectId);
    return;
  }
  auto resource = resolveResourceById(objectId);
  if (!objectId.isEmpty() && !resource)
    return;

  if (hasSceneId(_sceneId)) {
    if (auto runtime = runtimeForSceneId(_sceneId)) {
      const std::string nodeId = _nodeId;
      postEdit(
          runtime, 0,
          [nodeId, componentIndex](PhScene &scene) -> PhObject * {
            return componentAt(findSceneNodeById<PhSceneNode>(scene, nodeId),
                               componentIndex);
          },
          [propertyName = propName.toStdString(), resource](PhObject *object) {
            return makeRefPropertyEdit(object, propertyName, resource);
          });
      refreshAfterRuntimePropertyEdit(runtime,
                                      [this] { refreshFromLocalEdit(); });
      return;
    }
  }
}

void PhPropertyModel::setRefPropertyFromAsset(int componentIndex,
                                              const QString &propName,
                                              const QString &assetPath) {
  if (_nodeId.empty())
    return;
  auto resource = resolveAssetResource(assetPath);
  if (!resource)
    return;

  if (hasSceneId(_sceneId)) {
    if (auto runtime = runtimeForSceneId(_sceneId)) {
      const std::string nodeId = _nodeId;
      postEdit(
          runtime, 0,
          [nodeId, componentIndex](PhScene &scene) -> PhObject * {
            return componentAt(findSceneNodeById<PhSceneNode>(scene, nodeId),
                               componentIndex);
          },
          [propertyName = propName.toStdString(), resource](PhObject *object) {
            return makeRefPropertyEdit(object, propertyName, resource);
          });
      refreshAfterRuntimePropertyEdit(runtime,
                                      [this] { refreshFromLocalEdit(); });
      return;
    }
  }
}

void PhPropertyModel::newComponentAsset(int componentIndex, const QString &name,
                                        const QString &typeName) {
  auto runtime = runtimeForSceneId(_sceneId);
  const std::string nodeId = _nodeId;
  const QString id = PhEditor::instance().newAsset(typeName);
  if (id.isEmpty() || nodeId.empty() || !runtime)
    return;
  postEdit(
      runtime, 0,
      [nodeId, componentIndex](PhScene &scene) -> PhObject * {
        return componentAt(findSceneNodeById<PhSceneNode>(scene, nodeId),
                           componentIndex);
      },
      [name = name.toStdString(), id = id.toStdString(),
       resource = resolveResourceById(id)](PhObject *object) {
        return phMakeNewAssetEdit(object, name, id, resource);
      });
  refreshAfterRuntimePropertyEdit(runtime, [this] { refreshFromLocalEdit(); });
}

bool PhPropertyModel::scenePlaying() const { return _scenePlaying; }

void PhPropertyModel::runComponentAction(int componentIndex,
                                         const QString &method) {
  auto runtime = runtimeForSceneId(_sceneId);
  if (_nodeId.empty() || !runtime)
    return;
  runtime->postTask([nodeId = _nodeId, componentIndex,
                     method = method.toStdString()](PhScene &scene) {
    PhObject *component = componentAt(
        findSceneNodeById<PhSceneNode>(scene, nodeId), componentIndex);
    auto *type = component ? component->typeInfo() : nullptr;
    const auto *action = type ? type->findMethod(method) : nullptr;
    if (action && !action->meta(PhMeta::ComponentAction).empty())
      type->invoke(method, component);
  });
}

void PhPropertyModel::setComponentProperty(int componentIndex,
                                           const QString &name,
                                           const QVariant &value) {
  if (_nodeId.empty())
    return;

  if (hasSceneId(_sceneId)) {
    if (auto runtime = runtimeForSceneId(_sceneId)) {
      const std::string nodeId = _nodeId;
      const std::string sceneId = _sceneId;
      const uint64_t sessionId =
          _sceneEditSessionActive && _sceneEditSessionSceneId == sceneId
              ? _sceneEditSessionId
              : 0;
      postEdit(
          runtime, sessionId,
          [nodeId, componentIndex](PhScene &scene) -> PhObject * {
            return componentAt(findSceneNodeById<PhSceneNode>(scene, nodeId),
                               componentIndex);
          },
          [propertyName = name.toStdString(),
           value = phPlainQmlValue(value)](PhObject *object) {
            return phMakeValueEdit(object, propertyName, value);
          });
      refreshAfterRuntimePropertyEdit(runtime,
                                      [this] { refreshFromLocalEdit(); });
      return;
    }
  }
}

// --- Dropping a script onto the component list -----------------------------
//
// The other way round from Add Component: the class comes from the asset the
// user is holding rather than from a menu. Which class is the engine's decision
// (PhDropServer), exactly as it is for a drop onto an outliner row -- this only
// knows which node is being looked at.

namespace {
// Where a script dropped on the panel's node lands: a component of the node's
// own kind.
PhDropSlot componentSlotFor(const QString &nodeTypeName) {
  PhDropSlot slot;
  slot.componentBase =
      phNodeComponentBase(PhTypeRegistry::findType(nodeTypeName.toStdString()));
  return slot;
}
} // namespace

bool PhPropertyModel::canDropComponent(const QString &descriptor) const {
  // Nothing selected takes no drop at all.
  if (_nodeId.empty())
    return false;
  return PhDragItem::canDropAny(descriptor, PhDropTarget::Component);
}

bool PhPropertyModel::dropComponent(const QString &descriptor) {
  std::vector<std::pair<PhDropPayload, PhDropSlot>> scripts;
  for (const PhDragItem &item : PhDragItem::parseAll(descriptor)) {
    PhDropSlot slot = componentSlotFor(_nodeTypeNameSnapshot);
    // A dragged class row already names one ("class:Spinner").
    const std::string fragment = item.fragment.toStdString();
    if (fragment.starts_with("class:"))
      slot.scriptClassName = fragment.substr(6);
    if (resolveScriptSlot(item.toPayload(), slot))
      scripts.emplace_back(item.toPayload(), std::move(slot));
  }
  return addScriptComponents(std::move(scripts));
}

bool PhPropertyModel::attachScriptAsset(const QString &assetPath) {
  PhDropPayload payload;
  payload.kind = PhDropPayload::Kind::Asset;
  payload.typeName = "ScriptResource";
  payload.path = assetPath.toStdString();
  PhDropSlot slot = componentSlotFor(_nodeTypeNameSnapshot);
  if (!resolveScriptSlot(payload, slot))
    return false;
  return addScriptComponents({{payload, slot}});
}

bool PhPropertyModel::resolveScriptSlot(const PhDropPayload &payload,
                                        PhDropSlot &slot) {
  auto &drops = PhEditor::engine().getSubsystem<PhDropServer>();
  auto &scripting = PhEditor::engine().getSubsystem<PhScriptingServer>();
  if (!hasSceneId(_sceneId) || _nodeId.empty())
    return false;
  if (drops.resolve(PhDropTarget::Component, payload, slot))
    return true;

  // Ambiguous: several classes and none named. Ask rather than guess.
  auto script = std::dynamic_pointer_cast<PhScriptResource>(
      drops.resolveResource(payload));
  const auto classes = scripting.classesOfScript(script);
  if (classes.size() < 2)
    return false;
  QMenu menu(qobject_cast<QWidget *>(parent()));
  for (const PhScriptClass &cls : classes)
    menu.addAction(QString::fromStdString(cls.name));
  QAction *chosen = menu.exec(QCursor::pos());
  if (!chosen)
    return false;
  slot.scriptClassName = chosen->text().toStdString();
  return static_cast<bool>(
      drops.resolve(PhDropTarget::Component, payload, slot));
}

bool PhPropertyModel::addScriptComponents(
    std::vector<std::pair<PhDropPayload, PhDropSlot>> scripts) {
  auto &drops = PhEditor::engine().getSubsystem<PhDropServer>();
  if (scripts.empty())
    return false;
  // Each node gets its own instance of each class: resolved once per node.
  std::vector<std::function<std::shared_ptr<PhComponent>()>> makers;
  for (const auto &[payload, slot] : scripts)
    makers.push_back([&drops, payload, slot] {
      return drops.resolve(PhDropTarget::Component, payload, slot).component;
    });
  return addToSelection(makers, true);
}

// ──────────────────────────────────────────────────────────────────────────
// Component cards
// ──────────────────────────────────────────────────────────────────────────

namespace {

QString clipboardText() {
  const QClipboard *clipboard = QGuiApplication::clipboard();
  return clipboard ? clipboard->text() : QString();
}

// The copy text of the component at `index` on `nodeId`, read where it lives.
std::string componentCopy(const std::shared_ptr<PhSceneRuntime> &runtime,
                          const std::string &nodeId, int index) {
  std::string text;
  if (runtime)
    runtime->runTaskSync(
        [&text, &nodeId, index](PhScene &scene) {
          if (auto *component = componentAt(
                  findSceneNodeById<PhSceneNode>(scene, nodeId), index))
            text = phCopyComponent(*component);
        },
        PhSceneRuntime::Publish::WithNextStep);
  return text;
}

std::vector<const PhTypeInfo *> presentTypesOf(const QVariantList &cards) {
  std::vector<const PhTypeInfo *> types;
  for (const QVariant &card : cards)
    types.push_back(PhTypeRegistry::findType(
        card.toMap().value("typeName").toString().toStdString()));
  return types;
}

} // namespace

void PhPropertyModel::refreshComponents() { refreshFromLocalEdit(); }

void PhPropertyModel::setComponentValues(
    int index, std::function<std::unique_ptr<PhCommand>(PhObject *)> make) {
  const std::string nodeId = _nodeId;
  if (nodeId.empty() || !make)
    return;
  auto *commandServer = _cs;
  postSceneMutationTask(
      _sceneId,
      [nodeId, index, make, others = _selectionOthers,
       commandServer](PhScene &scene) {
        PhObject *active =
            componentAt(findSceneNodeById<PhSceneNode>(scene, nodeId), index);
        if (!active)
          return;
        std::vector<PhObject *> targets{active};
        for (auto *other : counterparts(scene, active, others, "enabled"))
          targets.push_back(other);
        std::vector<std::unique_ptr<PhCommand>> planned;
        for (auto *target : targets)
          if (auto command = make(target))
            planned.push_back(std::move(command));
        if (planned.empty())
          return;
        const std::string label = planned.front()->name();
        PhCommandGroupScope group(commandServer, planned.size(), label);
        for (auto &command : planned) {
          if (commandServer)
            commandServer->execute(std::move(command));
          else
            command->execute();
        }
      },
      [this] { refreshComponents(); });
}

void PhPropertyModel::resetComponent(int index) {
  setComponentValues(
      index, [](PhObject *component) -> std::unique_ptr<PhCommand> {
        auto command = std::make_unique<PhResetComponentCommand>(component);
        if (!command->changesAnything())
          return nullptr;
        return command;
      });
}

void PhPropertyModel::setComponentCommand(int index,
                                          const std::string &command) {
  setComponentValues(
      index, [command](PhObject *component) -> std::unique_ptr<PhCommand> {
        std::string why;
        auto made = phCreateCommand(
            command,
            PhArchive::object({{"args", PhArchive::array({component->id()})}}),
            &why);
        if (!made)
          PH_LOG_WARN("{}: {}", command, why);
        return made;
      });
}

void PhPropertyModel::saveFontSet(int index) {
  // As they are now: the dialog is there for a while.
  const std::string sceneId = _sceneId, nodeId = _nodeId;
  const std::vector<std::string> others = _selectionOthers;
  auto runtime = runtimeForSceneId(sceneId);
  if (nodeId.empty() || !runtime)
    return;
  std::optional<PhFontSet> fonts;
  runtime->runTaskSync(
      [&fonts, &nodeId, index](PhScene &scene) {
        if (auto *text = componentAt(
                findSceneNodeById<PhSceneNode>(scene, nodeId), index))
          fonts = phFontSetOf(*text);
      },
      PhSceneRuntime::Publish::WithNextStep);
  if (!fonts)
    return;
  *fonts = PhFontSetResource::unfolded(std::move(*fonts));
  QStringList names;
  for (const PhRef<PhFontResource> &font : {fonts->font, fonts->fallbackFont})
    if (font && !font->name().empty())
      names << QString::fromStdString(font->name());
  const QString path = phCreateAskedAsset(QStringLiteral("FontSetResource"),
                                          names.join(QStringLiteral(" + ")));
  if (path.isEmpty())
    return;
  const auto set =
      phKeepFontSet(PhEditor::engine().getSubsystem<PhAssetServer>(),
                    path.toStdString(), std::move(*fonts));
  if (!set) {
    PhEditor::instance().warn(
        tr("Save as Font Set"),
        tr("Could not save it:\n%1").arg(QDir::toNativeSeparators(path)));
    return;
  }
  auto *commandServer = _cs;
  postSceneMutationTask(
      sceneId,
      [nodeId, index, set, others, commandServer](PhScene &scene) {
        PhObject *active =
            componentAt(findSceneNodeById<PhSceneNode>(scene, nodeId), index);
        if (!active)
          return;
        std::vector<PhObject *> texts{active};
        for (auto *other : counterparts(scene, active, others, "font"))
          texts.push_back(other);
        PhCommandGroupScope group(commandServer, texts.size(), "Use font set");
        for (PhObject *text : texts)
          phUseFontSet(commandServer, *text, set);
      },
      [this] { refreshComponents(); });
}

void PhPropertyModel::showTextStyles(int index) {
  // As it is now: the dialog is there for a while.
  auto runtime = runtimeForSceneId(_sceneId);
  const std::string nodeId = _nodeId;
  if (nodeId.empty() || !runtime)
    return;
  PhTextStyles::Sample sample;
  std::optional<PhTextStyles::Style> now;
  runtime->runTaskSync(
      [&](PhScene &scene) {
        if (auto *layer = findSceneNodeById<PhLayer>(scene, nodeId)) {
          sample = PhTextStyles::sampleOf(*layer);
          now = PhTextStyles::of(*layer);
        }
      },
      PhSceneRuntime::Publish::WithNextStep);
  if (!now)
    return;
  auto *dialog = new PhTextStylesDialog(std::move(sample), std::move(*now),
                                        qobject_cast<QWidget *>(parent()));
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  // Nothing else can be selected meanwhile.
  connect(dialog, &QDialog::accepted, this, [this, dialog, index, nodeId] {
    if (const auto style = dialog->style(); style && _nodeId == nodeId)
      useTextStyle(index, *style);
  });
  dialog->open();
}

void PhPropertyModel::useTextStyle(int index,
                                   const PhTextStyles::Style &style) {
  if (_nodeId.empty())
    return;
  postSceneMutationTask(
      _sceneId,
      [nodeId = _nodeId, index, style, others = _selectionOthers,
       commandServer = _cs](PhScene &scene) {
        PhObject *active =
            componentAt(findSceneNodeById<PhSceneNode>(scene, nodeId), index);
        if (!active)
          return;
        std::vector<PhObject *> texts{active};
        for (auto *other : counterparts(scene, active, others, "fill"))
          texts.push_back(other);
        PhCommandGroupScope group(commandServer, texts.size(),
                                  "Use Text Style");
        for (PhObject *text : texts)
          if (auto *component = dynamic_cast<PhComponent *>(text))
            if (auto *layer = dynamic_cast<PhLayer *>(component->ownerNode()))
              PhTextStyles::use(commandServer, *layer, style);
      },
      [this] { refreshComponents(); });
}

void PhPropertyModel::pasteComponentValues(int index) {
  setComponentValues(index,
                     [copy = clipboardText().toStdString()](
                         PhObject *component) -> std::unique_ptr<PhCommand> {
                       auto command =
                           std::make_unique<PhPasteComponentValuesCommand>(
                               component, copy);
                       if (!command->changesAnything())
                         return nullptr;
                       return command;
                     });
}

void PhPropertyModel::copyComponent(int index) {
  auto runtime = runtimeForSceneId(_sceneId);
  if (_nodeId.empty() || !runtime)
    return;
  const std::string text = componentCopy(runtime, _nodeId, index);
  if (text.empty())
    return;
  if (QClipboard *clipboard = QGuiApplication::clipboard())
    clipboard->setText(QString::fromStdString(text));
}

void PhPropertyModel::pasteComponentAsNew() {
  // Made here, one per node: making one may resolve a script (an asset read).
  const std::string text = clipboardText().toStdString();
  addToSelection({[text] { return phPasteComponent(text); }}, false);
}

void PhPropertyModel::duplicateComponent(int index) {
  const std::string nodeId = _nodeId;
  auto copy = phPasteComponent(
      componentCopy(runtimeForSceneId(_sceneId), nodeId, index));
  if (!copy)
    return;
  auto *commandServer = _cs;
  postSceneMutationTask(
      _sceneId,
      [nodeId, index, copy, commandServer](PhScene &scene) {
        auto *node = findSceneNodeById<PhSceneNode>(scene, nodeId);
        if (!node || node->isLockedInHierarchy() ||
            !node->componentConflict(*copy).empty())
          return;
        // Right after the original, as Duplicate puts a node.
        const size_t at = static_cast<size_t>(index) + 1;
        if (commandServer)
          commandServer->execute(
              std::make_unique<PhAddComponentCommand>(node, copy, at));
        else
          node->insertNodeComponent(copy, at);
      },
      [this] { refreshComponents(); });
}

void PhPropertyModel::moveComponentOnNode(int index, int before, int step) {
  const std::string nodeId = _nodeId;
  if (nodeId.empty() || index < 0)
    return;
  auto *commandServer = _cs;
  postSceneMutationTask(
      _sceneId,
      [nodeId, index, before, step, commandServer](PhScene &scene) {
        auto *node = findSceneNodeById<PhSceneNode>(scene, nodeId);
        auto *component = componentAt(node, index);
        if (!component || component->isLockedInHierarchy() ||
            component->hasFlag(PhComponentFlag::OfModel))
          return;
        const auto all = node->nodeComponents();
        const int count = static_cast<int>(all.size());
        auto shown = [&all](int i) { return phIsListed(*all[i]); };
        int to = index;
        if (step != 0) {
          // The next card that way: an editor-only component has none.
          for (int i = index + step; i >= 0 && i < count; i += step)
            if (shown(i)) {
              to = i;
              break;
            }
        } else if (before < 0 || before >= count) {
          for (int i = count - 1; i >= 0; --i)
            if (shown(i)) {
              to = i;
              break;
            }
        } else {
          to = before > index ? before - 1 : before;
        }
        if (to == index)
          return;
        if (commandServer)
          commandServer->execute(std::make_unique<PhMoveComponentCommand>(
              node, static_cast<size_t>(index), static_cast<size_t>(to)));
        else
          node->moveComponent(component, static_cast<size_t>(to));
      },
      [this] { refreshComponents(); });
}

void PhPropertyModel::moveComponent(int index, int before) {
  moveComponentOnNode(index, before, 0);
}

void PhPropertyModel::moveComponentBy(int index, int step) {
  if (step != 0)
    moveComponentOnNode(index, -1, step);
}

void PhPropertyModel::showComponentMenu(int index) {
  const QVariantList &cards = _componentsSnapshot;
  int position = -1;
  for (int i = 0; i < cards.size(); ++i)
    if (cards[i].toMap().value("index").toInt() == index) {
      position = i;
      break;
    }
  if (position < 0)
    return;
  const QVariantMap card = cards[position].toMap();
  const QString typeName = card.value("typeName").toString();
  const bool nodeLocked = headerLocked();
  const bool locked = nodeLocked || card.value("locked").toBool();
  // A model's own stays as and where its file has it.
  const bool isFixed = locked || card.value("ofModel").toBool();
  const auto present = presentTypesOf(cards);
  const auto copied = phReadCopiedComponent(clipboardText().toStdString());
  // A copy of a component of this node's kind ("Component3d" onto a 3D node).
  const bool pasteable =
      copied && copied->kind == phNodeComponentBase(PhTypeRegistry::findType(
                                    _nodeTypeNameSnapshot.toStdString()));
  // Unique and exclusive components: a second one would be refused.
  auto conflictWith = [&present](const std::string &type) {
    const std::string conflict =
        phComponentConflict(PhTypeRegistry::findType(type), present);
    return conflict.empty()
               ? QString()
               : QObject::tr("Conflicts with %1")
                     .arg(phDisplayTypeName(QString::fromStdString(conflict)));
  };

  // Popped up rather than exec'd: an action rebuilds the cards, and a nested
  // event loop would let the delegate that asked be destroyed under it.
  auto *menu = new QMenu(qobject_cast<QWidget *>(parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->setToolTipsVisible(true);
  auto add = [this, menu](const QString &text, bool enabled,
                          std::function<void()> act,
                          const QString &toolTip = {}) {
    QAction *action = menu->addAction(text);
    action->setEnabled(enabled);
    action->setToolTip(toolTip);
    connect(action, &QAction::triggered, this, std::move(act));
  };

  add(tr("Reset"), !locked && card.value("canReset").toBool(),
      [this, index] { resetComponent(index); });
  if (typeName == QLatin1String("TextLayerComponent")) {
    menu->addSeparator();
    add(
        tr("Text Styles..."), !locked, [this, index] { showTextStyles(index); },
        tr("How it is filled, its outlines, shadows and glow, all at once"));
  }
  if (const PhTypeInfo *type = PhTypeRegistry::findType(typeName.toStdString());
      type && phHasFontSet(*type)) {
    menu->addSeparator();
    add(
        tr("Save as Font Set..."), !locked,
        [this, index] { saveFontSet(index); },
        tr("Keeps its fonts under a name, which other texts can then choose as "
           "their font"));
  }
  // What the type says can be done to one of it (PhMeta::ComponentCommands).
  if (const PhTypeInfo *type = PhTypeRegistry::findType(typeName.toStdString());
      type && !type->meta(PhMeta::ComponentCommands).empty()) {
    menu->addSeparator();
    std::istringstream words(type->meta(PhMeta::ComponentCommands));
    for (std::string command; words >> command;) {
      const PhTypeInfo *commandType = PhTypeRegistry::findType(command);
      add(typeLabel(commandType).value_or(QString::fromStdString(command)),
          !locked && commandType,
          [this, index, command] { setComponentCommand(index, command); });
    }
  }
  menu->addSeparator();
  add(tr("Move Up"), !isFixed && position > 0,
      [this, index] { moveComponentBy(index, -1); });
  add(tr("Move Down"), !isFixed && position < cards.size() - 1,
      [this, index] { moveComponentBy(index, 1); });
  menu->addSeparator();
  add(tr("Copy Component"), true, [this, index] { copyComponent(index); });
  const QString pasteConflict =
      pasteable ? conflictWith(copied->typeName) : QString();
  add(
      tr("Paste Component As New"),
      !nodeLocked && pasteable && pasteConflict.isEmpty(),
      [this] { pasteComponentAsNew(); }, pasteConflict);
  add(
      tr("Paste Component Values"),
      !locked && pasteable && copied->typeName == typeName.toStdString(),
      [this, index] { pasteComponentValues(index); },
      pasteable && copied->typeName != typeName.toStdString()
          ? tr("The clipboard holds a %1")
                .arg(
                    phDisplayTypeName(QString::fromStdString(copied->typeName)))
          : QString());
  const QString duplicateConflict = conflictWith(typeName.toStdString());
  add(
      tr("Duplicate Component"), !nodeLocked && duplicateConflict.isEmpty(),
      [this, index] { duplicateComponent(index); }, duplicateConflict);
  menu->addSeparator();
  add(tr("Remove Component"), !isFixed,
      [this, index] { removeComponentAt(index); });
  menu->addSeparator();
  add(tr("Collapse All"), true, [this] { setAllCardsCollapsed(true); });
  add(tr("Expand All"), true, [this] { setAllCardsCollapsed(false); });
  menu->popup(QCursor::pos());
}

// ──────────────────────────────────────────────────────────────────────────
// Property rows and the transform card
// ──────────────────────────────────────────────────────────────────────────

namespace {

// What the Transform card copies: every saved property the node's transform
// lock covers (a 3D node's rotation and its Euler hint, a layer's size).
// Reset leaves out those marked PhMeta::KeptOnReset.
std::vector<std::string> transformProperties(const PhObject &object,
                                             bool forReset) {
  std::vector<std::string> names;
  auto *node = dynamic_cast<const PhSceneNode *>(&object);
  auto *type = object.typeInfo();
  if (!node || !type)
    return names;
  for (PhTypeInfo *kind : nodeKindChain(type))
    for (size_t i = 0; i < kind->propertyCount(); ++i) {
      const PhPropertyInfo *property = kind->getPropertyAt(i);
      const std::string &name = property->name();
      if (property->isReadOnly() || property->meta(PhMeta::Transient) ||
          !node->coversTransform(name) ||
          (forReset && property->meta(PhMeta::KeptOnReset)) ||
          std::ranges::find(names, name) != names.end())
        continue;
      names.push_back(name);
    }
  return names;
}

// A transform copy pastes only onto a node of the same kind.
std::string transformKind(const QString &nodeTypeName) {
  return "transform:" + phNodeComponentBase(PhTypeRegistry::findType(
                            nodeTypeName.toStdString()));
}

} // namespace

std::function<PhObject *(PhScene &)>
PhPropertyModel::rowTarget(const QString &target, int index) const {
  if (target == "object") {
    if (_objectId.empty())
      return {};
    return [id = _objectId](PhScene &scene) {
      return findSceneObjectById(scene, id);
    };
  }
  const bool component = target == "component";
  const std::string nodeId = _nodeId;
  if (nodeId.empty() || (!component && target != "node"))
    return {};
  return [nodeId, index, component](PhScene &scene) -> PhObject * {
    auto *node = findSceneNodeById<PhSceneNode>(scene, nodeId);
    if (component)
      return componentAt(node, index);
    return node;
  };
}

std::string PhPropertyModel::copyRowValue(const QString &target, int index,
                                          const std::string &name) {
  if (target == "resource")
    return _resource ? phCopyPropertyValue(*_resource, name) : std::string();
  auto where = rowTarget(target, index);
  auto runtime = runtimeForSceneId(_sceneId);
  std::string text;
  if (where && runtime)
    runtime->runTaskSync(
        [&text, &where, &name](PhScene &scene) {
          if (PhObject *object = where(scene))
            text = phCopyPropertyValue(*object, name);
        },
        PhSceneRuntime::Publish::WithNextStep);
  return text;
}

void PhPropertyModel::setRowValue(
    const QString &target, int index, const std::string &name,
    std::function<PhVariant(PhObject &)> valueFor) {
  auto make =
      [name, valueFor](PhObject *object) -> std::optional<PhScenePropertyEdit> {
    PhVariant value = valueFor(*object);
    if (!value.isValid())
      return std::nullopt;
    return PhScenePropertyEdit{PhRef<PhObject>(object), name, std::move(value)};
  };
  if (target == "resource") {
    if (!_resource)
      return;
    if (PhVariant value = valueFor(*_resource); value.isValid()) {
      applyResourceProperty(_resource.get(), name, std::move(value));
      refreshFromResourceLocalEdit();
    }
    return;
  }
  if (target == "object") {
    applyObjectEdit(make);
    return;
  }
  auto where = rowTarget(target, index);
  auto runtime = runtimeForSceneId(_sceneId);
  if (!where || !runtime)
    return;
  postEdit(runtime, 0, where, make);
  refreshAfterRuntimePropertyEdit(runtime, [this] { refreshComponents(); });
}

void PhPropertyModel::setNodeValues(
    std::string label,
    std::function<std::vector<std::pair<std::string, PhVariant>>(PhObject &)>
        valuesFor) {
  const std::string nodeId = _nodeId;
  auto runtime = runtimeForSceneId(_sceneId);
  if (nodeId.empty() || !runtime)
    return;
  std::vector<std::string> ids{nodeId};
  ids.insert(ids.end(), _selectionOthers.begin(), _selectionOthers.end());
  runtime->postPropertyEdits(
      0,
      [ids = std::move(ids), valuesFor = std::move(valuesFor)](PhScene &scene) {
        std::vector<PhScenePropertyEdit> edits;
        for (const auto &id : ids)
          if (PhObject *node = findSceneObjectById(scene, id))
            for (auto &[name, value] : valuesFor(*node))
              edits.push_back({PhRef<PhObject>(node), name, std::move(value)});
        return edits;
      },
      _cs, true, std::move(label));
  refreshAfterRuntimePropertyEdit(runtime, [this] { refreshComponents(); });
}

void PhPropertyModel::showPropertyMenu(const QString &target, int index,
                                       const QString &name, bool editable) {
  const std::string property = name.toStdString();
  const std::string clipboard = clipboardText().toStdString();
  auto *menu = new QMenu(qobject_cast<QWidget *>(parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  auto add = [this, menu](const QString &text, bool enabled,
                          std::function<void()> act) {
    QAction *action = menu->addAction(text);
    action->setEnabled(enabled);
    connect(action, &QAction::triggered, this, std::move(act));
  };
  if (property.starts_with(kMemberRow)) {
    add(tr("Reset to Default"), editable,
        [=, this] { setComponentProperty(index, name, QVariant()); });
    menu->addSeparator();
    add(tr("Copy Value"), true, [=, this] {
      for (const QVariant &component : _componentsSnapshot)
        if (component.toMap().value("index").toInt() == index)
          for (const QVariant &row :
               component.toMap().value("properties").toList())
            if (row.toMap().value("name").toString() == name)
              if (QClipboard *board = QGuiApplication::clipboard())
                board->setText(row.toMap().value("value").toString());
    });
    add(tr("Paste Value"), editable && !clipboard.empty(), [=, this] {
      setComponentProperty(index, name, QString::fromStdString(clipboard));
    });
    menu->popup(QCursor::pos());
    return;
  }
  add(tr("Reset to Default"), editable, [=, this] {
    setRowValue(target, index, property, [property](PhObject &object) {
      return phDefaultPropertyValue(object, property);
    });
  });
  menu->addSeparator();
  add(tr("Copy Value"), true, [=, this] {
    const std::string text = copyRowValue(target, index, property);
    if (QClipboard *board = QGuiApplication::clipboard();
        board && !text.empty())
      board->setText(QString::fromStdString(text));
  });
  add(tr("Paste Value"), editable && !clipboard.empty(), [=, this] {
    setRowValue(target, index, property,
                [property, clipboard](PhObject &object) {
                  return phPastedPropertyValue(object, property, clipboard);
                });
  });
  // A graph node's property can be driven from a pin.
  if (auto runtime = target == "object" ? runtimeForSceneId(_sceneId) : nullptr;
      runtime && !_objectId.empty()) {
    const std::string objectId = _objectId;
    bool pinned = false;
    bool pinnable = false;
    runtime->runTaskSync([&](PhScene &scene) {
      if (auto *node = dynamic_cast<PhGraphNode *>(
              findSceneObjectById(scene, objectId))) {
        pinned = node->propertyPin(property) != nullptr;
        pinnable = !node->isLockedInHierarchy() &&
                   (pinned || node->canExposeProperty(property));
      }
    });
    if (pinnable) {
      menu->addSeparator();
      add(pinned ? tr("Remove the Pin") : tr("Drive From a Pin"), true,
          [=, this] {
            runtime->runTaskSync([=, cs = _cs](PhScene &scene) {
              auto *node = dynamic_cast<PhGraphNode *>(
                  findSceneObjectById(scene, objectId));
              if (!node)
                return;
              auto command = std::make_unique<PhPropertyPinCommand>(
                  node, property, !pinned);
              if (cs)
                cs->execute(std::move(command));
              else
                command->execute();
            });
            refreshObjectSnapshot(true);
          });
    }
  }
  addLinkActions(*menu, target, index, property, editable);
  if (editable) {
    addExpressionActions(*menu, target, index, property);
    addLearnActions(*menu, target, index, property);
    addTakeoverActions(*menu, target, index, property);
    addSnapshotActions(*menu, target, index, property);
    addPrefabActions(*menu, target, index, property);
  }
  menu->popup(QCursor::pos());
}

namespace {

// What an expression begins as: the value there is.
std::string phExpressionStart(const PhExpressionValue &value) {
  if (value.truth)
    return value.v[0] != 0.0 ? "true" : "false";
  std::string text;
  for (int i = 0; i < value.width; ++i)
    text +=
        (i ? ", " : "") +
        QString::number(value.v[static_cast<size_t>(i)], 'g', 6).toStdString();
  return value.width == 1
             ? text
             : "vec" + std::to_string(value.width) + "(" + text + ")";
}

} // namespace

void PhPropertyModel::addExpressionActions(QMenu &menu, const QString &target,
                                           int index,
                                           const std::string &property) {
  const auto where = rowTarget(target, index);
  const auto runtime = runtimeForSceneId(_sceneId);
  if (!where || !runtime)
    return;
  struct Choice {
    std::string key;
    QString text;
    std::string start; // empty to take it away
  };
  std::vector<Choice> choices;
  runtime->runTaskSync([&](PhScene &scene) {
    const PhObject *object = where(scene);
    const auto now =
        object ? PhObjectExpressions::read(*object, property) : std::nullopt;
    if (!now || !PhObjectExpressions::whyNot(*object, property).empty())
      return;
    const auto &entries = PhObjectExpressions::of(*object);
    const auto isLink = [&](const std::string &key) {
      const auto entry = entries.find(key);
      return entry != entries.end() && entry->second.link;
    };
    choices.push_back(entries.contains(property)
                          ? Choice{property,
                                   isLink(property)
                                       ? tr("Remove the Link")
                                       : tr("Remove the Expression"),
                                   {}}
                          : Choice{property, tr("Set by an Expression"),
                                   phExpressionStart(*now)});
    const bool color =
        object->getProperty(property).getAs<PhColor>() != nullptr;
    for (int i = 0; now->width > 1 && i < now->width; ++i) {
      const char part = (color ? "rgba" : "xyzw")[i];
      const std::string key = property + "." + part;
      const QString label = QString(QLatin1Char(part)).toUpper();
      choices.push_back(
          entries.contains(key)
              ? Choice{key,
                       (isLink(key) ? tr("Remove the Link of %1")
                                    : tr("Remove the Expression of %1"))
                           .arg(label),
                       {}}
              : Choice{key, tr("Set %1 by an Expression").arg(label),
                       phExpressionStart(now->v[static_cast<size_t>(i)])});
    }
  });
  if (choices.empty())
    return;
  menu.addSeparator();
  for (const Choice &choice : choices)
    connect(menu.addAction(choice.text), &QAction::triggered, this, [=, this] {
      setExpression(target, index, QString::fromStdString(choice.key),
                    QString::fromStdString(choice.start));
    });
}

void PhPropertyModel::addLearnActions(QMenu &menu, const QString &target,
                                      int index, const std::string &property) {
  const auto where = rowTarget(target, index);
  const auto runtime = runtimeForSceneId(_sceneId);
  auto *assets = PhEditor::engine().findSubsystem<PhAssetServer>();
  if (!where || !runtime || !assets)
    return;
  std::string parts; // the names of its numbers, when it has several
  bool can = false;
  runtime->runTaskSync([&](PhScene &scene) {
    const PhObject *object = where(scene);
    const auto now =
        object ? PhObjectExpressions::read(*object, property) : std::nullopt;
    can = now && PhObjectExpressions::whyNot(*object, property).empty();
    if (can && now->width > 1)
      parts =
          std::string(object->getProperty(property).getAs<PhColor>() ? "rgba"
                                                                     : "xyzw")
              .substr(0, static_cast<size_t>(now->width));
  });
  if (!can)
    return;
  QMenu *sub = nullptr;
  for (const std::string &path :
       assets->assetPathsOfType("ControlDeviceResource")) {
    const auto device = std::dynamic_pointer_cast<PhControlDeviceResource>(
        assets->openAsset(path));
    if (!device)
      continue;
    if (!sub)
      sub = menu.addMenu(tr("Learn a Controller"));
    const QString name = QString::fromStdString(device->name());
    const auto add = [&](QMenu &to, const QString &label,
                         const std::string &part) {
      connect(to.addAction(label), &QAction::triggered, this, [=, this] {
        learnControl(target, index, property, part, device);
      });
    };
    if (parts.empty()) {
      add(*sub, name, {});
      continue;
    }
    QMenu *each = sub->addMenu(name);
    for (const char part : parts)
      add(*each, QString(QLatin1Char(part)).toUpper(), std::string(".") + part);
  }
}

void PhPropertyModel::addTakeoverActions(QMenu &menu, const QString &target,
                                         int index,
                                         const std::string &property) {
  using Takeover = PhObjectExpressions::Takeover;
  const auto where = rowTarget(target, index);
  const auto runtime = runtimeForSceneId(_sceneId);
  if (!where || !runtime)
    return;
  // Those that read something which can stand elsewhere than the value does.
  std::map<std::string, std::string> texts;
  runtime->runTaskSync([&](PhScene &scene) {
    if (const PhObject *object = where(scene))
      for (const auto &[key, entry] : PhObjectExpressions::of(*object))
        if (PhObjectExpressions::Target(key).property == property &&
            !entry.link && !entry.expression.references().empty())
          texts[key] = entry.text;
  });
  if (texts.empty())
    return;
  const Takeover now = PhObjectExpressions::takeoverOf(texts.begin()->second);
  QMenu *sub = menu.addMenu(tr("When It Is Set Elsewhere"));
  auto *group = new QActionGroup(sub);
  for (const auto &[takeover, label] :
       {std::pair(Takeover::Jump, tr("The Expression Always Counts")),
        std::pair(Takeover::Moved, tr("Until the Knob Moves")),
        std::pair(Takeover::Passed, tr("Until the Knob Passes the Value"))}) {
    QAction *action = group->addAction(sub->addAction(label));
    action->setCheckable(true);
    action->setChecked(takeover == now);
    connect(action, &QAction::triggered, this, [=, this, takeover = takeover] {
      for (const auto &[key, text] : texts)
        setExpression(target, index, QString::fromStdString(key),
                      QString::fromStdString(
                          PhObjectExpressions::withTakeover(text, takeover)));
    });
  }
}

void PhPropertyModel::learnControl(
    const QString &target, int index, const std::string &property,
    const std::string &part, std::shared_ptr<PhControlDeviceResource> device) {
  stopLearning();
  if (!device || !rowTarget(target, index))
    return;
  const uint64_t moved = device->lastMoved().count;
  _learn.emplace(Learning{.target = target,
                          .index = index,
                          .property = property,
                          .part = part,
                          .shown = _sceneId + "/" + _nodeId + "/" + _objectId,
                          .device = PhLease(std::move(device)),
                          .moved = moved});
  if (!_learnTimer) {
    _learnTimer = new QTimer(this);
    _learnTimer->setInterval(50);
    connect(_learnTimer, &QTimer::timeout, this,
            &PhPropertyModel::followLearning);
  }
  _learnTimer->start();
  followLearning();
}

void PhPropertyModel::stopLearning() {
  if (_learnTimer)
    _learnTimer->stop();
  _learn.reset();
  if (_learning.isEmpty())
    return;
  _learning.clear();
  emit learningChanged();
}

void PhPropertyModel::followLearning() {
  if (!_learn)
    return;
  const auto where = rowTarget(_learn->target, _learn->index);
  const auto runtime = runtimeForSceneId(_sceneId);
  if (_learn->shown != _sceneId + "/" + _nodeId + "/" + _objectId || !where ||
      !runtime) {
    stopLearning();
    return;
  }
  const PhControlDeviceResource &device = *_learn->device.get();
  const auto moved = device.lastMoved();
  if (moved.count == _learn->moved || moved.name.empty()) {
    const QString name = QString::fromStdString(device.name());
    const QString says =
        device.isStreaming()
            ? tr("Move the knob or press the key of %1 that is to set %2.")
                  .arg(name,
                       QString::fromStdString(_learn->property + _learn->part))
            : tr("Waiting for %1: %2")
                  .arg(name, QString::fromStdString(device.status().message));
    if (says != _learning) {
      _learning = says;
      emit learningChanged();
    }
    return;
  }
  // Over the range the property has, and otherwise as it comes.
  const std::string control = "@[" + device.id() + "]." + moved.name;
  std::string text = control;
  runtime->runTaskSync([&](PhScene &scene) {
    PhObject *object = where(scene);
    PhTypeInfo *type = object ? object->typeInfo() : nullptr;
    void *at = object;
    const PhPropertyInfo *info =
        type ? type->resolveProperty(_learn->property, at, &at) : nullptr;
    if (!info)
      return;
    const bool bounded = info->states(PhMeta::Min) && info->states(PhMeta::Max);
    const double least = info->meta(PhMeta::Min);
    const double most = info->meta(PhMeta::Max);
    if (object->getProperty(_learn->property).isBool())
      text = control + " >= 0.5";
    else if (bounded && (least != 0.0 || most != 1.0))
      text = std::format("mix({}, {}, {})", least, most, control);
  });
  const QString target = _learn->target;
  const int index = _learn->index;
  const std::string key = _learn->property + _learn->part;
  stopLearning();
  setExpression(target, index, QString::fromStdString(key),
                QString::fromStdString(text));
}

void PhPropertyModel::addSnapshotActions(QMenu &menu, const QString &target,
                                         int index,
                                         const std::string &property) {
  const auto where = rowTarget(target, index);
  const auto runtime = runtimeForSceneId(_sceneId);
  auto *assets = PhEditor::engine().findSubsystem<PhAssetServer>();
  if (!where || !runtime || !assets)
    return;
  const auto paths = assets->assetPathsOfType("SnapshotsResource");
  if (paths.empty())
    return;
  std::string objectId;
  runtime->runTaskSync([&](PhScene &scene) {
    if (const PhObject *object = where(scene))
      objectId = object->id();
  });
  // One inside another, which no snapshot names.
  if (objectId.empty() ||
      !PhExpression("@[" + objectId + "]." + property).onlyReference())
    return;
  menu.addSeparator();
  QMenu *sub = menu.addMenu(tr("Remember in Snapshots"));
  for (const std::string &path : paths) {
    const auto snapshots =
        std::dynamic_pointer_cast<PhSnapshotsResource>(assets->openAsset(path));
    if (!snapshots)
      continue;
    QAction *action = sub->addAction(QString::fromStdString(snapshots->name()));
    action->setCheckable(true);
    action->setChecked(snapshots->isRemembered(objectId, property));
    connect(action, &QAction::triggered, this,
            [snapshots, objectId, property](bool remember) {
              if (remember)
                snapshots->remember(objectId, property);
              else
                snapshots->forget(objectId, property);
            });
  }
}

void PhPropertyModel::addPrefabActions(QMenu &menu, const QString &target,
                                       int index, const std::string &property) {
  const auto where = rowTarget(target, index);
  const auto runtime = runtimeForSceneId(_sceneId);
  if (!where || !runtime)
    return;
  // Of the innermost prefab around the object, when that is being edited.
  const auto prefabAround = [where](PhScene &scene, std::string &objectId) {
    PhObject *object = where(scene);
    const auto *node = dynamic_cast<PhSceneNode *>(object);
    if (const auto *component = dynamic_cast<PhComponent *>(object))
      node = component->ownerNode();
    PhPrefabUse *use = node ? PhPrefabUse::around(*node) : nullptr;
    if (!use || !use->isEditing())
      return static_cast<PhPrefabUse *>(nullptr);
    objectId = object->id();
    return use;
  };
  bool can = false;
  bool isLetOut = false;
  runtime->runTaskSync([&](PhScene &scene) {
    std::string id;
    const PhPrefabUse *use = prefabAround(scene, id);
    can = use && PhPrefabUse::canLetOut(*where(scene), property);
    isLetOut = can && use->isLetOut(id, property);
  });
  if (!can)
    return;
  menu.addSeparator();
  QAction *action = menu.addAction(tr("Can Differ in Each Use of the Prefab"));
  action->setCheckable(true);
  action->setChecked(isLetOut);
  connect(action, &QAction::triggered, this,
          [runtime, prefabAround, property](bool letOut) {
            runtime->runTaskSync([&](PhScene &scene) {
              std::string id;
              PhPrefabUse *use = prefabAround(scene, id);
              if (use && letOut)
                use->letOut(id, property);
              else if (use)
                use->keepIn(id, property);
            });
          });
}

void PhPropertyModel::addLinkActions(QMenu &menu, const QString &target,
                                     int index, const std::string &property,
                                     bool editable) {
  const auto where = rowTarget(target, index);
  const auto runtime = runtimeForSceneId(_sceneId);
  if (!where || !runtime)
    return;
  const std::string clipboard = clipboardText().trimmed().toStdString();
  QString reference;    // of this row
  std::string parts;    // the names of its numbers, for a vector or a colour
  std::string linkText; // what the clipboard has
  QString linkName;
  bool wholeFits = false;
  bool partFits = false;
  runtime->runTaskSync([&](PhScene &scene) {
    const PhObject *object = where(scene);
    const auto now =
        object ? PhObjectExpressions::read(*object, property) : std::nullopt;
    if (!now)
      return;
    reference = QString::fromStdString("@[" + object->id() + "]." + property);
    if (now->width > 1)
      parts =
          std::string(object->getProperty(property).getAs<PhColor>() ? "rgba"
                                                                     : "xyzw")
              .substr(0, static_cast<size_t>(now->width));
    if (!editable || !PhObjectExpressions::whyNot(*object, property).empty() ||
        !clipboard.starts_with('@'))
      return;
    const PhExpressionNames names(*object);
    linkText = names.stored(clipboard);
    const PhExpression expression(linkText);
    const PhExpressionReference *to = expression.onlyReference();
    if (!to || !to->byId ||
        (to->object == object->id() && to->property == property))
      return;
    linkName = QString::fromStdString(names.shown(linkText));
    for (const PhSceneBoard::SceneEntry &each : PhSceneBoard::scenes())
      if (const auto *entry =
              each.directory ? each.directory->findObject(to->object) : nullptr)
        if (const auto value = entry->propertyValues.find(to->property);
            value != entry->propertyValues.end())
          if (const auto numbers = PhExpressionValue::from(value->second)) {
            const int width = to->part() < 0 ? numbers->width : 1;
            wholeFits = width == now->width;
            partFits = width == 1 && now->width > 1;
          }
  });
  if (reference.isEmpty())
    return;
  menu.addSeparator();
  // `key` for all of it and for each number.
  const auto offer = [&](const QString &text, bool whole, bool each,
                         const std::function<void(const QString &)> &act) {
    const auto add = [&](QMenu &to, const QString &label, const QString &key) {
      connect(to.addAction(label), &QAction::triggered, this,
              [act, key] { act(key); });
    };
    if (!each) {
      if (whole)
        add(menu, text, {});
      return;
    }
    QMenu *sub = menu.addMenu(text);
    if (whole)
      add(*sub, tr("All of It"), {});
    for (const char part : parts)
      add(*sub, QString(QLatin1Char(part)).toUpper(),
          "." + QString(QLatin1Char(part)));
  };
  offer(tr("Copy Reference"), true, !parts.empty(),
        [reference](const QString &part) {
          if (QClipboard *board = QGuiApplication::clipboard())
            board->setText(reference + part);
        });
  offer(tr("Link to %1").arg(linkName), wholeFits, partFits,
        [=, this](const QString &part) {
          setExpression(
              target, index, QString::fromStdString(property) + part,
              QString::fromStdString(PhObjectExpressions::link(linkText)));
        });
}

void PhPropertyModel::setExpression(const QString &target, int index,
                                    const QString &key, const QString &text) {
  const auto where = rowTarget(target, index);
  const auto runtime = runtimeForSceneId(_sceneId);
  if (!where || !runtime)
    return;
  runtime->runTaskSync([key = key.toStdString(),
                        text = text.trimmed().toStdString(), where,
                        others = _selectionOthers, cs = _cs](PhScene &scene) {
    PhObject *object = where(scene);
    if (!object)
      return;
    std::vector<PhObject *> objects = counterparts(
        scene, object, others, PhObjectExpressions::Target(key).property);
    objects.insert(objects.begin(), object);
    std::vector<std::unique_ptr<PhCommand>> planned;
    for (PhObject *each : objects) {
      auto command = std::make_unique<PhSetExpressionCommand>(each, key, text);
      if (command->whyNot().empty())
        planned.push_back(std::move(command));
    }
    const PhCommandGroupScope group(cs, planned.size(), "Set Expressions");
    for (auto &command : planned) {
      if (cs)
        cs->execute(std::move(command));
      else
        command->execute();
    }
  });
  if (target == "object")
    refreshObjectSnapshot(true);
  else
    refreshAfterRuntimePropertyEdit(runtime, [this] { refreshComponents(); });
}

void PhPropertyModel::showTransformMenu() {
  const bool editable = !headerLocked() && !headerTransformLocked();
  const std::string clipboard = clipboardText().toStdString();
  const std::string kind = transformKind(_nodeTypeNameSnapshot);
  auto *menu = new QMenu(qobject_cast<QWidget *>(parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  auto add = [this, menu](const QString &text, bool enabled,
                          std::function<void()> act) {
    QAction *action = menu->addAction(text);
    action->setEnabled(enabled);
    connect(action, &QAction::triggered, this, std::move(act));
  };
  add(tr("Reset"), editable, [this] {
    setNodeValues("Reset Transform", [](PhObject &node) {
      std::vector<std::pair<std::string, PhVariant>> values;
      for (const auto &name : transformProperties(node, true))
        if (PhVariant value = phDefaultPropertyValue(node, name);
            value.isValid())
          values.emplace_back(name, std::move(value));
      return values;
    });
  });
  menu->addSeparator();
  add(tr("Copy Transform"), true, [this, kind] {
    std::string text;
    auto where = rowTarget("node", -1);
    auto runtime = runtimeForSceneId(_sceneId);
    if (where && runtime)
      runtime->runTaskSync(
          [&](PhScene &scene) {
            if (PhObject *node = where(scene))
              text = phCopyProperties(*node, transformProperties(*node, false),
                                      kind);
          },
          PhSceneRuntime::Publish::WithNextStep);
    if (QClipboard *board = QGuiApplication::clipboard();
        board && !text.empty())
      board->setText(QString::fromStdString(text));
  });
  add(tr("Paste Transform"), editable && phIsPropertiesCopy(clipboard, kind),
      [this, kind, clipboard] {
        setNodeValues("Paste Transform", [kind, clipboard](PhObject &node) {
          return phPastedProperties(node, clipboard, kind);
        });
      });
  menu->popup(QCursor::pos());
}

QString PhPropertyModel::componentDrag(int index) const {
  for (const QVariant &c : _componentsSnapshot) {
    const QVariantMap card = c.toMap();
    if (card.value("index").toInt() != index)
      continue;
    PhDragItem item;
    item.kind = PhDragItem::Kind::Object;
    item.objectId = card.value("componentId").toString();
    item.typeName = card.value("typeName").toString();
    item.sceneId = QString::fromStdString(_sceneId);
    item.label = card.value("type").toString();
    return PhDragItem::describe(std::span(&item, 1));
  }
  return {};
}

static void registerQmlTypes_PhPropertyModel() {
  qmlRegisterUncreatableType<PhPropertyModel>(
      "Phantom", 1, 0, "PhPropertyModel", "Created by engine");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhPropertyModel)
