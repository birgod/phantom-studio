#include "PhPropertyModel.hpp"
#include "PhAssetAction.hpp"
#include "PhDragItem.hpp"
#include "PhEditor.hpp"
#include "PhEditorUiState.hpp"
#include "PhLiveImageProvider.hpp"
#include "PhLiveTexture.hpp"
#include "PhPropertyEdits.hpp"
#include "PhReflectedProperties.hpp"
#include "PhScriptCreate.hpp"
#include <PhAddComponentCommand.hpp>
#include <PhAsset.hpp>
#include <PhAssetServer.hpp>
#include <PhAssetTypeDesc.hpp>
#include <PhAudioClipResource.hpp>
#include <PhAudioPlayer.hpp>
#include <PhColor.hpp>
#include <PhCommandServer.hpp>
#include <PhComponent3d.hpp>
#include <PhComponentClipboard.hpp>
#include <PhComponentRules.hpp>
#include <PhComponentValuesCommand.hpp>
#include <PhContainerInfo.hpp>
#include <PhDateTime.hpp>
#include <PhDropServer.hpp>
#include <PhEngine.hpp>
#include <PhEnumInfo.hpp>
#include <PhFilePath.hpp>
#include <PhGraphNode.hpp>
#include <PhGraphPort.hpp>
#include <PhImage.hpp>
#include <PhLayerComponent.hpp>
#include <PhLog.hpp>
#include <PhMaterial3dPreview.hpp>
#include <PhMaterial3dResource.hpp>
#include <PhMath.hpp>
#include <PhMatrix.hpp>
#include <PhMediaDecoder.hpp>
#include <PhMediaPlayback.hpp>
#include <PhMesh3dResource.hpp>
#include <PhMeta.hpp>
#include <PhMoveComponentCommand.hpp>
#include <PhNode3d.hpp>
#include <PhObject.hpp>
#include <PhObjectPreset.hpp>
#include <PhObjectRegistry.hpp>
#include <PhPreviewServer.hpp>
#include <PhPropertyClipboard.hpp>
#include <PhPropertyInfo.hpp>
#include <PhPropertyPinCommand.hpp>
#include <PhQuaternion.hpp>
#include <PhReflectedCommand.hpp>
#include <PhRemoveComponentCommand.hpp>
#include <PhResource.hpp>
#include <PhResourceServer.hpp>
#include <PhScene.hpp>
#include <PhScene3dPreview.hpp>
#include <PhSceneObjectDirectory.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <PhScriptHost.hpp>
#include <PhScriptNaming.hpp>
#include <PhScriptResource.hpp>
#include <PhScriptType.hpp>
#include <PhScriptingServer.hpp>
#include <PhTextureResource.hpp>
#include <PhTransform.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <PhTypeTraits.hpp>
#include <PhVariant.hpp>
#include <PhVector.hpp>
#include <PhVideoFrame.hpp>
#include <QAction>
#include <QClipboard>
#include <QCoreApplication>
#include <QCursor>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJSValue>
#include <QLocale>
#include <QMenu>
#include <QMetaObject>
#include <QPointer>
#include <QQmlEngine>
#include <QSet>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>
#include <QWidget>
#include <QtGlobal>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <numbers>
#include <optional>
#include <sstream>
#include <unordered_set>

namespace {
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

  switch (value.getValueType()) {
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

struct Node3dSnapshot {
  QString name;
  QString tag;
  bool active = false;
  bool locked = false;     // effective (self or ancestor)
  bool selfLocked = false; // this node's own lock flag
  bool transformLocked = false;
  PhVector3f position = PhVector3f(0.0f, 0.0f, 0.0f);
  PhVector3f scale = PhVector3f(1.0f, 1.0f, 1.0f);
  PhQuaternionf rotation = PhQuaternionf::Identity();
  PhVector3f eulerHint = PhVector3f::Zero(); // PhNode3d::eulerHint
  QVariantList components;
};

struct LayerSnapshot {
  QString name;
  QString tag;
  bool active = false;
  bool locked = false;     // effective (self or ancestor)
  bool selfLocked = false; // this node's own lock flag
  bool transformLocked = false;
  PhVector2f position = PhVector2f(0.0f, 0.0f);
  float rotation = 0.0f;
  PhVector2f scale = PhVector2f(1.0f, 1.0f);
  PhVector2f size = PhVector2f(0.0f, 0.0f);
  PhVector2f pivot = PhVector2f(0.5f, 0.5f);
  float opacity = 1.0f;
  QVariantList components;
};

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
  QVariantList properties;
};

QVariantList phReflectedProperties(PhObject *object);
// The Euler angles, in degrees, a node's rotation is shown as given its hint
// (PhNode3d::eulerHint): the hint while it makes the rotation, else the
// triple nearest it.
std::array<float, 3> shownEulerAngles(const PhQuaternionf &rotation,
                                      const PhVector3f &hint);
Node3dSnapshot buildNode3dSnapshot(PhNode3d *node);
std::optional<Node3dSnapshot>
buildNode3dSnapshot(const PhSceneObjectDirectory &directory,
                    const std::string &nodeId);
LayerSnapshot buildLayerSnapshot(PhLayer *node);
std::optional<LayerSnapshot>
buildLayerSnapshot(const PhSceneObjectDirectory &directory,
                   const std::string &nodeId);
ObjectSnapshot buildObjectSnapshot(PhObject *object);
QVariantMap buildObjectPortValues(PhObject *object);
SceneSnapshot buildSceneSnapshot(PhScene *scene);
QVariantList buildComponentSnapshot(PhNode3d *node);
QVariantList buildLayerComponentSnapshot(PhLayer *node);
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
        QStringLiteral("Component3d"), QStringLiteral("Component"),
        QStringLiteral("2d"), QStringLiteral("3d")}) {
    if (s.endsWith(suffix)) {
      s.chop(suffix.size());
      if (suffix == QStringLiteral("Resource"))
        continue;
      break;
    }
  }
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
  return out.isEmpty() ? typeName : out;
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
void markMixedRows(QVariantList &rows,
                   const std::vector<QVariantList> &others) {
  for (QVariant &r : rows) {
    QVariantMap row = r.toMap();
    const QString name = row.value("name").toString();
    for (const auto &list : others) {
      bool differs = false;
      for (const QVariant &o : list) {
        const QVariantMap other = o.toMap();
        if (other.value("name").toString() == name) {
          differs = !sameValue(other.value("value"), row.value("value"));
          break;
        }
      }
      if (differs) {
        row["mixed"] = true;
        break;
      }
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
  PhTypeInfo *type = target ? target->getTypeInfo() : nullptr;
  if (!type || others.empty())
    return out;
  auto sameTypeIn = [type](const auto &components) -> PhObject * {
    for (auto *component : components)
      if (component && component->getTypeInfo() == type)
        return component;
    return nullptr;
  };
  const bool component3d = dynamic_cast<PhComponent3d *>(target) != nullptr;
  const bool component2d = dynamic_cast<PhLayerComponent *>(target) != nullptr;
  for (const auto &id : others) {
    PhObject *object = findSceneObjectById(scene, id);
    if (component3d) {
      auto *node = dynamic_cast<PhNode3d *>(object);
      object = node ? sameTypeIn(node->getAllComponents()) : nullptr;
    } else if (component2d) {
      auto *node = dynamic_cast<PhLayer *>(object);
      object = node ? sameTypeIn(node->getAllComponents()) : nullptr;
    }
    if (!object || object == target)
      continue;
    void *instance = object;
    if (auto *objectType = object->getTypeInfo();
        objectType && objectType->findProperty(name, instance, &instance))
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

// How a transform channel changes: to a value, or -- a relative edit -- from
// each node's own.
using ChannelChange = std::function<float(float)>;

ChannelChange channelSetTo(float v) {
  return [v](float) { return v; };
}

// One channel of a node's vector property changed, the others kept as each
// node has them (PhPropertyModel::applyTransform).
template <typename Get>
std::function<PhVariant(PhObject *, bool)> node3dChannel(Get get, int channel,
                                                         ChannelChange change) {
  return [get, channel, change](PhObject *object, bool) -> PhVariant {
    auto *node = dynamic_cast<PhNode3d *>(object);
    if (!node)
      return {};
    PhVector3f value = (node->transform().*get)();
    value[channel] = change(value[channel]);
    return phWrap(value);
  };
}

template <typename Get>
std::function<PhVariant(PhObject *, bool)> node3dChannel(Get get, int channel,
                                                         float v) {
  return node3dChannel(get, channel, channelSetTo(v));
}

template <typename Get>
std::function<PhVariant(PhObject *, bool)> node2dChannel(Get get, int channel,
                                                         ChannelChange change) {
  return [get, channel, change](PhObject *object, bool) -> PhVariant {
    auto *node = dynamic_cast<PhLayer *>(object);
    if (!node)
      return {};
    PhVector2f value = (node->*get)();
    value[channel] = change(value[channel]);
    return phWrap(value);
  };
}

template <typename Get>
std::function<PhVariant(PhObject *, bool)> node2dChannel(Get get, int channel,
                                                         float v) {
  return node2dChannel(get, channel, channelSetTo(v));
}

// A 2D node's scalar property (rotation, opacity) changed from each node's own.
template <typename Get>
std::function<PhVariant(PhObject *, bool)> node2dScalar(Get get,
                                                        ChannelChange change) {
  return [get, change](PhObject *object, bool) -> PhVariant {
    auto *node = dynamic_cast<PhLayer *>(object);
    if (!node)
      return {};
    return PhVariant(change((node->*get)()));
  };
}

void queueResourceRuntimeUpdate(PhResource *resource,
                                PhResourceServer *server) {
  if (!resource)
    return;
  if (auto *rs = server
                     ? server
                     : PhEngine::getInstance().getSubsystem<PhResourceServer>())
    rs->queueReload(*resource);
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
       {&PhPropertyModel::nodeChanged, &PhPropertyModel::node2dChanged,
        &PhPropertyModel::objectChanged, &PhPropertyModel::resourceChanged,
        &PhPropertyModel::sceneChanged})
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
}

PhPropertyModel::~PhPropertyModel() {
  finishEdit(false);
  clearResourcePropertyChangeConnection();
  resetInteractivePreview();
}

void PhPropertyModel::emitNodeChanged() {
  if (!_editGestureActive)
    emit nodeChanged();
}

void PhPropertyModel::emitLayerChanged() {
  if (!_editGestureActive)
    emit node2dChanged();
}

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
  auto *resourceServer = _rs;
  _editSession.apply(_cs, target, std::move(name), std::move(value),
                     [resourceServer](PhObject *object) {
                       ::queueResourceRuntimeUpdate(
                           dynamic_cast<PhResource *>(object), resourceServer);
                     });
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

void PhPropertyModel::applyTransform(
    const std::string &activeId, std::string name,
    std::function<PhVariant(PhObject *, bool)> valueFor,
    std::function<void()> refresh) {
  if (activeId.empty() || !hasSceneId(_sceneId))
    return;
  auto runtime = runtimeForSceneId(_sceneId);
  if (!runtime)
    return;
  std::vector<std::string> ids{activeId};
  ids.insert(ids.end(), _selectionOthers.begin(), _selectionOthers.end());
  runtime->postPropertyEdits(
      editSessionIdFor(_sceneId),
      [ids = std::move(ids), name = std::move(name),
       valueFor = std::move(valueFor)](PhScene &scene) {
        std::vector<PhScenePropertyEdit> edits;
        for (size_t i = 0; i < ids.size(); ++i)
          if (auto *object = findSceneObjectById(scene, ids[i]))
            if (PhVariant value = valueFor(object, i == 0); value.isValid())
              edits.push_back({PhRef<PhObject>(object), name, value});
        return edits;
      },
      _cs);
  refreshAfterRuntimePropertyEdit(runtime, std::move(refresh));
}

bool PhPropertyModel::hasSceneId(const std::string &sceneId) const {
  if (sceneId.empty())
    return false;
  auto *sceneServer = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  return sceneServer && sceneServer->hasSceneId(sceneId);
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

PhNode3d *PhPropertyModel::resolveNode3dById(const std::string &sceneId,
                                             const std::string &nodeId) const {
  return resolveSceneObjectById<PhNode3d>(sceneId, nodeId);
}

PhLayer *PhPropertyModel::resolveLayerById(const std::string &sceneId,
                                           const std::string &nodeId) const {
  return resolveSceneObjectById<PhLayer>(sceneId, nodeId);
}

PhObject *
PhPropertyModel::resolveObjectById(const std::string &sceneId,
                                   const std::string &objectId) const {
  return resolveSceneObjectById<PhObject>(sceneId, objectId);
}

std::string PhPropertyModel::sceneIdForCurrentEdit() const {
  if (!_nodeId.empty())
    return hasSceneId(_sceneId) ? _sceneId : std::string{};
  if (!_node2dId.empty())
    return hasSceneId(_sceneId) ? _sceneId : std::string{};
  if (!_objectId.empty())
    return hasSceneId(_sceneId) ? _sceneId : std::string{};
  if (!_sceneId.empty())
    return hasSceneId(_sceneId) ? _sceneId : std::string{};
  return {};
}

std::shared_ptr<PhSceneRuntime>
PhPropertyModel::runtimeForSceneId(const std::string &sceneId) const {
  auto *sceneServer = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  return sceneServer ? sceneServer->getRuntimeForSceneId(sceneId) : nullptr;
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
    _cs->removeHistoryChangedCallback(_historyCallbackId);

  _cs = cs;
  _historyCallbackId = 0;

  if (_cs) {
    QPointer<PhPropertyModel> guard(this);
    _historyCallbackId = _cs->addHistoryChangedCallback([guard]() {
      if (guard)
        QMetaObject::invokeMethod(
            guard,
            [guard]() {
              if (!guard)
                return;
              guard->refreshFromHistory();
              // A command executed on this thread (not by a runtime task) is
              // undone here too and returns before the runtime has stepped, so
              // the directory just read may still hold the value from before
              // it -- the same as what the panel shows, which then never
              // changes. Read again once the runtime has published the step
              // after the command.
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
  _rotCacheValid = false;
  // A command landed (e.g. a value edited on the graph canvas, or undo/redo):
  // refresh the selection so its properties mirror the change. Suppressed
  // mid-gesture — a rebuild would tear down the field being edited.
  if (_editGestureActive)
    return;
  if (!_objectId.empty())
    refreshObjectSnapshot(true);
  if (!_nodeId.empty() || !_node2dId.empty())
    refreshSelection();
  // Scene-level properties (e.g. frame rate) edited via undo/redo must re-sync
  // too, so their fields mirror the restored value.
  if (!_sceneId.empty())
    refreshSceneSnapshot(true);
}

void PhPropertyModel::setMixed(QVariantMap mixed, int hiddenComponents) {
  if (mixed == _mixed && hiddenComponents == _hiddenComponentCount)
    return;
  _mixed = std::move(mixed);
  _hiddenComponentCount = hiddenComponents;
  emit mixedChanged();
}

void PhPropertyModel::mergeSelection3d(
    const PhSceneObjectDirectory *directory) {
  std::vector<Node3dSnapshot> others;
  for (const auto &id : _selectionOthers) {
    if (directory) {
      if (auto snapshot = buildNode3dSnapshot(*directory, id))
        others.push_back(std::move(*snapshot));
    } else if (auto *node = resolveNode3dById(_sceneId, id)) {
      others.push_back(buildNode3dSnapshot(node));
    }
  }
  QVariantMap mixed;
  const auto euler =
      shownEulerAngles(_nodeRotationSnapshot, _nodeEulerHintSnapshot);
  std::vector<QVariantList> components;
  for (const auto &other : others) {
    const auto otherEuler = shownEulerAngles(other.rotation, other.eulerHint);
    const char *axes[] = {"X", "Y", "Z"};
    for (int i = 0; i < 3; ++i) {
      const QString axis = axes[i];
      if (floatsDiffer(_nodePositionSnapshot[i], other.position[i]))
        mixed["pos" + axis] = true;
      if (floatsDiffer(_nodeScaleSnapshot[i], other.scale[i]))
        mixed["scale" + axis] = true;
      if (floatsDiffer(euler[i], otherEuler[i]))
        mixed["rot" + axis] = true;
    }
    components.push_back(other.components);
  }
  const int leftOut =
      others.empty() ? 0
                     : keepCommonComponents(_componentsSnapshot, components);
  setMixed(std::move(mixed), leftOut);
}

void PhPropertyModel::mergeSelection2d(
    const PhSceneObjectDirectory *directory) {
  std::vector<LayerSnapshot> others;
  for (const auto &id : _selectionOthers) {
    if (directory) {
      if (auto snapshot = buildLayerSnapshot(*directory, id))
        others.push_back(std::move(*snapshot));
    } else if (auto *node = resolveLayerById(_sceneId, id)) {
      others.push_back(buildLayerSnapshot(node));
    }
  }
  QVariantMap mixed;
  std::vector<QVariantList> components;
  for (const auto &other : others) {
    auto mark = [&](const char *key, float a, float b) {
      if (floatsDiffer(a, b))
        mixed[key] = true;
    };
    mark("posX2d", _node2dPositionSnapshot.x(), other.position.x());
    mark("posY2d", _node2dPositionSnapshot.y(), other.position.y());
    mark("rot2d", _node2dRotationSnapshot, other.rotation);
    mark("scaleX2d", _node2dScaleSnapshot.x(), other.scale.x());
    mark("scaleY2d", _node2dScaleSnapshot.y(), other.scale.y());
    mark("sizeW", _node2dSizeSnapshot.x(), other.size.x());
    mark("sizeH", _node2dSizeSnapshot.y(), other.size.y());
    mark("pivotX", _node2dPivotSnapshot.x(), other.pivot.x());
    mark("pivotY", _node2dPivotSnapshot.y(), other.pivot.y());
    mark("opacity2d", _node2dOpacitySnapshot, other.opacity);
    components.push_back(other.components);
  }
  const int leftOut =
      others.empty() ? 0
                     : keepCommonComponents(_components2dSnapshot, components);
  setMixed(std::move(mixed), leftOut);
}

void PhPropertyModel::refreshComponentSnapshots(bool emitChanged) {
  refreshComponentSnapshot(emitChanged);
  refreshLayerComponentSnapshot(emitChanged);
}

void PhPropertyModel::refreshComponentSnapshot(bool emitChanged) {
  if (_nodeId.empty()) {
    _nodeNameSnapshot.clear();
    _nodeTagSnapshot.clear();
    _nodeActiveSnapshot = false;
    _nodeLockedSnapshot = false;
    _nodeSelfLockedSnapshot = false;
    _nodeTransformLockedSnapshot = false;
    _nodePositionSnapshot = PhVector3f(0.0f, 0.0f, 0.0f);
    _nodeScaleSnapshot = PhVector3f(1.0f, 1.0f, 1.0f);
    _nodeRotationSnapshot = PhQuaternionf::Identity();
    _nodeEulerHintSnapshot = PhVector3f::Zero();
    _rotCacheValid = false;
    if (!_componentsSnapshot.isEmpty()) {
      _componentsSnapshot.clear();
      if (emitChanged)
        emitNodeChanged();
    } else if (emitChanged) {
      emitNodeChanged();
    }
    return;
  }

  const std::string nodeId = _nodeId;
  auto apply = [this](Node3dSnapshot snapshot) {
    _nodeNameSnapshot = std::move(snapshot.name);
    _nodeTagSnapshot = std::move(snapshot.tag);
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
    _nodePositionSnapshot = snapshot.position;
    _nodeScaleSnapshot = snapshot.scale;
    _nodeRotationSnapshot = snapshot.rotation;
    _nodeEulerHintSnapshot = snapshot.eulerHint;
    _rotCacheValid = false;
    _componentsSnapshot = std::move(snapshot.components);
  };

  auto runtime = runtimeForSceneId(_sceneId);
  if (runtime) {
    // Primary source for both threaded and non-threaded runtimes: the published
    // object directory mirror.
    if (auto directory = runtime->latestObjectDirectory()) {
      if (auto snapshot = buildNode3dSnapshot(*directory, nodeId)) {
        apply(std::move(*snapshot));
        mergeSelection3d(directory.get());
        if (emitChanged)
          emitNodeChanged();
        return;
      }
    }

    // Directory has not published this node yet. Threaded runtimes resolve the
    // component list in a runtime task and refresh asynchronously.
    if (runtime->isThreaded()) {
      QPointer<PhPropertyModel> guard(this);
      runtime->postTask([guard, nodeId](PhScene &runtimeScene) {
        QVariantList components = buildComponentSnapshot(
            findSceneNodeById<PhNode3d>(runtimeScene, nodeId));
        if (!guard)
          return;
        QMetaObject::invokeMethod(
            guard,
            [guard, nodeId, components = std::move(components)]() mutable {
              if (!guard || guard->_nodeId != nodeId)
                return;
              guard->_componentsSnapshot = std::move(components);
              guard->emitNodeChanged();
            },
            Qt::QueuedConnection);
      });
      return;
    }
  }

  // Non-threaded fallback: resolve synchronously inside a runtime task.
  apply(buildNode3dSnapshot(resolveNode3dById(_sceneId, nodeId)));
  mergeSelection3d(nullptr);
  if (emitChanged)
    emitNodeChanged();
}

void PhPropertyModel::refreshLayerComponentSnapshot(bool emitChanged) {
  if (_node2dId.empty()) {
    _node2dNameSnapshot.clear();
    _node2dTagSnapshot.clear();
    _node2dActiveSnapshot = false;
    _node2dLockedSnapshot = false;
    _node2dSelfLockedSnapshot = false;
    _node2dTransformLockedSnapshot = false;
    _node2dPositionSnapshot = PhVector2f(0.0f, 0.0f);
    _node2dRotationSnapshot = 0.0f;
    _node2dScaleSnapshot = PhVector2f(1.0f, 1.0f);
    _node2dSizeSnapshot = PhVector2f(0.0f, 0.0f);
    _node2dPivotSnapshot = PhVector2f(0.5f, 0.5f);
    _node2dOpacitySnapshot = 1.0f;
    if (!_components2dSnapshot.isEmpty()) {
      _components2dSnapshot.clear();
      if (emitChanged)
        emitLayerChanged();
    } else if (emitChanged) {
      emitLayerChanged();
    }
    return;
  }

  const std::string nodeId = _node2dId;
  auto apply = [this](LayerSnapshot snapshot) {
    _node2dNameSnapshot = std::move(snapshot.name);
    _node2dTagSnapshot = std::move(snapshot.tag);
    _node2dActiveSnapshot = snapshot.active;
    if (_node2dLockPending) {
      if (snapshot.locked == *_node2dLockPending)
        _node2dLockPending.reset();
      else
        snapshot.locked = *_node2dLockPending;
    }
    _node2dLockedSnapshot = snapshot.locked;
    _node2dSelfLockedSnapshot = snapshot.selfLocked;
    _node2dTransformLockedSnapshot = snapshot.transformLocked;
    _node2dPositionSnapshot = snapshot.position;
    _node2dRotationSnapshot = snapshot.rotation;
    _node2dScaleSnapshot = snapshot.scale;
    _node2dSizeSnapshot = snapshot.size;
    _node2dPivotSnapshot = snapshot.pivot;
    _node2dOpacitySnapshot = snapshot.opacity;
    _components2dSnapshot = std::move(snapshot.components);
  };

  auto runtime = runtimeForSceneId(_sceneId);
  if (runtime) {
    // Primary source for both threaded and non-threaded runtimes: the published
    // object directory mirror.
    if (auto directory = runtime->latestObjectDirectory()) {
      if (auto snapshot = buildLayerSnapshot(*directory, nodeId)) {
        apply(std::move(*snapshot));
        mergeSelection2d(directory.get());
        if (emitChanged)
          emitLayerChanged();
        return;
      }
    }

    // Directory has not published this node yet. Threaded runtimes resolve the
    // component list in a runtime task and refresh asynchronously.
    if (runtime->isThreaded()) {
      QPointer<PhPropertyModel> guard(this);
      runtime->postTask([guard, nodeId](PhScene &runtimeScene) {
        QVariantList components = buildLayerComponentSnapshot(
            findSceneNodeById<PhLayer>(runtimeScene, nodeId));
        if (!guard)
          return;
        QMetaObject::invokeMethod(
            guard,
            [guard, nodeId, components = std::move(components)]() mutable {
              if (!guard || guard->_node2dId != nodeId)
                return;
              guard->_components2dSnapshot = std::move(components);
              guard->emitLayerChanged();
            },
            Qt::QueuedConnection);
      });
      return;
    }
  }

  // Non-threaded fallback: resolve synchronously inside a runtime task.
  apply(buildLayerSnapshot(resolveLayerById(_sceneId, nodeId)));
  mergeSelection2d(nullptr);
  if (emitChanged)
    emitLayerChanged();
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
  if (_sceneId == nextSceneId && _nodeId == nextNodeId && _node2dId.empty() &&
      !_resource && _objectId.empty())
    return;
  finishEdit(false);
  clearResourcePropertyChangeConnection();
  const bool hadLayer = !_node2dId.empty();
  const bool hadResource = _resource != nullptr;
  const bool hadScene = !_sceneId.empty();
  const bool hadObject = !_objectId.empty();
  _resource.reset();
  _nodeId = nextNodeId;
  _node2dId.clear();
  _objectId.clear();
  _sceneId = nextSceneId;
  _rotCacheValid = false;
  _nodeLockPending.reset();
  _node2dLockPending.reset();
  auto *node = resolveNode3dById(nextSceneId, nextNodeId);
  _revision = node ? node->getPropertyRevision() : 0;
  _pendingRevision = _revision;
  _resourceRefreshPending = false;
  refreshComponentSnapshots(false);
  refreshObjectSnapshot(false);
  refreshSceneSnapshot(false);
  if (hadLayer)
    emit node2dChanged();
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

void PhPropertyModel::refreshFromLayerChange(uint64_t revision) {
  _pendingRevision = revision;
  if (revision <= _revision)
    return;
  _revision = revision;
  refreshLayerComponentSnapshot(false);
  emitLayerChanged();
  emitRevisionChanged();
}

void PhPropertyModel::refreshFromLocalEdit2d() {
  auto *node = resolveLayerById(_sceneId, _node2dId);
  const uint64_t objectRevision = node ? node->getPropertyRevision() : 0;
  refreshFromLayerChange(std::max(_revision + 1, objectRevision));
}

void PhPropertyModel::clearResourcePropertyChangeConnection() {
  if (_resource && _resourcePropertyChangeConnectionId != 0) {
    _resource->disconnectPropertyChanged(_resourcePropertyChangeConnectionId);
  }
  _resourcePropertyChangeConnectionId = 0;
}

void PhPropertyModel::attachResourcePropertyChangeConnection() {
  if (!_resource) {
    return;
  }

  QPointer<PhPropertyModel> guard(this);
  PhResource *resource = _resource.get();
  _resourcePropertyChangeConnectionId =
      resource->onPropertyChanged([guard](const PhPropertyChangeEvent &event) {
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
  refreshComponentSnapshot(false);
  emitNodeChanged();
  emitRevisionChanged();
}

void PhPropertyModel::refreshFromLocalEdit() {
  auto *node = resolveNode3dById(_sceneId, _nodeId);
  const uint64_t objectRevision = node ? node->getPropertyRevision() : 0;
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
}

void PhPropertyModel::refreshFromResourceLocalEdit(bool queueRuntimeUpdate) {
  if (queueRuntimeUpdate)
    queueResourceRuntimeUpdate(_resource.get());
  const uint64_t objectRevision =
      _resource ? _resource->getPropertyRevision() : 0;
  refreshFromResourceChange(std::max(_revision + 1, objectRevision));
}

void PhPropertyModel::queueResourceRuntimeUpdate(PhResource *resource) {
  ::queueResourceRuntimeUpdate(resource, _rs);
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
      (!resource ||
       (_nodeId.empty() && _node2dId.empty() && _objectId.empty()))) {
    return;
  }

  finishEdit(false);
  clearResourcePropertyChangeConnection();
  const bool hadNode = !_nodeId.empty();
  const bool hadLayer = !_node2dId.empty();
  const bool hadScene = !_sceneId.empty();
  const bool hadObject = !_objectId.empty();

  _nodeId.clear();
  _node2dId.clear();
  _objectId.clear();
  _sceneId.clear();
  _resourceAssetPath.clear();
  _resource = std::move(resource);
  _scriptRunStatus.clear();
  _scriptRunOutput.clear();
  _scriptRunValue.clear();
  _scriptRunError.clear();
  _rotCacheValid = false;
  _revision = _resource ? _resource->getPropertyRevision() : 0;
  _pendingRevision = _revision;
  _resourceRefreshPending = false;
  refreshComponentSnapshots(false);
  refreshObjectSnapshot(false);
  refreshSceneSnapshot(false);
  attachResourcePropertyChangeConnection();

  if (hadNode)
    emit nodeChanged();
  if (hadLayer)
    emit node2dChanged();
  if (hadScene)
    emit sceneChanged();
  if (hadObject)
    emit objectChanged();
  emit resourceChanged();
  emit scriptRunResultChanged();
  emit revisionChanged();
}

void PhPropertyModel::setResourceFromAssetPath(const QString &assetPath) {
  auto *as = _as ? _as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
  auto *rs =
      _rs ? _rs : PhEngine::getInstance().getSubsystem<PhResourceServer>();
  if (assetPath.isEmpty()) {
    if (_resource)
      setResource(nullptr);
    return;
  }
  setSelectionCount(0);
  if (!as || !rs) {
    setResource(nullptr);
    return;
  }

  const PhAsset *asset = as->getByPath(assetPath.toStdString());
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

  if (!rs->isCreated(asset->id))
    as->openAsset(assetPath.toStdString());

  setResource(rs->getById(asset->id));
  _resourceAssetPath =
      assetPath; // setResource() cleared it; restore for header
  emit headerChanged();
  updatePreview();
}

namespace {

constexpr int kPreviewSize = 512;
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
  auto *as = _as ? _as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
  auto *ts = PhEngine::getInstance().getSubsystem<PhPreviewServer>();
  const PhAsset *asset = (!assetPath.isEmpty() && as)
                             ? as->getByPath(assetPath.toStdString())
                             : nullptr;
  // Container subresource: synthesize an asset keyed by the published global
  // id, backed by the owner's source file (drives cache freshness).
  PhAsset subAsset;
  const std::string assetRef = assetPath.toStdString();
  if (!asset && PhSubAsset::isSubAsset(assetRef) && as && _resource) {
    if (const PhAsset *owner = as->getByPath(PhSubAsset::ownerOf(assetRef))) {
      subAsset.id =
          PhSubAsset::makeId(owner->id, PhSubAsset::localOf(assetRef));
      auto *typeInfo = _resource->getTypeInfo();
      subAsset.typeName = typeInfo ? typeInfo->getName() : std::string{};
      subAsset.mode = owner->mode;
      subAsset.source = owner->source;
      asset = &subAsset;
    }
  }
  if (asset) {
    // The preview server owns surface resolution: the bound provider first,
    // then the type's declared metadata. One answer for every consumer.
    kind = ts ? QString::fromStdString(ts->previewSurfaceFor(*asset))
              : QStringLiteral("image");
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
    if (kind == QStringLiteral("texture")) {
      // Live texture (video / webcam / render target): hold an enable claim
      // while selected and poll for new frames; static thumbnails would only
      // ever show a stale first frame.
      if (auto texture =
              std::dynamic_pointer_cast<PhTextureResource>(_resource)) {
        if (_previewTexture != texture) {
          resetInteractivePreview();
          _previewTexture = texture;
          _lastTextureFrame = nullptr;
          texture->enable();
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
                        _previewMedia->getSource().get() != _resource.get())) {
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
    if (ts && ts->supports(*asset)) {
      QPointer<PhPropertyModel> self(this);
      const std::string cached = ts->requestThumbnail(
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
  _previewDuration = 0.0;
  if (_previewTexture) {
    _textureFeed->setTexture(nullptr);
    _previewTexture->disable();
    _previewTexture.reset();
  }
  _lastTextureFrame = nullptr;
  if (_textureTimer)
    _textureTimer->stop();
  // Closes what it opened and lets go of the resource's claim.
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
    auto *as =
        _as ? _as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
    auto *ts = PhEngine::getInstance().getSubsystem<PhPreviewServer>();
    const PhAsset *asset =
        as ? as->getByPath(_previewAssetPath.toStdString()) : nullptr;
    if (asset && ts)
      ts->storeThumbnail(*asset, 128, frame);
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
    auto *as =
        _as ? _as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
    auto *ts = PhEngine::getInstance().getSubsystem<PhPreviewServer>();
    const PhAsset *asset =
        as ? as->getByPath(_previewAssetPath.toStdString()) : nullptr;
    if (asset && ts)
      ts->storeThumbnail(*asset, 128, frame);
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
  if (!_orbitPreview || !_orbitPreview->isOpen()) {
    auto preview = std::make_unique<PhScene3dPreview>();
    if (_previewKind == QStringLiteral("mesh")) {
      // A mesh has no file of its own -- inside a container it is a published
      // subresource, so the inspected resource is what the session frames.
      auto mesh = std::dynamic_pointer_cast<PhMesh3dResource>(_resource);
      if (!mesh)
        return;
      mesh->load(); // bounds come from the geometry; framing needs them
      if (!preview->openMesh(std::move(mesh)))
        return;
    } else if (_previewKind == QStringLiteral("scene3d")) {
      auto *as =
          _as ? _as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
      const PhAsset *asset =
          as ? as->getByPath(_previewAssetPath.toStdString()) : nullptr;
      if (!asset || !preview->open(PhAssetServer::resolveSource(*asset)))
        return;
    } else {
      return;
    }
    _orbitPreview = std::move(preview);
  }
  _orbitPreview->rotate(yaw, pitch);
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
  if (auto frame = _orbitPreview->render(kPreviewSize)) {
    PhLiveImageProvider::publish(kLivePreviewKey, std::move(frame));
    _previewSource = PhLiveImageProvider::urlFor(kLivePreviewKey);
    emit previewChanged();
  }
}

void PhPropertyModel::setVideoPreviewPlaying(bool playing) {
  if (playing == _videoPlaying)
    return;
  if (playing) {
    if (_previewKind != QStringLiteral("video"))
      return;
    if (!_videoDecoder) {
      auto *as =
          _as ? _as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
      const PhAsset *asset =
          as ? as->getByPath(_previewAssetPath.toStdString()) : nullptr;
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
  for (const auto *list : {&_componentsSnapshot, &_components2dSnapshot})
    for (const QVariant &c : *list)
      keys.append(c.toMap().value("typeName").toString());
  for (const QString &key : keys)
    setCardCollapsed(key, collapsed);
}

void PhPropertyModel::setSceneId(const std::string &sceneId) {
  setSelectionCount(0);
  const std::string nextSceneId =
      !sceneId.empty() && hasSceneId(sceneId) ? sceneId : std::string{};
  if (_sceneId == nextSceneId && _nodeId.empty() && _node2dId.empty() &&
      !_resource && _objectId.empty()) {
    refreshSceneSnapshot(false);
    emit sceneChanged();
    return;
  }
  finishEdit(false);
  clearResourcePropertyChangeConnection();
  const bool hadNode = !_nodeId.empty();
  const bool hadLayer = !_node2dId.empty();
  const bool hadResource = _resource != nullptr;
  const bool hadObject = !_objectId.empty();
  _resource.reset();
  _nodeId.clear();
  _node2dId.clear();
  _objectId.clear();
  _sceneId = nextSceneId;
  _rotCacheValid = false;
  _nodeLockPending.reset();
  _node2dLockPending.reset();
  refreshComponentSnapshots(false);
  refreshObjectSnapshot(false);
  refreshSceneSnapshot(false);
  if (hadNode)
    emit nodeChanged();
  if (hadLayer)
    emit node2dChanged();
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
      _node2dId.empty() && !_resource)
    return;
  finishEdit(false);
  // Generic object selection is exclusive with every other inspector,
  // including the scene section: a graph node's own properties (inputs /
  // outputs / detail params) stand alone, without the scene playback bar.
  const bool hadNode = !_nodeId.empty();
  const bool hadLayer = !_node2dId.empty();
  const bool hadResource = _resource != nullptr;
  const bool hadScene = !_sceneId.empty();
  if (hadResource)
    clearResourcePropertyChangeConnection();
  _resource.reset();
  _nodeId.clear();
  _node2dId.clear();
  _objectId = nextObjectId;
  _sceneId = nextSceneId;
  _nodeLockPending.reset();
  _node2dLockPending.reset();
  refreshComponentSnapshots(false);
  refreshObjectSnapshot(false);
  refreshSceneSnapshot(false);
  if (hadNode)
    emit nodeChanged();
  if (hadLayer)
    emit node2dChanged();
  if (hadResource)
    emit resourceChanged();
  if (hadScene)
    emit sceneChanged();
  emit objectChanged();
}

std::array<std::string, 3> PhPropertyModel::activeIds() const {
  return {_nodeId, _node2dId, _objectId};
}

void PhPropertyModel::refreshSelectionSnapshots() {
  if (!_nodeId.empty())
    refreshComponentSnapshot(true);
  else if (!_node2dId.empty())
    refreshLayerComponentSnapshot(true);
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
  if (selection.kind == Kind::Node3d || selection.kind == Kind::Layer ||
      selection.kind == Kind::GraphNode)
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
    std::array<std::string, 3> active;
    ~OthersScope() {
      if (model->_selectionOthers.empty())
        model->setMixed({}, 0);
      if (othersChanged && active == model->activeIds())
        model->refreshSelectionSnapshots();
    }
  } othersScope{this, othersChanged, activeIds()};
  switch (selection.kind) {
  case Kind::Node3d:
    setNodeId(selection.sceneId, selection.activeId());
    return;
  case Kind::Layer:
    setLayerId(selection.sceneId, selection.activeId());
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
    return HeaderKind::Node3d;
  if (!_node2dId.empty())
    return HeaderKind::Layer;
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

QString PhPropertyModel::headerIcon() const {
  switch (headerKind()) {
  case HeaderKind::Node3d:
    return "box";
  case HeaderKind::Layer:
    return "rectangle";
  case HeaderKind::Object:
    return "point";
  case HeaderKind::Scene: {
    const QString &t = _sceneTypeSnapshot;
    if (t.contains("3d", Qt::CaseInsensitive))
      return "cube";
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
  auto *theme = PhEditor::getInstance().theme();
  const QColor c =
      theme ? theme->color(QStringLiteral("sceneType.") + QLatin1String(token))
            : QColor();
  return c.isValid() ? c.name() : QStringLiteral("#858585");
}

QString PhPropertyModel::headerColor() const {
  switch (headerKind()) {
  case HeaderKind::Node3d:
    return sceneTypeColor("scene3d");
  case HeaderKind::Layer:
    return sceneTypeColor("sceneComposite");
  case HeaderKind::Object:
    return sceneTypeColor("graph");
  case HeaderKind::Scene: {
    const QString &t = _sceneTypeSnapshot;
    if (t.contains("3d", Qt::CaseInsensitive))
      return sceneTypeColor("scene3d");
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
  case HeaderKind::Node3d:
  case HeaderKind::Layer:
  case HeaderKind::Object:
    return _sceneNameSnapshot;
  default:
    break;
  }
  return {};
}

QString PhPropertyModel::headerTypeName() const {
  switch (headerKind()) {
  case HeaderKind::Node3d:
    return phStripTypePrefix("Node3d");
  case HeaderKind::Layer:
    return phStripTypePrefix("Layer");
  case HeaderKind::Object:
    return phStripTypePrefix(objectTypeName());
  case HeaderKind::Resource:
    // A type that says what it is called, as the New menu shows it.
    if (const PhTypeInfo *type = _resource ? _resource->getTypeInfo() : nullptr;
        type && type->hasMetadata("label"))
      return QString::fromStdString(type->metaString("label"));
    return phDisplayTypeName(resourceTypeName());
  case HeaderKind::Scene:
    return phStripTypePrefix(_sceneTypeSnapshot);
  case HeaderKind::None:
    return {};
  }
  return {};
}

QString PhPropertyModel::headerName() const {
  switch (headerKind()) {
  case HeaderKind::Node3d:
    return name();
  case HeaderKind::Layer:
    return name2d();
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
  case HeaderKind::Node3d:
    applySceneObjectProperty(
        _sceneId, _nodeId, std::move(name), std::move(value),
        [this] { refreshFromLocalEdit(); }, toSelection);
    break;
  case HeaderKind::Layer:
    applySceneObjectProperty(
        _sceneId, _node2dId, std::move(name), std::move(value),
        [this] { refreshFromLocalEdit2d(); }, toSelection);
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
    if (auto *ss = PhEngine::getInstance().getSubsystem<PhSceneServer>())
      for (const auto &info : ss->getSceneInfos())
        if (info.id == _sceneId)
          path = QString::fromStdString(info.name);
  }
  auto *as = _as ? _as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
  // Only a file of its own can be renamed: a subresource answers to no path.
  if (path.isEmpty() || !as || !as->getByPath(path.toStdString()) ||
      !as->isWritable(path.toStdString()))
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
  case HeaderKind::Node3d:
  case HeaderKind::Layer:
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
  case HeaderKind::Node3d:
    return !_nodeId.empty() && _nodeLockedSnapshot;
  case HeaderKind::Layer:
    return !_node2dId.empty() && _node2dLockedSnapshot;
  case HeaderKind::Object:
    return !_objectId.empty() && _objectLockedSnapshot;
  default:
    return false;
  }
}

bool PhPropertyModel::headerTransformLocked() const {
  switch (headerKind()) {
  case HeaderKind::Node3d:
    return !_nodeId.empty() && _nodeTransformLockedSnapshot;
  case HeaderKind::Layer:
    return !_node2dId.empty() && _node2dTransformLockedSnapshot;
  default:
    return false;
  }
}

void PhPropertyModel::setHeaderTransformLocked(bool locked) {
  const auto kind = headerKind();
  if (kind != HeaderKind::Node3d && kind != HeaderKind::Layer)
    return;
  // Shown at once; the edit's refresh confirms it.
  (kind == HeaderKind::Node3d ? _nodeTransformLockedSnapshot
                              : _node2dTransformLockedSnapshot) = locked;
  emit headerChanged();
  applyHeaderProperty("transformLocked", PhVariant(locked));
}

bool PhPropertyModel::headerHasActive() const {
  const auto k = headerKind();
  return k == HeaderKind::Node3d || k == HeaderKind::Layer;
}

bool PhPropertyModel::headerActive() const {
  switch (headerKind()) {
  case HeaderKind::Node3d:
    return active();
  case HeaderKind::Layer:
    return active2d();
  default:
    return false;
  }
}

void PhPropertyModel::setHeaderActive(bool active) {
  applyHeaderProperty("active", PhVariant(active));
}

bool PhPropertyModel::headerHasLock() const {
  const auto k = headerKind();
  return k == HeaderKind::Node3d || k == HeaderKind::Layer ||
         k == HeaderKind::Object;
}

bool PhPropertyModel::headerLockInherited() const {
  switch (headerKind()) {
  case HeaderKind::Node3d:
    return !_nodeId.empty() && _nodeLockedSnapshot && !_nodeSelfLockedSnapshot;
  case HeaderKind::Layer:
    return !_node2dId.empty() && _node2dLockedSnapshot &&
           !_node2dSelfLockedSnapshot;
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
  case HeaderKind::Node3d:
    _nodeLockedSnapshot = locked;
    _nodeLockPending = locked;
    break;
  case HeaderKind::Layer:
    _node2dLockedSnapshot = locked;
    _node2dLockPending = locked;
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
  const HeaderKind kind = headerKind();
  if (kind != HeaderKind::Node3d && kind != HeaderKind::Layer)
    return;
  auto runtime = runtimeForSceneId(_sceneId);
  if (!runtime)
    return;
  const bool is3d = kind == HeaderKind::Node3d;
  const std::string nodeId = is3d ? _nodeId : _node2dId;
  QPointer<PhPropertyModel> guard(this);
  runtime->postTask([guard, nodeId, is3d](PhScene &scene) {
    bool effective = false;
    bool self = false;
    bool found = false;
    if (is3d) {
      if (auto *n = findSceneNodeById<PhNode3d>(scene, nodeId)) {
        effective = n->isLockedInHierarchy();
        self = n->isLocked();
        found = true;
      }
    } else {
      if (auto *n = findSceneNodeById<PhLayer>(scene, nodeId)) {
        effective = n->isLockedInHierarchy();
        self = n->isLocked();
        found = true;
      }
    }
    if (!found || !guard)
      return;
    QMetaObject::invokeMethod(
        guard,
        [guard, nodeId, is3d, effective, self]() {
          if (!guard)
            return;
          if (is3d) {
            if (guard->_nodeId != nodeId)
              return;
            guard->_nodeLockedSnapshot = effective;
            guard->_nodeSelfLockedSnapshot = self;
            guard->_nodeLockPending.reset();
          } else {
            if (guard->_node2dId != nodeId)
              return;
            guard->_node2dLockedSnapshot = effective;
            guard->_node2dSelfLockedSnapshot = self;
            guard->_node2dLockPending.reset();
          }
          guard->refreshHeader();
        },
        Qt::QueuedConnection);
  });
}

bool PhPropertyModel::headerHasTag() const {
  const auto k = headerKind();
  return k == HeaderKind::Node3d || k == HeaderKind::Layer;
}

QString PhPropertyModel::headerTag() const {
  switch (headerKind()) {
  case HeaderKind::Node3d:
    return tag();
  case HeaderKind::Layer:
    return tag2d();
  default:
    return {};
  }
}

void PhPropertyModel::setHeaderTag(const QString &tag) {
  applyHeaderProperty("tag", PhVariant(tag.toStdString()));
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
    refreshComponentSnapshot(false);
    emitNodeChanged();
  }
  if (!_node2dId.empty()) {
    refreshLayerComponentSnapshot(false);
    emitLayerChanged();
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
  auto *as = _as ? _as : PhEngine::getInstance().getSubsystem<PhAssetServer>();
  if (!as)
    return;
  // Strip any subresource fragment: the owner asset backs the data file.
  const PhAsset *asset =
      as->getByPath(PhSubAsset::ownerOf(_resourceAssetPath.toStdString()));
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

void PhPropertyModel::setObjectProperty(const QString &name,
                                        const QVariant &value) {
  applyObjectEdit([name = name.toStdString(),
                   value = phPlainQmlValue(value)](PhObject *object) {
    return phMakeValueEdit(object, name, value);
  });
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
    return phMakeRefEdit(object, name, resource->getId(), resource);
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

void PhPropertyModel::appendObjectListElement(const QString &name) {
  applyObjectEdit([name = name.toStdString()](PhObject *object) {
    return phMakeListResizeEdit(object, name, /*append=*/true, -1);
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
  applyObjectEdit([name = name.toStdString(), index,
                   value = phPlainQmlValue(value)](PhObject *object) {
    return phMakeListValueEdit(object, name, index, value);
  });
}

void PhPropertyModel::setObjectListElementKey(const QString &name, int index,
                                              const QString &key) {
  applyObjectEdit([name = name.toStdString(), index,
                   key = key.toStdString()](PhObject *object) {
    return phMakeMapKeyEdit(object, name, index, key);
  });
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

  auto *sceneServer = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  if (!sceneServer)
    return;

  if (_scenePausedSnapshot) {
    sceneServer->resumeScene(_sceneId);
    refreshSceneSnapshot(true);
    return;
  }

  if (sceneServer->startScene(_sceneId))
    refreshSceneSnapshot(true);
}

void PhPropertyModel::stopScene() {
  if (!hasSceneId(_sceneId))
    return;

  auto *sceneServer = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  if (sceneServer && sceneServer->stopScene(_sceneId))
    refreshSceneSnapshot(true);
}

void PhPropertyModel::pauseScene() {
  if (!hasSceneId(_sceneId))
    return;

  auto *sceneServer = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  if (!sceneServer)
    return;

  if (_sceneRunningSnapshot && !_scenePausedSnapshot) {
    if (sceneServer->pauseScene(_sceneId))
      refreshSceneSnapshot(true);
  } else if (_scenePausedSnapshot) {
    if (sceneServer->resumeScene(_sceneId))
      refreshSceneSnapshot(true);
  }
}

void PhPropertyModel::stepScene() {
  if (!hasSceneId(_sceneId))
    return;

  auto *sceneServer = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  if (sceneServer && sceneServer->stepScene(_sceneId))
    refreshSceneSnapshot(true);
}

// sceneProperties() and setSceneProperty() are defined below the anonymous
// namespace so they can use phVariantTypeName / phVariantToQVariant /
// phVariantFromQVariant.

QString PhPropertyModel::resourceName() const {
  if (!_resource) {
    return {};
  }
  const std::string &name = _resource->getName();
  return QString::fromStdString(name.empty() ? _resource->getId() : name);
}

QString PhPropertyModel::resourceTypeName() const {
  if (!_resource) {
    return {};
  }
  auto *typeInfo = _resource->getTypeInfo();
  return typeInfo ? QString::fromStdString(typeInfo->getName())
                  : QString("Unknown");
}

QVariantList PhPropertyModel::resourceProperties() const {
  return phResourceProperties(_resource.get());
}

QVariantList PhPropertyModel::resourceActions() const {
  QVariantList actions;
  PhTypeInfo *type = _resource ? _resource->getTypeInfo() : nullptr;
  if (!type)
    return actions;
  for (const PhAssetAction &action : PhAssetActions::forType(type->getName())) {
    if (action.parameterCount != 0 || !action.condition.empty())
      continue;
    QVariantMap row;
    row[QStringLiteral("method")] = QString::fromStdString(action.methodName);
    row[QStringLiteral("label")] = QString::fromStdString(action.label);
    actions.append(row);
  }
  return actions;
}

void PhPropertyModel::runResourceAction(const QString &method) {
  PhTypeInfo *type = _resource ? _resource->getTypeInfo() : nullptr;
  if (!type)
    return;
  for (const PhAssetAction &action : PhAssetActions::forType(type->getName()))
    if (action.methodName == method.toStdString()) {
      PhAssetActions::invoke(action, *_resource);
      return;
    }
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

  PhVariant phValue;
  auto *prop =
      phResolveAndConvert(_resource.get(), name.toStdString(), value, phValue);
  if (!prop)
    return;
  applyResourceProperty(_resource.get(), name.toStdString(), phValue);
  refreshFromResourceLocalEdit(false);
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
        return phMakeRefListElementEdit(object, name, index, resource->getId(),
                                        resource);
      });
}

void PhPropertyModel::appendResourceListElement(const QString &name) {
  applyResourceListEdit([name = name.toStdString()](PhObject *object) {
    return phMakeListResizeEdit(object, name, /*append=*/true, -1);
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
  applyResourceListEdit([name = name.toStdString(), index,
                         value = phPlainQmlValue(value)](PhObject *object) {
    return phMakeListValueEdit(object, name, index, value);
  });
}

void PhPropertyModel::setResourceListElementKey(const QString &name, int index,
                                                const QString &key) {
  applyResourceListEdit([name = name.toStdString(), index,
                         key = key.toStdString()](PhObject *object) {
    return phMakeMapKeyEdit(object, name, index, key);
  });
}

bool PhPropertyModel::addEmbeddedScriptComponent(const QString &language,
                                                 bool is2d) {
  auto *scripting = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  if (!scripting || !hasSceneId(_sceneId))
    return false;
  const std::string nodeId = is2d ? _node2dId : _nodeId;
  if (nodeId.empty())
    return false;

  // The class the object will run, from the same template a new script asset
  // starts from -- an embedded script is not a lesser kind of script, it is
  // the same one kept somewhere else.
  const std::string base = is2d ? "LayerComponent" : "Component3d";
  const QString name = PhEditor::getInstance().promptText(
      tr("New Embedded Script"), tr("Class name:"),
      QStringLiteral("NewScript"));
  if (name.trimmed().isEmpty())
    return false;

  const std::string className =
      PhScriptNaming::classIdentifier(name.trimmed().toStdString());
  if (const std::string conflict = PhScriptType::nameConflict(className);
      !conflict.empty()) {
    PhEditor::getInstance().warn(
        tr("New Embedded Script"),
        tr("%1.\n\nPick another name.").arg(QString::fromStdString(conflict)));
    return false;
  }

  const std::string code = scripting->getSourceTemplate(
      language.toStdString(), name.trimmed().toStdString(), base);
  if (code.empty())
    return false;

  const std::string languageName = language.toStdString();
  QPointer<PhPropertyModel> guard(this);
  postSceneMutationTask(
      _sceneId,
      [nodeId, is2d, code, languageName, className](PhScene &runtimeScene) {
        PhSceneObject *object = nullptr;
        if (is2d) {
          if (auto *node = findSceneNodeById<PhLayer>(runtimeScene, nodeId))
            object = node->createComponent("LayerComponent");
        } else {
          if (auto *node = findSceneNodeById<PhNode3d>(runtimeScene, nodeId))
            object = node->createComponent("Component3d");
        }
        if (!object)
          return;

        PhScriptHost &host = object->ensureScriptHost();
        host.setScriptMode(PhScriptSourceMode::Embedded);
        host.setScriptLanguage(languageName);
        host.setScriptClass(className);
        host.setScriptCode(code);
        object->reloadScript();
      },
      [guard, is2d] {
        if (!guard)
          return;
        if (is2d)
          guard->emitLayerChanged();
        else
          guard->emitNodeChanged();
      });
  return true;
}

namespace {

// The object a component row stands for. Its id rather than the object: the row
// was built from a snapshot, and the object belongs to another thread.
QString phScriptedObjectId(const QVariantList &snapshot, int index) {
  return snapshot.value(index).toMap().value("objectId").toString();
}

} // namespace

void PhPropertyModel::editComponentScript(int index) {
  const QString objectId = phScriptedObjectId(_componentsSnapshot, index);
  if (!objectId.isEmpty())
    emit scriptEditRequested(QString::fromStdString(_sceneId), objectId);
}

void PhPropertyModel::editLayerComponentScript(int index) {
  const QString objectId = phScriptedObjectId(_components2dSnapshot, index);
  if (!objectId.isEmpty())
    emit scriptEditRequested(QString::fromStdString(_sceneId), objectId);
}

void PhPropertyModel::removeComponentScript(int index) {
  removeObjectScript(phScriptedObjectId(_componentsSnapshot, index), false);
}

void PhPropertyModel::removeLayerComponentScript(int index) {
  removeObjectScript(phScriptedObjectId(_components2dSnapshot, index), true);
}

void PhPropertyModel::reassignComponentScript(int index) {
  reassignObjectScript(phScriptedObjectId(_componentsSnapshot, index), false);
}

void PhPropertyModel::reassignLayerComponentScript(int index) {
  reassignObjectScript(phScriptedObjectId(_components2dSnapshot, index), true);
}

// Point the slot at another script.
//
// The values authored against the old class stay on the object -- they are its
// data, not the class's -- so a class that declares the same members finds them
// again. That is the whole point: a script whose file was deleted is repaired
// here, where removing the component and adding another would take everything
// the author had set with it.
void PhPropertyModel::reassignObjectScript(const QString &objectId, bool is2d) {
  auto *assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  auto *scripting = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  if (!assets || !scripting || objectId.isEmpty())
    return;

  const QString assetsRoot =
      QString::fromStdString(PhFilePath::toUtf8(PhFilePath::assetsRoot()));
  const QString chosen = PhEditor::getInstance().pickPath(
      QStringLiteral("open"), tr("Reassign Script"), tr("Scripts (*.py *.cs)"),
      assetsRoot);
  if (chosen.isEmpty())
    return;

  auto script = std::dynamic_pointer_cast<PhScriptResource>(
      assets->openAsset(chosen.toStdString()));
  if (!script) {
    PhEditor::getInstance().warn(
        tr("Reassign Script"),
        tr("That file is not a script asset of this project."));
    return;
  }

  const std::vector<PhScriptClass> classes = scripting->classesOfScript(script);
  if (classes.empty()) {
    const std::string why = scripting->scriptDiagnostic(script);
    PhEditor::getInstance().warn(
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
        PhObject *object = PhObjectRegistry::resolve(id);
        if (!object)
          return;
        PhScriptHost &host = object->ensureScriptHost();
        host.setScriptMode(PhScriptSourceMode::Asset);
        host.setScriptAsset(PhRef<PhScriptResource>(script));
        host.setScriptClass(className);
        object->reloadScript();
      },
      [guard, is2d] {
        if (!guard)
          return;
        if (is2d)
          guard->emitLayerChanged();
        else
          guard->emitNodeChanged();
      });
}

void PhPropertyModel::removeObjectScript(const QString &objectId, bool is2d) {
  const std::string id = objectId.toStdString();
  if (id.empty())
    return;

  QPointer<PhPropertyModel> guard(this);
  postSceneMutationTask(
      _sceneId,
      [id](PhScene &) {
        PhObject *object = PhObjectRegistry::resolve(id);
        if (!object)
          return;
        // The source, not just the instance: the object goes back to being an
        // ordinary component of its own type, and its class is nobody's now.
        object->ensureScriptHost().setScriptSource({});
        object->ensureScriptHost().detachScript();
      },
      [guard, is2d] {
        if (!guard)
          return;
        if (is2d)
          guard->emitLayerChanged();
        else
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
    refreshFromResourceLocalEdit(false);
  }
  runScriptResource();
}

QVariantList PhPropertyModel::completeScriptResource(const QString &code,
                                                     int cursor) const {
  QVariantList items;
  auto script = std::dynamic_pointer_cast<PhScriptResource>(_resource);
  if (!script)
    return items;

  auto *server = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  if (!server)
    return items;

  const PhScriptCompletionResult result =
      server->complete(code.toStdString(), script->language(), cursor);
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

float PhPropertyModel::posX() const {
  return !_nodeId.empty() ? _nodePositionSnapshot.x() : 0.0f;
}
void PhPropertyModel::setPosX(float v) {
  applyTransform(_nodeId, "position",
                 node3dChannel(&PhTransformf::position, 0, v),
                 [this] { refreshFromLocalEdit(); });
}
float PhPropertyModel::posY() const {
  return !_nodeId.empty() ? _nodePositionSnapshot.y() : 0.0f;
}
void PhPropertyModel::setPosY(float v) {
  applyTransform(_nodeId, "position",
                 node3dChannel(&PhTransformf::position, 1, v),
                 [this] { refreshFromLocalEdit(); });
}
float PhPropertyModel::posZ() const {
  return !_nodeId.empty() ? _nodePositionSnapshot.z() : 0.0f;
}
void PhPropertyModel::setPosZ(float v) {
  applyTransform(_nodeId, "position",
                 node3dChannel(&PhTransformf::position, 2, v),
                 [this] { refreshFromLocalEdit(); });
}

float PhPropertyModel::scaleX() const {
  return !_nodeId.empty() ? _nodeScaleSnapshot.x() : 1.0f;
}
void PhPropertyModel::setScaleX(float v) {
  applyTransform(_nodeId, "scale", node3dChannel(&PhTransformf::scale, 0, v),
                 [this] { refreshFromLocalEdit(); });
}
float PhPropertyModel::scaleY() const {
  return !_nodeId.empty() ? _nodeScaleSnapshot.y() : 1.0f;
}
void PhPropertyModel::setScaleY(float v) {
  applyTransform(_nodeId, "scale", node3dChannel(&PhTransformf::scale, 1, v),
                 [this] { refreshFromLocalEdit(); });
}
float PhPropertyModel::scaleZ() const {
  return !_nodeId.empty() ? _nodeScaleSnapshot.z() : 1.0f;
}
void PhPropertyModel::setScaleZ(float v) {
  applyTransform(_nodeId, "scale", node3dChannel(&PhTransformf::scale, 2, v),
                 [this] { refreshFromLocalEdit(); });
}

namespace {
constexpr float kRad2Deg = 180.0f / std::numbers::pi_v<float>;
constexpr float kDeg2Rad = std::numbers::pi_v<float> / 180.0f;

float nearestEulerAngle(float angle, float reference) {
  return angle + std::round((reference - angle) / 360.0f) * 360.0f;
}

float cleanDisplayZero(float value) { return fuzzyZero(value) ? 0.0f : value; }

float eulerDistanceSquared(const std::array<float, 3> &a,
                           const std::array<float, 3> &b) {
  const float dx = a[0] - b[0];
  const float dy = a[1] - b[1];
  const float dz = a[2] - b[2];
  return dx * dx + dy * dy + dz * dz;
}

// Degrees as the panel shows them to a rotation, and back.
PhQuaternionf rotationFromDegrees(const std::array<float, 3> &angles) {
  return PhQuaternionf::fromEulerYXZ(PhVector3f(
      angles[0] * kDeg2Rad, angles[1] * kDeg2Rad, angles[2] * kDeg2Rad));
}

std::array<float, 3> degreesOf(const PhQuaternionf &rotation) {
  const PhVector3f e = rotation.toEulerYXZ();
  return {e.x() * kRad2Deg, e.y() * kRad2Deg, e.z() * kRad2Deg};
}

// How closely a rotation must match a hint for the hint to stand: well under
// what a float round trip through the scene loses, well over anything a user
// could see.
constexpr float kHintPrecision = 1e-4f;

// The triple for `rotation` nearest `reference`: each angle within a turn of
// it, and of the two triples every rotation has, the closer.
std::array<float, 3> degreesNearest(const PhQuaternionf &rotation,
                                    const std::array<float, 3> &reference) {
  const std::array<float, 3> e = degreesOf(rotation);
  const std::array<float, 3> base = {
      nearestEulerAngle(e[0], reference[0]),
      nearestEulerAngle(e[1], reference[1]),
      nearestEulerAngle(e[2], reference[2]),
  };
  // (x, y, z) and (180 - x, y + 180, z + 180) are the same rotation; x is the
  // middle angle of the YXZ order.
  const std::array<float, 3> alternate = {
      nearestEulerAngle(180.0f - e[0], reference[0]),
      nearestEulerAngle(e[1] + 180.0f, reference[1]),
      nearestEulerAngle(e[2] + 180.0f, reference[2]),
  };
  return eulerDistanceSquared(alternate, reference) <
                 eulerDistanceSquared(base, reference)
             ? alternate
             : base;
}

// A node never typed into has a zero hint, and so shows the triple nearest
// zero -- the plainest one.
std::array<float, 3> shownEulerAngles(const PhQuaternionf &rotation,
                                      const PhVector3f &hint) {
  const std::array<float, 3> h = {hint.x(), hint.y(), hint.z()};
  if (rotationFromDegrees(h).isApprox(rotation, kHintPrecision))
    return h;
  return degreesNearest(rotation, h);
}
} // namespace

void PhPropertyModel::refreshRotCache() const {
  if (_nodeId.empty()) {
    _cachedRotX = _cachedRotY = _cachedRotZ = 0.0f;
    _rotCacheValid = false;
    return;
  }

  const auto shown =
      shownEulerAngles(_nodeRotationSnapshot, _nodeEulerHintSnapshot);
  _cachedRotX = cleanDisplayZero(shown[0]);
  _cachedRotY = cleanDisplayZero(shown[1]);
  _cachedRotZ = cleanDisplayZero(shown[2]);
  _rotCacheValid = true;
}

float PhPropertyModel::rotX() const {
  if (_nodeId.empty())
    return 0.0f;
  if (!_rotCacheValid)
    refreshRotCache();
  return _cachedRotX;
}
void PhPropertyModel::applyEulerChange(int axis,
                                       std::function<float(float)> change) {
  if (_nodeId.empty() || !hasSceneId(_sceneId))
    return;
  auto runtime = runtimeForSceneId(_sceneId);
  if (!runtime)
    return;
  if (!_rotCacheValid)
    refreshRotCache();
  float *cached[] = {&_cachedRotX, &_cachedRotY, &_cachedRotZ};
  *cached[axis] = change(*cached[axis]);
  // The panel's node takes the angles it shows (the field must not jump); the
  // rest change this angle of the ones they show. Each keeps its angles as its
  // hint, in the same undo step, so they are what is shown from then on.
  const std::array<float, 3> activeAngles = {_cachedRotX, _cachedRotY,
                                             _cachedRotZ};
  std::vector<std::string> ids{_nodeId};
  ids.insert(ids.end(), _selectionOthers.begin(), _selectionOthers.end());
  runtime->postPropertyEdits(
      editSessionIdFor(_sceneId),
      [ids = std::move(ids), activeAngles, axis, change](PhScene &scene) {
        std::vector<PhScenePropertyEdit> edits;
        for (size_t i = 0; i < ids.size(); ++i) {
          auto *node =
              dynamic_cast<PhNode3d *>(findSceneObjectById(scene, ids[i]));
          if (!node)
            continue;
          std::array<float, 3> angles = activeAngles;
          if (i != 0) {
            angles = shownEulerAngles(node->transform().rotation(),
                                      node->eulerHint());
            angles[axis] = change(angles[axis]);
          }
          edits.push_back({PhRef<PhObject>(node), "rotation",
                           phWrap(rotationFromDegrees(angles))});
          edits.push_back(
              {PhRef<PhObject>(node), "eulerHint",
               phWrap(PhVector3f(angles[0], angles[1], angles[2]))});
        }
        return edits;
      },
      _cs);
  refreshAfterRuntimePropertyEdit(runtime, [this] { refreshFromLocalEdit(); });
}

void PhPropertyModel::setRotX(float v) { applyEulerChange(0, channelSetTo(v)); }
float PhPropertyModel::rotY() const {
  if (_nodeId.empty())
    return 0.0f;
  if (!_rotCacheValid)
    refreshRotCache();
  return _cachedRotY;
}
void PhPropertyModel::setRotY(float v) { applyEulerChange(1, channelSetTo(v)); }
float PhPropertyModel::rotZ() const {
  if (_nodeId.empty())
    return 0.0f;
  if (!_rotCacheValid)
    refreshRotCache();
  return _cachedRotZ;
}
void PhPropertyModel::setRotZ(float v) { applyEulerChange(2, channelSetTo(v)); }

void PhPropertyModel::adjustTransform(const QString &channel,
                                      const QVariant &edit) {
  auto relative = phRelativeChange(phPlainQmlValue(edit));
  if (!relative)
    return;
  const ChannelChange change = [relative = std::move(*relative)](float v) {
    return static_cast<float>(relative(v));
  };
  const auto refresh3d = [this] { refreshFromLocalEdit(); };
  const auto refresh2d = [this] { refreshFromLocalEdit2d(); };
  // Channels by the names PhPropertyModel::mixed() reports them under.
  if (channel == "posX" || channel == "posY" || channel == "posZ")
    applyTransform(_nodeId, "position",
                   node3dChannel(&PhTransformf::position,
                                 channel.back().unicode() - 'X', change),
                   refresh3d);
  else if (channel == "scaleX" || channel == "scaleY" || channel == "scaleZ")
    applyTransform(_nodeId, "scale",
                   node3dChannel(&PhTransformf::scale,
                                 channel.back().unicode() - 'X', change),
                   refresh3d);
  else if (channel == "rotX" || channel == "rotY" || channel == "rotZ")
    applyEulerChange(channel.back().unicode() - 'X', change);
  else if (channel == "posX2d" || channel == "posY2d")
    applyTransform(
        _node2dId, "position",
        node2dChannel(&PhLayer::position, channel == "posY2d", change),
        refresh2d);
  else if (channel == "scaleX2d" || channel == "scaleY2d")
    applyTransform(
        _node2dId, "scale",
        node2dChannel(&PhLayer::scale, channel == "scaleY2d", change),
        refresh2d);
  else if (channel == "sizeW" || channel == "sizeH")
    applyTransform(_node2dId, "size",
                   node2dChannel(&PhLayer::size, channel == "sizeH", change),
                   refresh2d);
  else if (channel == "pivotX" || channel == "pivotY")
    applyTransform(_node2dId, "pivot",
                   node2dChannel(&PhLayer::pivot, channel == "pivotY", change),
                   refresh2d);
  else if (channel == "rot2d")
    applyTransform(_node2dId, "rotation",
                   node2dScalar(&PhLayer::rotation, change), refresh2d);
  else if (channel == "opacity2d")
    applyTransform(_node2dId, "opacity",
                   node2dScalar(&PhLayer::opacity, change), refresh2d);
}

namespace {

// One line of an options_method list. A line is either a bare value, shown as
// itself, or "value\tlabel": what is stored apart from what is shown -- an id
// under a name, so two things of one name stay two choices and a rename does
// not change what was chosen.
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

// The choices a resource reference offers when its object says which fit
// (options_method): the candidates the picker lists and drops are checked
// against, and what the empty reference means -- the line with no id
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
  const PhTypeInfo *type = prop ? prop->getType() : nullptr;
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
  return QString::fromStdString(type->getName());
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

QString phVariantTypeName(const PhVariant &v) {
  using VT = PhVariant::ValueType;
  switch (v.getValueType()) {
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
  case VT::OBJECT_SHARED: {
    const auto &ti = v.getTypeInfo();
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

  for (const auto &enumValue : enumInfo->getValues()) {
    QVariantMap entry;
    entry["name"] = QString::fromStdString(enumValue.getName());
    entry["value"] = static_cast<qlonglong>(enumValue.getValue());
    values.append(entry);
  }
  return values;
}

// A reflected property can expose an enum either as its declared C++ type or
// as an integer tagged with enum metadata. Graph nodes use the latter form.
PhEnumInfo *phPropertyEnumInfo(const PhPropertyInfo *property) {
  if (!property)
    return nullptr;

  auto *propertyType = property->getType();
  if (propertyType && propertyType->isEnum())
    return propertyType->getEnumInfo();

  if (!property->hasMetadata("enum"))
    return nullptr;
  return PhTypeRegistry::getEnumInfoByName(
      property->getMetadata("enum").toString());
}

QVariant phVariantToQVariant(const PhVariant &v) {
  using VT = PhVariant::ValueType;
  switch (v.getValueType()) {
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
  case VT::OBJECT_SHARED: {
    const auto &ti = v.getTypeInfo();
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

QVariantMap phTransformPropMeta(const char *propName) {
  auto *ti = PhTypeRegistry::getType<PhTransformf>();
  if (!ti)
    return {{"editorVisible", true}};
  auto *prop = ti->getProperty(propName);
  if (!prop)
    return {{"editorVisible", true}};
  QVariantMap meta;
  for (const auto &key : prop->getMetadataKeys())
    meta[QString::fromStdString(key)] =
        phVariantToQVariant(prop->getMetadata(key));
  if (!meta.contains("editorVisible"))
    meta["editorVisible"] = true;
  return meta;
}

QVariantMap phPropertyMetadata(const PhPropertyInfo *prop) {
  QVariantMap meta;
  for (const auto &key : prop->getMetadataKeys()) {
    meta[QString::fromStdString(key)] =
        phVariantToQVariant(prop->getMetadata(key));
  }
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
  if (!property->metaBool(PhMeta::EditorVisible, true))
    return false;

  const PhVariant condition = property->getMetadata(PhMeta::EditorVisibleWhen);
  if (!condition.isValid())
    return true;
  if (!condition.isString())
    return false;

  const PhVariant value = lookup(condition.toString());
  if (!value.isValid())
    return false;

  const PhVariant expected = property->getMetadata(PhMeta::EditorVisibleEquals);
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
  const PhVariant source = property->getMetadata(PhMeta::WidgetSource);
  if (!source.isValid() || !source.isString())
    return {};
  return phVariantToQVariant(lookup(source.toString()));
}

// Addressable objects across all registered scenes, for the object-reference
// pickers of graph nodes (which reference scene objects by id). Mirrors the
// graph editor's own target enumeration so both panels offer the same choices.
struct SceneObjectRef {
  std::string id;
  std::string label;
};
std::vector<SceneObjectRef> collectSceneObjectRefs() {
  std::vector<SceneObjectRef> out;
  auto *ss = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  if (!ss)
    return out;
  for (const auto &sceneInfo : ss->getSceneInfos()) {
    // Scenes are registered by asset path; show a friendly file name instead.
    const QString rawName = QString::fromStdString(sceneInfo.name);
    const QString base = QFileInfo(rawName).completeBaseName();
    const QString prefix = base.isEmpty() ? rawName : base;
    auto runtime = ss->getRuntimeForSceneId(sceneInfo.id);
    if (!runtime)
      continue;
    auto directory = runtime->latestObjectDirectory();
    if (!directory)
      continue;
    for (const auto &entry : directory->objects) {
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
  if (auto *rs = PhEngine::getInstance().getSubsystem<PhResourceServer>())
    if (auto resource = rs->getById(id)) {
      if (!resource->getName().empty())
        return QString::fromStdString(resource->getName());
      if (auto *as = PhEngine::getInstance().getSubsystem<PhAssetServer>())
        if (const auto *asset = as->getById(id);
            asset && !asset->originalName.empty())
          return QString::fromStdString(asset->originalName);
      if (auto *type = resource->getTypeInfo())
        return phDisplayTypeName(QString::fromStdString(type->getName()));
    }
  return QString::fromStdString(id); // referent not currently addressable
}

// Settable property names of a scene object, by id — the choices for a graph
// node's "property" reference (which selects a property of its target object).
QVariantList objectEditablePropertyNames(const std::string &targetId) {
  QVariantList out;
  if (targetId.empty())
    return out;
  auto *ss = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  if (!ss)
    return out;
  for (const auto &sceneInfo : ss->getSceneInfos()) {
    auto runtime = ss->getRuntimeForSceneId(sceneInfo.id);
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

bool isGraphRef(const PhPropertyInfo *prop) { return prop->hasMetadata("ref"); }

PhObject *objectFromRefVariant(const PhVariant &v);

// The type the picker enumerates for a reference list. A list of scene objects
// asks for them under the root's name, the way a graph node's target does.
QString refListTypeName(const PhPropertyInfo *prop) {
  const std::string named = prop->getMetadata("refElement").toString();
  return phIsObjectRefElement(prop) ? QString("Object")
                                    : QString::fromStdString(named);
}

// One row of a reference list. A resource list holds the resources; an object
// list holds their ids, because an object survives neither a save nor the
// reload that rebuilds it.
QVariantMap refListElement(const PhVariant &element) {
  QVariantMap row;
  if (element.isString()) {
    const std::string &id = element.toString();
    row["id"] = QString::fromStdString(id);
    row["name"] = id.empty() ? QString("None") : objectRefDisplayName(id);
    return row;
  }
  if (auto *object = objectFromRefVariant(element)) {
    const std::string &id = object->getId();
    const std::string &name = object->getName();
    row["id"] = QString::fromStdString(id);
    row["name"] = QString::fromStdString(name.empty() ? id : name);
    return row;
  }
  row["id"] = QString();
  row["name"] = QString("None");
  return row;
}

// Whether a component's property holds an object id rather than a resource
// reference. Read from reflection through the snapshot's type name, so it needs
// neither the live object nor its runtime thread.
// The same question for a list's elements, answered from the snapshot.
bool isObjectRefListProperty(const QVariantList &components, int index,
                             const QString &propName) {
  if (index < 0 || index >= components.size())
    return false;
  auto *type = PhTypeRegistry::getTypeByName(
      components.at(index).toMap().value("typeName").toString().toStdString());
  return type &&
         phIsObjectRefElement(type->getProperty(propName.toStdString()));
}

bool isObjectRefProperty(const QVariantList &components, int index,
                         const QString &propName) {
  if (index < 0 || index >= components.size())
    return false;
  auto *type = PhTypeRegistry::getTypeByName(
      components.at(index).toMap().value("typeName").toString().toStdString());
  const auto *prop = type ? type->getProperty(propName.toStdString()) : nullptr;
  return prop && prop->hasMetadata("ref") &&
         prop->getMetadata("ref").toString() == "object";
}

// A graph-node reference property (("ref", ...)) whose value is a bare string.
// An object ref becomes a scene-object picker; a property ref becomes a name
// picker over the chosen target's settable properties (objectRefId).
//
// An object ref that also declares an options_method takes its choices from
// it rather than from every object of every scene: the object knows which ones
// fit (a camera, a canvas that would not loop). `options` is that method's
// result, "id\tlabel" per line, or null when there is none.
void fillGraphRefProperty(QVariantMap &pm, const PhPropertyInfo *prop,
                          const std::string &value,
                          const std::string &objectRefId,
                          const std::string *options = nullptr) {
  // The stored id is an implementation detail of the reference UI, so drop a
  // trailing "Id" for display (targetId -> target).
  QString label = QString::fromStdString(prop->getName());
  if (label.endsWith("Id"))
    label.chop(2);
  pm["label"] = label;

  if (prop->getMetadata("ref").toString() == "object") {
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
// raw-pointer variant (the resolved object), which getObjectRef() -- built for
// shared/weak holders -- does not read; fall back to the raw pointer so an
// object reference (a joint on a coupling, say) shows its target rather than
// "None".
PhObject *objectFromRefVariant(const PhVariant &v) {
  if (auto sp = v.getObjectRef())
    return static_cast<PhObject *>(sp.get());
  if (v.isRawRef())
    return static_cast<PhObject *>(v.getRawPtr());
  return nullptr;
}

// The id stored in this type's ("ref","object") property, if any — the target
// whose properties a sibling ("ref","property") picker should list.
std::string objectRefTargetId(void *object, PhTypeInfo *typeInfo) {
  for (size_t i = 0; i < typeInfo->getPropertyCount(); ++i) {
    auto *p = typeInfo->getPropertyAt(i);
    if (p->hasMetadata("ref") && p->getMetadata("ref").toString() == "object") {
      auto v = p->getValue(object);
      return v.isString() ? v.toString() : std::string{};
    }
  }
  return {};
}

std::string objectRefTargetId(const PhSceneObjectDirectoryEntry &entry,
                              PhTypeInfo *typeInfo) {
  for (size_t i = 0; i < typeInfo->getPropertyCount(); ++i) {
    auto *p = typeInfo->getPropertyAt(i);
    if (p->hasMetadata("ref") && p->getMetadata("ref").toString() == "object") {
      auto it = entry.propertyValues.find(p->getName());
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
  const QString declared = phDeclaredTypeName(prop);
  if (!declared.isEmpty())
    return declared;
  return kind == "stringOptions" ? QString("string") : kind;
}

// Every row says its type, so the panel and the graph canvas name it the same.
void phLabelRowTypes(QVariantList &rows, PhTypeInfo *typeInfo) {
  for (auto &row : rows) {
    QVariantMap pm = row.toMap();
    pm["typeLabel"] = phRowTypeLabel(
        pm, typeInfo->getProperty(pm.value("name").toString().toStdString()));
    row = pm;
  }
}

} // namespace

// Single reflection-driven property builder shared by every inspectable object
// (scene, resource, 2D/3D component) and by the settings panel. Produces a
// uniform descriptor list: {name, readonly, meta, typeName, value,
// (enum*/ref*/options)}. Declared in PhReflectedProperties.hpp; it takes a raw
// pointer because not everything reflected is a PhObject -- a settings section
// deliberately is not.
QVariantList phReflectedPropertiesFor(void *object, PhTypeInfo *typeInfo) {
  QVariantList props;
  if (!object || !typeInfo) {
    return props;
  }

  // Pre-scan the object-ref target so a sibling "property" ref can list the
  // settable properties of the currently chosen object.
  const std::string objectRefId = objectRefTargetId(object, typeInfo);

  for (size_t i = 0; i < typeInfo->getPropertyCount(); ++i) {
    auto *prop = typeInfo->getPropertyAt(i);
    const auto siblingValue = [object, typeInfo](std::string_view name) {
      auto *sibling = typeInfo->getProperty(name);
      return sibling ? sibling->getValue(object) : PhVariant();
    };
    if (!phPropertyEditorVisible(prop, siblingValue))
      continue;
    auto val = prop->getValue(object);
    auto *enumInfo = phPropertyEnumInfo(prop);

    QVariantMap pm;
    pm["name"] = QString::fromStdString(prop->getName());
    pm["readonly"] = prop->isReadOnly();
    pm["meta"] = phPropertyMetadata(prop);
    pm["widgetSource"] = phWidgetSourceValue(prop, siblingValue);

    // Resource reference: serialized as an object id with a friendly name.
    if (prop->hasMetadata("refType")) {
      pm["typeName"] = QString("ref");
      pm["refTypeName"] =
          QString::fromStdString(prop->getMetadata("refType").toString());
      if (auto *obj = objectFromRefVariant(val)) {
        const std::string &id = obj->getId();
        const std::string &name = obj->getName();
        pm["value"] = QString::fromStdString(id);
        pm["valueName"] = QString::fromStdString(name.empty() ? id : name);
      } else {
        pm["value"] = QString();
        pm["valueName"] = QString("None");
      }
      if (prop->hasMetadata("options_method"))
        if (auto listed = typeInfo->invoke(
                prop->getMetadata("options_method").toString(), object);
            listed.isString())
          applyRefOptions(pm, listed.toString());
      props.append(pm);
      continue;
    }

    // Graph-node reference (object target / property name), stored as a bare
    // string. Presented as a picker so the inspector matches the node editor.
    if (isGraphRef(prop)) {
      std::optional<std::string> options;
      if (prop->hasMetadata("options_method"))
        if (auto listed = typeInfo->invoke(
                prop->getMetadata("options_method").toString(), object);
            listed.isString())
          options = listed.toString();
      fillGraphRefProperty(pm, prop, val.isString() ? val.toString() : "",
                           objectRefId, options ? &*options : nullptr);
      props.append(pm);
      continue;
    }

    // Sequential container -> unified "list" descriptor. Elements are either
    // object references (declared via the refElement metadata) or editable
    // scalar values. The list is resizable when the property is writable: each
    // add/remove/edit commits the whole container back through the command
    // system (the getter hands out a copy, so in-place edits are local).
    {
      void *cptr = val.isRawRef() ? val.getRawPtr() : val.getObjectRef().get();
      auto *subType =
          cptr ? PhTypeRegistry::getType(&val.getTypeInfo()) : nullptr;
      auto *ci = subType && subType->isContainer() ? subType->getContainerInfo()
                                                   : nullptr;
      const bool isRefList = prop->hasMetadata("refElement");
      if (ci && (isRefList || ci->getType() == PhContainerType::Sequential ||
                 ci->getType() == PhContainerType::Associative)) {
        pm["typeName"] = QString("list");
        const size_t count = ci->getSize(cptr);
        // A map is a list whose rows are named. Everything else about the row
        // -- which editor, whether it can be removed -- is the same question.
        const std::vector<PhVariant> keys = phContainerKeys(ci, cptr);
        if (ci->getType() == PhContainerType::Associative) {
          QVariantList named;
          for (const PhVariant &key : keys)
            named.append(QString::fromStdString(key.toString()));
          pm["keyed"] = true;
          pm["keys"] = named;
        }
        QVariantList elems;

        if (isRefList) {
          pm["elementKind"] = QString("ref");
          pm["refTypeName"] = refListTypeName(prop);
          for (size_t k = 0; k < count; ++k)
            elems.append(
                refListElement(phContainerElementAt(ci, cptr, k, keys)));
        } else {
          // A script's list is type-erased -- one container type for every
          // element type, because the engine has no vector<T> to instantiate
          // from a name it learns at runtime -- so what it holds is said in the
          // metadata rather than in the container.
          const QString kind =
              prop->hasMetadata("elementType")
                  ? phElementKindByName(prop->getMetadata("elementType"))
                  : phScalarElementKind(phContainerRowTypeId(ci));
          pm["elementKind"] = kind;
          for (size_t k = 0; k < count; ++k)
            elems.append(
                phVariantToQVariant(phContainerElementAt(ci, cptr, k, keys)));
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
      pm["enumName"] = QString::fromStdString(enumInfo->getName());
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

    // If the property declares options_method, call it to get a dynamic
    // list: a string becomes "stringOptions", an int keeps its type and
    // carries the choices (its numbers as text) for the editor to offer.
    auto meta = pm["meta"].toMap();
    const bool isInt = pm["typeName"] == "int";
    if (meta.contains("options_method") &&
        (pm["typeName"] == "string" || isInt)) {
      auto methodName = meta["options_method"].toString().toStdString();
      auto listResult = typeInfo->invoke(methodName, object);
      if (listResult.isString()) {
        auto parts = QString::fromStdString(listResult.toString())
                         .split('\n', Qt::SkipEmptyParts);
        QVariantList options;
        QVariantList labels;
        for (const auto &s : parts)
          appendOption(s, options, labels);
        if (!options.isEmpty()) {
          if (!isInt)
            pm["typeName"] = "stringOptions";
          pm["options"] = options;
          pm["optionLabels"] = labels;
        }
      }
    }

    props.append(pm);
  }

  phLabelRowTypes(props, typeInfo);
  return props;
}

namespace {

QVariantList phReflectedProperties(PhObject *object) {
  return object ? phReflectedPropertiesFor(object, object->getTypeInfo())
                : QVariantList{};
}

void appendGraphNodeRows(PhTypeInfo *type, void *object, PhTypeInfo *stopAt,
                         QVariantList &rows, QSet<QString> &seen) {
  if (!type || !object || type == stopAt || stopAt->isDerivedFrom(type))
    return;
  for (const QVariant &row : phReflectedPropertiesFor(object, type))
    if (!seen.contains(row.toMap().value("name").toString())) {
      seen.insert(row.toMap().value("name").toString());
      rows.append(row);
    }
  for (size_t i = 0; i < type->getBaseClassCount(); ++i)
    if (auto *base = type->getBaseClassAt(i))
      appendGraphNodeRows(base->getType(), base->cast(object), stopAt, rows,
                          seen);
}

} // namespace

QVariantList phGraphNodeProperties(PhGraphNode *node) {
  QVariantList rows;
  QSet<QString> seen;
  if (node)
    appendGraphNodeRows(node->getTypeInfo(), node,
                        PhTypeRegistry::getType<PhGraphNode>(), rows, seen);
  return rows;
}

namespace {

// Bases first: what kind of thing it is, then what this one adds.
void appendResourceRows(PhTypeInfo *type, void *object, PhTypeInfo *stopAt,
                        QVariantList &rows, QSet<QString> &seen) {
  if (!type || !object || type == stopAt || !type->isDerivedFrom(stopAt))
    return;
  for (size_t i = 0; i < type->getBaseClassCount(); ++i)
    if (auto *base = type->getBaseClassAt(i))
      appendResourceRows(base->getType(), base->cast(object), stopAt, rows,
                         seen);
  for (const QVariant &row : phReflectedPropertiesFor(object, type))
    if (!seen.contains(row.toMap().value("name").toString())) {
      seen.insert(row.toMap().value("name").toString());
      rows.append(row);
    }
}

} // namespace

QVariantList phResourceProperties(PhResource *resource) {
  QVariantList rows;
  QSet<QString> seen;
  if (resource)
    appendResourceRows(resource->getTypeInfo(), resource,
                       PhTypeRegistry::getType<PhResource>(), rows, seen);
  return rows;
}

QVariantList
phReflectedPropertiesFor(const PhSceneObjectDirectoryEntry &entry) {
  QVariantList props;
  auto *typeInfo = PhTypeRegistry::getTypeByName(entry.typeName);
  if (!typeInfo)
    return props;

  const std::string objectRefId = objectRefTargetId(entry, typeInfo);

  for (size_t i = 0; i < typeInfo->getPropertyCount(); ++i) {
    auto *prop = typeInfo->getPropertyAt(i);
    const auto siblingValue = [&entry](std::string_view name) {
      const auto value = entry.propertyValues.find(std::string(name));
      return value != entry.propertyValues.end() ? value->second : PhVariant();
    };
    if (!phPropertyEditorVisible(prop, siblingValue))
      continue;
    auto valueIt = entry.propertyValues.find(prop->getName());
    PhVariant val =
        valueIt != entry.propertyValues.end() ? valueIt->second : PhVariant();
    auto *enumInfo = phPropertyEnumInfo(prop);

    QVariantMap pm;
    pm["name"] = QString::fromStdString(prop->getName());
    // An object the backend cannot simulate is shown but not editable: the
    // values would look configured while having no effect.
    const auto unsupportedProperty =
        entry.unsupportedProperties.find(prop->getName());
    const bool propertyUnsupported =
        unsupportedProperty != entry.unsupportedProperties.end();
    pm["readonly"] = prop->isReadOnly() || !entry.unsupportedFeature.empty() ||
                     propertyUnsupported;
    pm["meta"] = phPropertyMetadata(prop);
    pm["widgetSource"] = phWidgetSourceValue(prop, siblingValue);
    if (!entry.unsupportedFeature.empty())
      pm["unsupportedReason"] =
          QObject::tr("Not supported by this physics backend (%1)")
              .arg(QString::fromStdString(entry.unsupportedFeature));
    else if (propertyUnsupported)
      pm["unsupportedReason"] =
          QObject::tr("Not supported by this physics backend (%1)")
              .arg(QString::fromStdString(unsupportedProperty->second));

    if (prop->hasMetadata("refType")) {
      pm["typeName"] = QString("ref");
      pm["refTypeName"] =
          QString::fromStdString(prop->getMetadata("refType").toString());
      if (const auto *ref = resourceReferenceFor(entry, prop->getName())) {
        pm["value"] = QString::fromStdString(ref->resourceId);
        pm["valueName"] = QString::fromStdString(ref->resourceName);
      } else if (auto *obj = objectFromRefVariant(val)) {
        const std::string &id = obj->getId();
        const std::string &name = obj->getName();
        pm["value"] = QString::fromStdString(id);
        pm["valueName"] = QString::fromStdString(name.empty() ? id : name);
      } else {
        pm["value"] = QString();
        pm["valueName"] = QString("None");
      }
      if (auto options = entry.propertyOptions.find(prop->getName());
          options != entry.propertyOptions.end())
        applyRefOptions(pm, options->second);
      props.append(pm);
      continue;
    }

    if (isGraphRef(prop)) {
      // Choices the runtime resolved for us, as for a plain dropdown.
      const auto optionsIt = entry.propertyOptions.find(prop->getName());
      fillGraphRefProperty(
          pm, prop, val.isString() ? val.toString() : "", objectRefId,
          optionsIt != entry.propertyOptions.end() ? &optionsIt->second
                                                   : nullptr);
      props.append(pm);
      continue;
    }

    {
      void *cptr = val.isRawRef() ? val.getRawPtr() : val.getObjectRef().get();
      auto *subType =
          cptr ? PhTypeRegistry::getType(&val.getTypeInfo()) : nullptr;
      auto *ci = subType && subType->isContainer() ? subType->getContainerInfo()
                                                   : nullptr;
      const bool isRefList = prop->hasMetadata("refElement");
      if (ci && (isRefList || ci->getType() == PhContainerType::Sequential ||
                 ci->getType() == PhContainerType::Associative)) {
        pm["typeName"] = QString("list");
        const size_t count = ci->getSize(cptr);
        // A map is a list whose rows are named. Everything else about the row
        // -- which editor, whether it can be removed -- is the same question.
        const std::vector<PhVariant> keys = phContainerKeys(ci, cptr);
        if (ci->getType() == PhContainerType::Associative) {
          QVariantList named;
          for (const PhVariant &key : keys)
            named.append(QString::fromStdString(key.toString()));
          pm["keyed"] = true;
          pm["keys"] = named;
        }
        QVariantList elems;

        if (isRefList) {
          pm["elementKind"] = QString("ref");
          pm["refTypeName"] = refListTypeName(prop);
          for (size_t k = 0; k < count; ++k)
            elems.append(
                refListElement(phContainerElementAt(ci, cptr, k, keys)));
        } else {
          // A script's list is type-erased -- one container type for every
          // element type, because the engine has no vector<T> to instantiate
          // from a name it learns at runtime -- so what it holds is said in the
          // metadata rather than in the container.
          const QString kind =
              prop->hasMetadata("elementType")
                  ? phElementKindByName(prop->getMetadata("elementType"))
                  : phScalarElementKind(phContainerRowTypeId(ci));
          pm["elementKind"] = kind;
          for (size_t k = 0; k < count; ++k)
            elems.append(
                phVariantToQVariant(phContainerElementAt(ci, cptr, k, keys)));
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
      pm["enumName"] = QString::fromStdString(enumInfo->getName());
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

    // Dropdown choices the runtime resolved for us (options_method). The live
    // object is not reachable from here, so the directory carries them. An int
    // keeps its type and carries them, as on the live path.
    if (pm["typeName"] == "string") {
      auto optionsIt = entry.propertyOptions.find(prop->getName());
      if (optionsIt != entry.propertyOptions.end()) {
        QVariantList options;
        QVariantList labels;
        for (const auto &option :
             QString::fromStdString(optionsIt->second).split('\n'))
          appendOption(option, options, labels);
        if (options.size() > 1) {
          pm["typeName"] = QString("stringOptions");
          pm["options"] = options;
          pm["optionLabels"] = labels;
        }
      }
    } else if (pm["typeName"] == "int") {
      auto optionsIt = entry.propertyOptions.find(prop->getName());
      if (optionsIt != entry.propertyOptions.end()) {
        QVariantList options;
        QVariantList labels;
        for (const auto &option : QString::fromStdString(optionsIt->second)
                                      .split('\n', Qt::SkipEmptyParts))
          appendOption(option, options, labels);
        if (!options.isEmpty()) {
          pm["options"] = options;
          pm["optionLabels"] = labels;
        }
      }
    }
    props.append(pm);
  }

  phLabelRowTypes(props, typeInfo);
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
  switch (current.getValueType()) {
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
  case VT::OBJECT_SHARED: {
    const auto &ti = current.getTypeInfo();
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

PhComponent3d *getComp(PhNode3d *node, int idx) {
  if (!node)
    return nullptr;
  auto comps = node->getAllComponents();
  if (idx < 0 || idx >= static_cast<int>(comps.size()))
    return nullptr;
  return comps[idx];
}

// Resolve a property by name on `target` and convert the incoming QVariant to a
// PhVariant honoring the property's declared type (enum vs scalar/object).
// Returns the property, or nullptr if missing, read-only, or unconvertible.
PhPropertyInfo *phResolveAndConvert(PhObject *target, const std::string &name,
                                    const QVariant &value, PhVariant &out) {
  if (!target)
    return nullptr;
  auto *typeInfo = target->getTypeInfo();
  if (!typeInfo)
    return nullptr;
  // findProperty walks base classes (e.g. frameRate on the PhScene base of a
  // PhScene3d) and adjusts the object pointer for the resolving type.
  void *resolved = target;
  auto *prop = typeInfo->findProperty(name, target, &resolved);
  if (!prop || prop->isReadOnly())
    return nullptr;
  auto *propType = prop->getType();
  if (propType && propType->isEnum()) {
    out = static_cast<int64_t>(value.toLongLong());
    return prop;
  }
  if (!phVariantFromQVariant(prop->getValue(resolved), value, out))
    return nullptr;
  return prop;
}

// Why an object is broken, for the non-threaded path. Mirrors what
// describeSceneObject puts on a directory entry, so the panel reads one field
// whichever way it got its snapshot.
// What is wrong with this object's script, if anything.
//
// Through scriptHost(), not a cast: a host is something an object *has*, and
// has been since any object could be scripted. The cast this used to do never
// matched, so a component whose script was deleted or would not compile said
// nothing at all here.
QString phObjectError(const PhObject *object) {
  const PhScriptHost *host = object ? object->scriptHost() : nullptr;
  if (!host)
    return {};
  const QString diagnostic = QString::fromStdString(host->scriptDiagnostic());
  if (!host->scriptMissing())
    return diagnostic;
  return diagnostic.isEmpty() ? QObject::tr("The script is missing")
                              : diagnostic;
}

// What the panel says about the script an object runs: enough to see which
// class it is, whether it lives in an asset or in the object, and whether it
// is broken.
// The same, from the readonly directory: a threaded scene is read through that
// rather than through the live object, and a row only the non-threaded path
// filled would be a row nobody ever saw.
void phFillScriptSlot(QVariantMap &m,
                      const PhSceneObjectDirectoryEntry &entry) {
  m["scriptClass"] = QString::fromStdString(entry.scriptClass);
  if (entry.scriptClass.empty())
    return;
  m["objectId"] = QString::fromStdString(entry.id);
  m["scriptEmbedded"] = entry.scriptEmbedded;
  m["scriptMissing"] = entry.scriptMissing;
}

void phFillScriptSlot(QVariantMap &m, const PhObject *object) {
  const PhScriptHost *host = object ? object->scriptHost() : nullptr;
  if (!host || host->scriptSource().empty()) {
    m["scriptClass"] = QString();
    return;
  }
  m["objectId"] = QString::fromStdString(object->getId());
  m["scriptClass"] = QString::fromStdString(host->scriptClassName().empty()
                                                ? host->scriptClass()
                                                : host->scriptClassName());
  m["scriptEmbedded"] = host->scriptMode() == PhScriptSourceMode::Embedded;
  m["scriptMissing"] = host->scriptMissing();
}

// What a component's card shows besides its rows: its two switches, what its
// type says it is for (the title's tooltip), and whether a new one can be made
// to reset it to.
void phFillCardState(QVariantMap &m, const std::string &id,
                     const std::string &typeName, bool enabled, bool locked) {
  m["componentId"] = QString::fromStdString(id);
  m["enabled"] = enabled;
  m["locked"] = locked;
  const PhTypeInfo *type = PhTypeRegistry::getTypeByName(typeName);
  m["description"] =
      type ? QString::fromStdString(type->metaString(PhMeta::Description))
           : QString();
  m["canReset"] = type && type->getConstructorCount() > 0;
}

QVariantList buildComponentSnapshot(PhNode3d *node) {
  if (!node)
    return {};
  QVariantList list;
  auto comps = node->getAllComponents();
  for (int i = 0; i < static_cast<int>(comps.size()); ++i) {
    auto *comp = comps[i];
    if (comp->hasFlag(PhComponentFlag::EditorOnly))
      continue;
    auto *typeInfo = comp->getTypeInfo();

    QVariantMap m;
    m["index"] = i;
    // Raw reflected name alongside the display label: the Add Component menu
    // keys its conflict check off it (see PhComponentRules.hpp).
    m["typeName"] =
        typeInfo ? QString::fromStdString(typeInfo->getName()) : QString();
    phFillCardState(m, comp->getId(),
                    typeInfo ? typeInfo->getName() : std::string(),
                    comp->isEnabled(), comp->isLocked());
    m["type"] =
        typeInfo
            ? phDisplayTypeName(QString::fromStdString(typeInfo->getName()))
            : QString("Unknown");
    m["error"] = phObjectError(comp);
    phFillScriptSlot(m, comp);
    m["properties"] = phReflectedProperties(comp);

    list.append(m);
  }
  return list;
}

QVariantList buildLayerComponentSnapshot(PhLayer *node) {
  if (!node)
    return {};
  QVariantList list;
  auto comps = node->getAllComponents();
  for (int i = 0; i < static_cast<int>(comps.size()); ++i) {
    auto *comp = comps[i];
    if (comp->hasFlag(PhComponentFlag::EditorOnly))
      continue;
    auto *typeInfo = comp->getTypeInfo();
    QVariantMap m;
    m["index"] = i;
    // Raw reflected name alongside the display label: the Add Component menu
    // keys its conflict check off it (see PhComponentRules.hpp).
    m["typeName"] =
        typeInfo ? QString::fromStdString(typeInfo->getName()) : QString();
    phFillCardState(m, comp->getId(),
                    typeInfo ? typeInfo->getName() : std::string(),
                    comp->isEnabled(), comp->isLocked());
    m["type"] =
        typeInfo
            ? phDisplayTypeName(QString::fromStdString(typeInfo->getName()))
            : QString("Unknown");
    m["error"] = phObjectError(comp);
    phFillScriptSlot(m, comp);
    m["properties"] = QVariant::fromValue(phReflectedProperties(comp));

    list.append(m);
  }
  return list;
}

QVariantList buildComponentSnapshot(const PhSceneObjectDirectory &directory,
                                    const std::string &nodeId) {
  QVariantList list;
  auto entries = directory.childObjects(nodeId, PhSceneObjectKind::Component3d);
  for (int i = 0; i < static_cast<int>(entries.size()); ++i) {
    const auto *entry = entries[i];
    if (!entry)
      continue;

    QVariantMap m;
    m["index"] =
        entry->siblingIndex >= 0 ? entry->siblingIndex : static_cast<int>(i);
    m["typeName"] = QString::fromStdString(entry->typeName);
    phFillCardState(m, entry->id, entry->typeName, entry->active,
                    entry->locked);
    m["type"] =
        entry->typeName.empty()
            ? QString("Unknown")
            : phDisplayTypeName(QString::fromStdString(entry->typeName));
    m["error"] = QString::fromStdString(entry->error);
    phFillScriptSlot(m, *entry);
    m["properties"] = phReflectedPropertiesFor(*entry);
    list.append(m);
  }
  return list;
}

QVariantList
buildLayerComponentSnapshot(const PhSceneObjectDirectory &directory,
                            const std::string &nodeId) {
  QVariantList list;
  auto entries =
      directory.childObjects(nodeId, PhSceneObjectKind::LayerComponent);
  for (int i = 0; i < static_cast<int>(entries.size()); ++i) {
    const auto *entry = entries[i];
    if (!entry)
      continue;

    QVariantMap m;
    m["index"] =
        entry->siblingIndex >= 0 ? entry->siblingIndex : static_cast<int>(i);
    m["typeName"] = QString::fromStdString(entry->typeName);
    phFillCardState(m, entry->id, entry->typeName, entry->active,
                    entry->locked);
    m["type"] =
        entry->typeName.empty()
            ? QString("Unknown")
            : phDisplayTypeName(QString::fromStdString(entry->typeName));
    m["error"] = QString::fromStdString(entry->error);
    phFillScriptSlot(m, *entry);
    m["properties"] = QVariant::fromValue(phReflectedPropertiesFor(*entry));
    list.append(m);
  }
  return list;
}

Node3dSnapshot buildNode3dSnapshot(PhNode3d *node) {
  Node3dSnapshot snapshot;
  if (!node)
    return snapshot;

  snapshot.name = QString::fromStdString(node->getName());
  snapshot.tag = QString::fromStdString(node->getTag());
  snapshot.active = node->isActive();
  snapshot.locked = node->isLockedInHierarchy();
  snapshot.selfLocked = node->isLocked();
  snapshot.transformLocked = node->isTransformLocked();
  snapshot.position = node->transform().position();
  snapshot.scale = node->transform().scale();
  snapshot.rotation = node->transform().rotation();
  snapshot.eulerHint = node->eulerHint();
  snapshot.components = buildComponentSnapshot(node);
  return snapshot;
}

const PhVariant *directoryProperty(const PhSceneObjectDirectoryEntry &entry,
                                   const std::string &name) {
  auto it = entry.propertyValues.find(name);
  return it != entry.propertyValues.end() ? &it->second : nullptr;
}

template <typename T>
std::optional<T> directoryObjectValue(const PhSceneObjectDirectoryEntry &entry,
                                      const std::string &name) {
  auto *value = directoryProperty(entry, name);
  if (!value || value->getValueType() != PhVariant::ValueType::OBJECT_SHARED ||
      value->getTypeInfo() != typeid(T))
    return std::nullopt;
  auto object = value->getAs<T>();
  if (!object)
    return std::nullopt;
  return *object;
}

std::optional<float>
directoryFloatValue(const PhSceneObjectDirectoryEntry &entry,
                    const std::string &name) {
  auto *value = directoryProperty(entry, name);
  if (!value || !value->isValid())
    return std::nullopt;
  return static_cast<float>(value->toReal());
}

std::optional<Node3dSnapshot>
buildNode3dSnapshot(const PhSceneObjectDirectory &directory,
                    const std::string &nodeId) {
  auto *entry = directory.findObject(nodeId);
  if (!entry || entry->objectKind != PhSceneObjectKind::Node3d)
    return std::nullopt;

  Node3dSnapshot snapshot;
  snapshot.name = QString::fromStdString(entry->name);
  snapshot.tag = QString::fromStdString(entry->tag);
  snapshot.active = entry->active;
  snapshot.locked = entry->lockedInHierarchy;
  snapshot.selfLocked = entry->locked;
  snapshot.transformLocked = entry->transformLocked;
  if (auto value = directoryObjectValue<PhVector3f>(*entry, "position"))
    snapshot.position = *value;
  if (auto value = directoryObjectValue<PhVector3f>(*entry, "scale"))
    snapshot.scale = *value;
  if (auto value = directoryObjectValue<PhQuaternionf>(*entry, "rotation"))
    snapshot.rotation = *value;
  if (auto value = directoryObjectValue<PhVector3f>(*entry, "eulerHint"))
    snapshot.eulerHint = *value;
  snapshot.components = buildComponentSnapshot(directory, nodeId);
  return snapshot;
}

LayerSnapshot buildLayerSnapshot(PhLayer *node) {
  LayerSnapshot snapshot;
  if (!node)
    return snapshot;

  snapshot.name = QString::fromStdString(node->getName());
  snapshot.tag = QString::fromStdString(node->getTag());
  snapshot.active = node->isActive();
  snapshot.locked = node->isLockedInHierarchy();
  snapshot.selfLocked = node->isLocked();
  snapshot.transformLocked = node->isTransformLocked();
  snapshot.position = node->position();
  snapshot.rotation = node->rotation();
  snapshot.scale = node->scale();
  snapshot.size = node->size();
  snapshot.pivot = node->pivot();
  snapshot.opacity = node->opacity();
  snapshot.components = buildLayerComponentSnapshot(node);
  return snapshot;
}

std::optional<LayerSnapshot>
buildLayerSnapshot(const PhSceneObjectDirectory &directory,
                   const std::string &nodeId) {
  auto *entry = directory.findObject(nodeId);
  if (!entry || entry->objectKind != PhSceneObjectKind::Layer)
    return std::nullopt;

  LayerSnapshot snapshot;
  snapshot.name = QString::fromStdString(entry->name);
  snapshot.tag = QString::fromStdString(entry->tag);
  snapshot.active = entry->active;
  snapshot.locked = entry->lockedInHierarchy;
  snapshot.selfLocked = entry->locked;
  snapshot.transformLocked = entry->transformLocked;
  if (auto value = directoryObjectValue<PhVector2f>(*entry, "position"))
    snapshot.position = *value;
  if (auto value = directoryFloatValue(*entry, "rotation"))
    snapshot.rotation = *value;
  if (auto value = directoryObjectValue<PhVector2f>(*entry, "scale"))
    snapshot.scale = *value;
  if (auto value = directoryObjectValue<PhVector2f>(*entry, "size"))
    snapshot.size = *value;
  if (auto value = directoryObjectValue<PhVector2f>(*entry, "pivot"))
    snapshot.pivot = *value;
  if (auto value = directoryFloatValue(*entry, "opacity"))
    snapshot.opacity = *value;
  snapshot.components = buildLayerComponentSnapshot(directory, nodeId);
  return snapshot;
}

// Display string for a transient port value (empty while unset / not running).
QString formatPortValue(const PhVariant &v) {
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
  return QString::fromStdString(v.toString());
}

QVariantList portInfoList(const std::vector<PhGraphPort *> &ports) {
  QVariantList out;
  for (auto *p : ports) {
    QVariantMap m;
    m["id"] = QString::fromStdString(p->getId());
    m["name"] = QString::fromStdString(p->getName());
    m["dataType"] = QString::fromStdString(p->dataType());
    m["kind"] = p->isExec() ? QStringLiteral("exec") : QStringLiteral("data");
    m["value"] = formatPortValue(p->value());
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
  for (auto *p : node->getAllPorts()) {
    const QString v = formatPortValue(p->value());
    if (!v.isEmpty())
      out[QString::fromStdString(p->getId())] = v;
  }
  return out;
}

ObjectSnapshot buildObjectSnapshot(PhObject *object) {
  ObjectSnapshot snapshot;
  if (!object)
    return snapshot;

  snapshot.name = QString::fromStdString(object->getName());
  auto *typeInfo = object->getTypeInfo();
  snapshot.typeName = typeInfo ? QString::fromStdString(typeInfo->getName())
                               : QString("Object");
  if (auto *so = dynamic_cast<PhSceneObject *>(object)) {
    snapshot.locked = so->isLockedInHierarchy();
    snapshot.selfLocked = so->isLocked();
  }
  snapshot.error = phObjectError(object);
  auto *graphNode = dynamic_cast<PhGraphNode *>(object);
  snapshot.properties = graphNode ? phGraphNodeProperties(graphNode)
                                  : phReflectedProperties(object);
  if (auto *node = graphNode) {
    snapshot.inputs = portInfoList(node->getInputs());
    snapshot.outputs = portInfoList(node->getOutputs());
  }
  return snapshot;
}

SceneSnapshot buildSceneSnapshot(PhScene *scene) {
  SceneSnapshot snapshot;
  if (!scene)
    return snapshot;

  auto *typeInfo = scene->getTypeInfo();
  snapshot.typeName =
      typeInfo ? QString::fromStdString(typeInfo->getName()) : QString("Scene");
  snapshot.name = scene->getName().empty()
                      ? snapshot.typeName
                      : QString::fromStdString(scene->getName());
  snapshot.running = scene->isRunning();
  snapshot.paused = scene->getSceneState() == PhScene::SceneState::Paused;
  snapshot.properties =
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

QVariantMap PhPropertyModel::positionMeta() const {
  return phTransformPropMeta("position");
}
QVariantMap PhPropertyModel::rotationMeta() const {
  return phTransformPropMeta("rotation");
}
QVariantMap PhPropertyModel::scaleMeta() const {
  return phTransformPropMeta("scale");
}

QVariantList PhPropertyModel::components() const { return _componentsSnapshot; }

QStringList PhPropertyModel::componentTypes() const {
  auto *baseType = PhTypeRegistry::getType<PhComponent3d>();
  if (!baseType)
    return {};
  QStringList result;
  for (auto *t : PhTypeRegistry::getAllDerivedTypes(baseType)) {
    // Editor overlays (gizmo, shape editors) are reflected so they can be
    // created by name, but the user never adds them by hand.
    if (t->getConstructorCount() > 0 && !t->metaBool(PhMeta::EditorOnly))
      result << QString::fromStdString(t->getName());
  }
  return result;
}

namespace {
// Builds the Add Component menu from `types`, disabling the entries the node
// cannot take because a component already on it conflicts (PhComponentRules).
// `present` are the node's current raw type names, from the snapshot.
// "New Embedded Script": the same two questions as a script asset, minus the
// file. Godot calls these built-in scripts; they are for the logic that belongs
// to one object and would only clutter the asset tree.
void phAddEmbeddedScriptEntry(QMenu &menu, bool is2d, PhPropertyModel *model) {
  const auto languages = phScriptLanguageChoices();
  if (languages.isEmpty() || !model)
    return;

  const QString title = QObject::tr("New Embedded Script");
  if (languages.size() == 1) {
    QObject::connect(menu.addAction(title + QStringLiteral("...")),
                     &QAction::triggered, &menu,
                     [model, is2d, name = languages.front().first] {
                       model->addEmbeddedScriptComponent(name, is2d);
                     });
    return;
  }
  QMenu *sub = menu.addMenu(title);
  for (const auto &[label, extension] : languages)
    QObject::connect(sub->addAction(label + QStringLiteral("...")),
                     &QAction::triggered, sub, [model, is2d, label] {
                       model->addEmbeddedScriptComponent(label, is2d);
                     });
}

template <typename AddFn>
void phFillAddComponentMenu(QMenu &menu, const QStringList &types,
                            const QVariantList &present, AddFn add) {
  std::vector<const PhTypeInfo *> presentTypes;
  for (const QVariant &entry : present) {
    const QString name = entry.toMap().value("typeName").toString();
    if (!name.isEmpty())
      presentTypes.push_back(PhTypeRegistry::getTypeByName(name.toStdString()));
  }

  for (const QString &type : types) {
    const PhTypeInfo *info = PhTypeRegistry::getTypeByName(type.toStdString());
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
  auto *parentWidget = qobject_cast<QWidget *>(parent());
  QMenu menu(parentWidget);
  menu.setToolTipsVisible(true);
  phFillAddComponentMenu(menu, componentTypes(), _componentsSnapshot,
                         [this](const QString &type) { addComponent(type); });
  phAddNewScriptEntry(
      menu, tr("New Script"),
      phScriptBaseChoices(QStringLiteral("Component3d")),
      [this](const PhNewScript &script) {
        attachScriptAsset(script.assetPath);
      },
      [this] { emit assetsChanged(); });
  phAddEmbeddedScriptEntry(menu, false, this);
  if (!menu.isEmpty())
    menu.exec(QCursor::pos());
}

void PhPropertyModel::showAddComponentMenu2d() {
  auto *parentWidget = qobject_cast<QWidget *>(parent());
  QMenu menu(parentWidget);
  menu.setToolTipsVisible(true);
  phFillAddComponentMenu(
      menu, componentTypes2d(), _components2dSnapshot,
      [this](const QString &type) { addLayerComponent(type); });
  phAddNewScriptEntry(
      menu, tr("New Script"),
      phScriptBaseChoices(QStringLiteral("LayerComponent")),
      [this](const PhNewScript &script) {
        attachScriptAsset(script.assetPath);
      },
      [this] { emit assetsChanged(); });
  phAddEmbeddedScriptEntry(menu, true, this);
  if (!menu.isEmpty())
    menu.exec(QCursor::pos());
}

template <class NodeT, class ComponentT>
bool PhPropertyModel::addToSelection(
    const std::string &activeId,
    const std::vector<std::function<std::shared_ptr<ComponentT>()>> &makers,
    std::function<void()> refresh) {
  if (activeId.empty() || makers.empty() || !hasSceneId(_sceneId))
    return false;
  std::vector<std::pair<std::string, std::shared_ptr<ComponentT>>> planned;
  std::vector<std::string> ids{activeId};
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
      [planned, commandServer](PhScene &scene) {
        PhCommandGroupScope group(commandServer, planned.size(),
                                  "Add Component");
        for (const auto &[id, component] : planned) {
          auto *node = findSceneNodeById<NodeT>(scene, id);
          // Asked one at a time: an earlier one may be what a later one
          // conflicts with, or what it requires.
          if (!node || node->isLockedInHierarchy() ||
              !node->componentConflict(*component).empty() ||
              !phComponentMissingRequirement(component->getTypeInfo(),
                                             phPresentComponentTypes(*node))
                   .empty())
            continue;
          if (commandServer)
            commandServer->execute(
                std::make_unique<PhAddComponentCommand<NodeT>>(node,
                                                               component));
          else
            node->addComponent(component);
        }
      },
      std::move(refresh));
  return true;
}

template <class NodeT>
void PhPropertyModel::removeFromSelection(const std::string &activeId,
                                          int index,
                                          std::function<void()> refresh) {
  if (activeId.empty() || index < 0 || !hasSceneId(_sceneId))
    return;
  std::vector<std::string> ids{activeId};
  ids.insert(ids.end(), _selectionOthers.begin(), _selectionOthers.end());
  auto *commandServer = _cs;
  const auto componentIndex = static_cast<size_t>(index);
  postSceneMutationTask(
      _sceneId,
      [ids, commandServer, componentIndex](PhScene &scene) {
        auto *active = findSceneNodeById<NodeT>(scene, ids.front());
        if (!active || componentIndex >= active->getAllComponents().size())
          return;
        auto *removed = active->getAllComponents()[componentIndex];
        if (removed->isLockedInHierarchy())
          return;
        const PhTypeInfo *type = removed->getTypeInfo();
        std::vector<std::pair<NodeT *, size_t>> removals{
            {active, componentIndex}};
        for (size_t i = 1; i < ids.size(); ++i) {
          auto *node = findSceneNodeById<NodeT>(scene, ids[i]);
          if (!node || node->isLockedInHierarchy())
            continue;
          const auto components = node->getAllComponents();
          for (size_t c = 0; c < components.size(); ++c)
            if (components[c] && components[c]->getTypeInfo() == type) {
              // A locked one stays, and so does that node's.
              if (!components[c]->isLocked())
                removals.emplace_back(node, c);
              break;
            }
        }
        PhCommandGroupScope group(commandServer, removals.size(),
                                  "Remove Component");
        for (const auto &[node, c] : removals) {
          if (commandServer)
            commandServer->execute(
                std::make_unique<PhRemoveComponentCommand<NodeT>>(node, c));
          else
            node->removeComponent(node->getAllComponents()[c]);
        }
      },
      std::move(refresh));
}

void PhPropertyModel::addComponent(const QString &typeName) {
  const std::string type = typeName.toStdString();
  addToSelection<PhNode3d, PhComponent3d>(
      _nodeId,
      {[type] { return phCreateComponentInstance<PhComponent3d>(type); }},
      [this] { refreshFromLocalEdit(); });
}

void PhPropertyModel::removeComponentAt(int idx) {
  removeFromSelection<PhNode3d>(_nodeId, idx,
                                [this] { refreshFromLocalEdit(); });
}

QVariantList phRefCandidates(const QString &typeName, PhResourceServer *rs,
                             PhAssetServer *as) {
  // Graph-node object references (("ref","object")) point at scene objects, not
  // resources/assets — enumerate the registered scenes instead.
  if (typeName == "Object") {
    QVariantList result;
    for (const auto &ref : collectSceneObjectRefs()) {
      QVariantMap entry;
      entry["id"] = QString::fromStdString(ref.id);
      entry["name"] = QString::fromStdString(ref.label);
      result.append(entry);
    }
    return result;
  }

  if (!rs)
    rs = PhEngine::getInstance().getSubsystem<PhResourceServer>();
  if (!rs)
    return {};

  auto *targetType = PhTypeRegistry::getTypeByName(typeName.toStdString());

  QVariantList result;
  std::unordered_set<std::string> seen;

  // Resources already created in the ResourceServer
  for (const auto &id : rs->getCreatedIds()) {
    auto resource = rs->getById(id);
    if (!resource)
      continue;
    auto *resType = resource->getTypeInfo();
    if (!resType)
      continue;
    if (targetType &&
        (resType == targetType || resType->isDerivedFrom(targetType))) {
      QVariantMap entry;
      entry["id"] = QString::fromStdString(resource->getId());
      const auto &name = resource->getName();
      entry["name"] =
          QString::fromStdString(name.empty() ? resource->getId() : name);
      result.append(entry);
      seen.insert(resource->getId());
    }
  }

  // Project assets of a matching type, not yet opened (loaded on assignment)
  if (!as)
    as = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  if (as && targetType) {
    for (const auto *asset : as->allAssets()) {
      if (!asset || !asset->isValid() || seen.count(asset->id))
        continue;
      auto *assetType = PhTypeRegistry::getTypeByName(asset->typeName);
      if (!assetType ||
          (assetType != targetType && !assetType->isDerivedFrom(targetType)))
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
                    std::shared_ptr<PhResource> resource, const char *meta);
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
    rs = PhEngine::getInstance().getSubsystem<PhResourceServer>();
  if (!rs)
    return nullptr;

  if (auto resource = rs->getById(objectId.toStdString()))
    return resource;

  // Candidate may be a project asset not yet opened — load it on demand.
  if (!as)
    as = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  if (as)
    as->openAssetById(objectId.toStdString());
  return rs->getById(objectId.toStdString());
}

std::shared_ptr<PhResource>
PhPropertyModel::resolveResourceById(const QString &objectId) {
  return phResolveResourceById(objectId, _rs, _as);
}

// Asset-path assignment goes through the same PhDropServer resolution a scene
// drop uses, so "<path>#<localId>" sub-asset handling lives in one place.
std::shared_ptr<PhResource> phResolveAssetResource(const QString &assetPath) {
  auto *drops = PhEngine::getInstance().getSubsystem<PhDropServer>();
  if (!drops)
    return nullptr;

  const std::string ref = assetPath.toStdString();
  PhDropPayload payload;
  payload.kind = PhDropPayload::Kind::Asset;
  payload.path = PhSubAsset::ownerOf(ref);
  payload.fragment = PhSubAsset::localOf(ref);
  return drops->resolveResource(payload);
}

std::shared_ptr<PhResource>
PhPropertyModel::resolveAssetResource(const QString &assetPath) {
  return phResolveAssetResource(assetPath);
}

// True when `resource`'s type matches the reference type named in `meta`
// (refType / refElement); permissive when the metadata is absent.
static bool resourceMatchesRefType(PhPropertyInfo *prop, const char *meta,
                                   const PhResource &resource) {
  if (!prop->hasMetadata(meta))
    return true;
  auto *target =
      PhTypeRegistry::getTypeByName(prop->getMetadata(meta).toString());
  auto *actual = resource.getTypeInfo();
  return target && actual &&
         (actual == target || actual->isDerivedFrom(target));
}

static std::optional<PhScenePropertyEdit>
makeRefPropertyEdit(PhObject *comp, std::string propName,
                    std::shared_ptr<PhResource> resource, const char *meta) {
  if (!comp)
    return std::nullopt;

  auto *typeInfo = comp->getTypeInfo();
  if (!typeInfo)
    return std::nullopt;

  auto *prop = typeInfo->getProperty(propName);
  if (!prop || prop->isReadOnly())
    return std::nullopt;
  if (resource && !resourceMatchesRefType(prop, meta, *resource))
    return std::nullopt;

  auto *propType = prop->getType();
  const std::type_info *valueType =
      propType ? &propType->getTypeInfo()
               : (resource ? &typeid(*resource) : nullptr);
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
  auto *typeInfo = comp->getTypeInfo();
  if (!typeInfo)
    return std::nullopt;
  void *owner = comp;
  auto *prop = typeInfo->findProperty(propName, comp, &owner);
  if (!prop || prop->isReadOnly() || !prop->hasMetadata("refElement"))
    return std::nullopt;
  if (resource && !resourceMatchesRefType(prop, "refElement", *resource))
    return std::nullopt;

  auto *elemType =
      PhTypeRegistry::getTypeByName(prop->getMetadata("refElement").toString());
  const std::type_info *elemTi =
      elemType ? &elemType->getTypeInfo() : &typeid(PhResource);

  PhVariant cur = prop->getValue(owner);
  void *ptr = cur.isRawRef()      ? cur.getRawPtr()
              : cur.isObjectRef() ? cur.getObjectRef().get()
                                  : nullptr;
  auto *subType = ptr ? PhTypeRegistry::getType(&cur.getTypeInfo()) : nullptr;
  if (!subType || !subType->isContainer())
    return std::nullopt;
  auto *ci = subType->getContainerInfo();
  // Addressed the way its container addresses rows: a map has no setAt, and
  // calling one is not an error -- it simply does nothing.
  if (!phSetContainerElementAt(
          ci, ptr, index,
          PhVariant::fromSharedPtr(std::static_pointer_cast<void>(resource),
                                   elemTi)))
    return std::nullopt;
  return PhScenePropertyEdit{PhRef<PhObject>(comp), std::move(propName),
                             std::move(cur)};
}

// Replace one scalar element's value (from the inspector), commit whole list.
//
// The one edit that stays here rather than in PhPropertyEdits: it is the only
// one that has to read a value QML wrote, and that conversion is this file's.
std::optional<PhVariant> phListElementFromQml(void *object, PhTypeInfo *type,
                                              const std::string &propName,
                                              int index,
                                              const QVariant &qvalue) {
  PhVariant cur;
  void *ptr = nullptr;
  auto *ci = phResolveListProperty(object, type, propName, cur, ptr);
  if (!ci || index < 0 || index >= static_cast<int>(ci->getSize(ptr)))
    return std::nullopt;
  const std::vector<PhVariant> keys = phContainerKeys(ci, ptr);
  PhVariant newElem;
  if (!phVariantFromQVariant(
          phContainerElementAt(ci, ptr, static_cast<size_t>(index), keys),
          qvalue, newElem))
    return std::nullopt;
  if (!phSetContainerElementAt(ci, ptr, index, newElem))
    return std::nullopt;
  return cur;
}

std::optional<PhScenePropertyEdit> phMakeListValueEdit(PhObject *comp,
                                                       std::string propName,
                                                       int index,
                                                       const QVariant &qvalue) {
  auto value = comp ? phListElementFromQml(comp, comp->getTypeInfo(), propName,
                                           index, qvalue)
                    : std::nullopt;
  return phAsPropertyEdit(comp, std::move(propName), std::move(value));
}

std::optional<PhScenePropertyEdit>
phMakeValueEdit(PhObject *object, std::string propName, const QVariant &value) {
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
  auto *typeInfo = object ? object->getTypeInfo() : nullptr;
  void *owner = object;
  auto *prop =
      typeInfo ? typeInfo->findProperty(propName, object, &owner) : nullptr;
  if (!prop || prop->isReadOnly())
    return std::nullopt;
  if (prop->hasMetadata("ref"))
    return PhScenePropertyEdit{PhRef<PhObject>(object), std::move(propName),
                               PhVariant(id)};
  if (!id.empty() && !resource)
    return std::nullopt;
  if (resource && !resourceMatchesRefType(prop, "refType", *resource))
    return std::nullopt;
  auto *propType = prop->getType();
  const std::type_info *valueType =
      propType ? &propType->getTypeInfo()
               : (resource ? &typeid(*resource) : nullptr);
  return PhScenePropertyEdit{
      PhRef<PhObject>(object), std::move(propName),
      PhVariant::fromSharedPtr(std::static_pointer_cast<void>(resource),
                               valueType)};
}

std::optional<PhScenePropertyEdit>
phMakeRefListElementEdit(PhObject *object, std::string propName, int index,
                         const std::string &id,
                         std::shared_ptr<PhResource> resource) {
  auto *typeInfo = object ? object->getTypeInfo() : nullptr;
  void *owner = object;
  auto *prop =
      typeInfo ? typeInfo->findProperty(propName, object, &owner) : nullptr;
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

  auto edit =
      makeRefPropertyEdit(comp, propName.toStdString(), resource, "refType");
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

  auto edit =
      makeRefPropertyEdit(comp, propName.toStdString(), resource, "refType");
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
                  getComp(findSceneNodeById<PhNode3d>(runtimeScene, nodeId),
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
                getComp(findSceneNodeById<PhNode3d>(runtimeScene, nodeId),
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
                getComp(findSceneNodeById<PhNode3d>(runtimeScene, nodeId),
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
            return make(
                getComp(findSceneNodeById<PhNode3d>(runtimeScene, nodeId),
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
                                                 const QString &propName) {
  applyComponentListEdit(componentIndex, propName,
                         [pn = propName.toStdString()](PhObject *comp) {
                           return phMakeListResizeEdit(
                               comp, pn, /*append=*/true, /*eraseIndex=*/-1);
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
  applyComponentListEdit(componentIndex, propName,
                         [pn = propName.toStdString(), index,
                          value = phPlainQmlValue(value)](PhObject *comp) {
                           return phMakeListValueEdit(comp, pn, index, value);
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
            return getComp(findSceneNodeById<PhNode3d>(scene, nodeId),
                           componentIndex);
          },
          [propertyName = propName.toStdString(), resource](PhObject *object) {
            return makeRefPropertyEdit(object, propertyName, resource,
                                       "refType");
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
            return getComp(findSceneNodeById<PhNode3d>(scene, nodeId),
                           componentIndex);
          },
          [propertyName = propName.toStdString(), resource](PhObject *object) {
            return makeRefPropertyEdit(object, propertyName, resource,
                                       "refType");
          });
      refreshAfterRuntimePropertyEdit(runtime,
                                      [this] { refreshFromLocalEdit(); });
      return;
    }
  }
}

static PhLayerComponent *getComp2d(PhLayer *node, int idx) {
  if (!node)
    return nullptr;
  auto comps = node->getAllComponents();
  if (idx < 0 || idx >= static_cast<int>(comps.size()))
    return nullptr;
  return comps[idx];
}

void PhPropertyModel::setRefProperty2d(int componentIndex,
                                       const QString &propName,
                                       const QString &objectId) {
  if (_node2dId.empty())
    return;
  if (isObjectRefProperty(_components2dSnapshot, componentIndex, propName)) {
    setLayerComponentProperty(componentIndex, propName, objectId);
    return;
  }
  auto resource = resolveResourceById(objectId);
  if (!objectId.isEmpty() && !resource)
    return;

  if (hasSceneId(_sceneId)) {
    if (auto runtime = runtimeForSceneId(_sceneId)) {
      const std::string nodeId = _node2dId;
      postEdit(
          runtime, 0,
          [nodeId, componentIndex](PhScene &scene) -> PhObject * {
            return getComp2d(findSceneNodeById<PhLayer>(scene, nodeId),
                             componentIndex);
          },
          [propertyName = propName.toStdString(), resource](PhObject *object) {
            return makeRefPropertyEdit(object, propertyName, resource,
                                       "refType");
          });
      refreshAfterRuntimePropertyEdit(runtime,
                                      [this] { refreshFromLocalEdit2d(); });
      return;
    }
  }
}

void PhPropertyModel::setRefPropertyFromAsset2d(int componentIndex,
                                                const QString &propName,
                                                const QString &assetPath) {
  if (_node2dId.empty())
    return;
  auto resource = resolveAssetResource(assetPath);
  if (!resource)
    return;

  if (hasSceneId(_sceneId)) {
    if (auto runtime = runtimeForSceneId(_sceneId)) {
      const std::string nodeId = _node2dId;
      postEdit(
          runtime, 0,
          [nodeId, componentIndex](PhScene &scene) -> PhObject * {
            return getComp2d(findSceneNodeById<PhLayer>(scene, nodeId),
                             componentIndex);
          },
          [propertyName = propName.toStdString(), resource](PhObject *object) {
            return makeRefPropertyEdit(object, propertyName, resource,
                                       "refType");
          });
      refreshAfterRuntimePropertyEdit(runtime,
                                      [this] { refreshFromLocalEdit2d(); });
      return;
    }
  }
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
            return getComp(findSceneNodeById<PhNode3d>(scene, nodeId),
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

// ──────────────────────────────────────────────────────────────────────────
// 2D Node support
// ──────────────────────────────────────────────────────────────────────────

void PhPropertyModel::setLayerId(const std::string &sceneId,
                                 const std::string &nodeId) {
  const std::string nextSceneId =
      !nodeId.empty() && hasSceneId(sceneId) ? sceneId : std::string{};
  const std::string nextNodeId = !nextSceneId.empty() ? nodeId : std::string{};
  if (_sceneId == nextSceneId && _node2dId == nextNodeId && _nodeId.empty() &&
      !_resource && _objectId.empty())
    return;
  finishEdit(false);
  clearResourcePropertyChangeConnection();
  const bool hadNode = !_nodeId.empty();
  const bool hadResource = _resource != nullptr;
  const bool hadScene = !_sceneId.empty();
  const bool hadObject = !_objectId.empty();
  _resource.reset();
  _nodeId.clear();
  _node2dId = nextNodeId;
  _objectId.clear();
  _sceneId = nextSceneId;
  _rotCacheValid = false;
  _nodeLockPending.reset();
  _node2dLockPending.reset();
  auto *node = resolveLayerById(nextSceneId, nextNodeId);
  _revision = node ? node->getPropertyRevision() : 0;
  _pendingRevision = _revision;
  _resourceRefreshPending = false;
  refreshComponentSnapshots(false);
  refreshObjectSnapshot(false);
  refreshSceneSnapshot(false);
  if (hadNode)
    emit nodeChanged();
  if (hadResource)
    emit resourceChanged();
  if (hadScene)
    emit sceneChanged();
  if (hadObject)
    emit objectChanged();
  emit node2dChanged();
  emit revisionChanged();
}

quintptr PhPropertyModel::nodeKey2d() const { return objectIdKey(_node2dId); }

QString PhPropertyModel::name2d() const {
  return !_node2dId.empty() ? _node2dNameSnapshot : QString();
}

bool PhPropertyModel::active2d() const {
  return !_node2dId.empty() ? _node2dActiveSnapshot : false;
}

QString PhPropertyModel::tag2d() const {
  return !_node2dId.empty() ? _node2dTagSnapshot : QString();
}

float PhPropertyModel::posX2d() const {
  return !_node2dId.empty() ? _node2dPositionSnapshot.x() : 0.0f;
}
void PhPropertyModel::setPosX2d(float v) {
  applyTransform(_node2dId, "position", node2dChannel(&PhLayer::position, 0, v),
                 [this] { refreshFromLocalEdit2d(); });
}
float PhPropertyModel::posY2d() const {
  return !_node2dId.empty() ? _node2dPositionSnapshot.y() : 0.0f;
}
void PhPropertyModel::setPosY2d(float v) {
  applyTransform(_node2dId, "position", node2dChannel(&PhLayer::position, 1, v),
                 [this] { refreshFromLocalEdit2d(); });
}
float PhPropertyModel::rot2d() const {
  return !_node2dId.empty() ? _node2dRotationSnapshot : 0.0f;
}
void PhPropertyModel::setRot2d(float v) {
  if (_node2dId.empty() || !hasSceneId(_sceneId))
    return;
  applySceneObjectProperty(_sceneId, _node2dId, "rotation", PhVariant(v),
                           [this] { refreshFromLocalEdit2d(); });
}
float PhPropertyModel::scaleX2d() const {
  return !_node2dId.empty() ? _node2dScaleSnapshot.x() : 1.0f;
}
void PhPropertyModel::setScaleX2d(float v) {
  applyTransform(_node2dId, "scale", node2dChannel(&PhLayer::scale, 0, v),
                 [this] { refreshFromLocalEdit2d(); });
}
float PhPropertyModel::scaleY2d() const {
  return !_node2dId.empty() ? _node2dScaleSnapshot.y() : 1.0f;
}
void PhPropertyModel::setScaleY2d(float v) {
  applyTransform(_node2dId, "scale", node2dChannel(&PhLayer::scale, 1, v),
                 [this] { refreshFromLocalEdit2d(); });
}
float PhPropertyModel::sizeW() const {
  return !_node2dId.empty() ? _node2dSizeSnapshot.x() : 0.0f;
}
void PhPropertyModel::setSizeW(float v) {
  applyTransform(_node2dId, "size", node2dChannel(&PhLayer::size, 0, v),
                 [this] { refreshFromLocalEdit2d(); });
}
float PhPropertyModel::sizeH() const {
  return !_node2dId.empty() ? _node2dSizeSnapshot.y() : 0.0f;
}
void PhPropertyModel::setSizeH(float v) {
  applyTransform(_node2dId, "size", node2dChannel(&PhLayer::size, 1, v),
                 [this] { refreshFromLocalEdit2d(); });
}
float PhPropertyModel::pivotX() const {
  return !_node2dId.empty() ? _node2dPivotSnapshot.x() : 0.5f;
}
void PhPropertyModel::setPivotX(float v) {
  applyTransform(_node2dId, "pivot", node2dChannel(&PhLayer::pivot, 0, v),
                 [this] { refreshFromLocalEdit2d(); });
}
float PhPropertyModel::pivotY() const {
  return !_node2dId.empty() ? _node2dPivotSnapshot.y() : 0.5f;
}
void PhPropertyModel::setPivotY(float v) {
  applyTransform(_node2dId, "pivot", node2dChannel(&PhLayer::pivot, 1, v),
                 [this] { refreshFromLocalEdit2d(); });
}
float PhPropertyModel::opacity2d() const {
  return !_node2dId.empty() ? _node2dOpacitySnapshot : 1.0f;
}
void PhPropertyModel::setOpacity2d(float v) {
  if (_node2dId.empty() || !hasSceneId(_sceneId))
    return;
  applySceneObjectProperty(_sceneId, _node2dId, "opacity", PhVariant(v),
                           [this] { refreshFromLocalEdit2d(); });
}

QVariantList PhPropertyModel::components2d() const {
  return _components2dSnapshot;
}

QStringList PhPropertyModel::componentTypes2d() const {
  auto *baseType = PhTypeRegistry::getType<PhLayerComponent>();
  if (!baseType)
    return {};

  QStringList result;
  for (auto *t : PhTypeRegistry::getAllDerivedTypes(baseType))
    if (t->getConstructorCount() > 0 && !t->metaBool(PhMeta::EditorOnly))
      result << QString::fromStdString(t->getName());
  return result;
}

// --- Dropping a script onto the component list -----------------------------
//
// The other way round from Add Component: the class comes from the asset the
// user is holding rather than from a menu. Which class is the engine's decision
// (PhDropServer), exactly as it is for a drop onto an outliner row -- this only
// knows which node is being looked at.

bool PhPropertyModel::canDropComponent(const QString &descriptor) const {
  // Whichever kind of node the panel is showing; nothing selected takes no
  // drop at all.
  if (_nodeId.empty() && _node2dId.empty())
    return false;
  return PhDragItem::canDropAny(descriptor, _nodeId.empty()
                                                ? PhDropTarget::LayerComponent
                                                : PhDropTarget::Component3d);
}

bool PhPropertyModel::dropComponent(const QString &descriptor) {
  std::vector<std::pair<PhDropPayload, PhDropSlot>> scripts;
  for (const PhDragItem &item : PhDragItem::parseAll(descriptor)) {
    PhDropSlot slot;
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
  PhDropSlot slot;
  if (!resolveScriptSlot(payload, slot))
    return false;
  return addScriptComponents({{payload, slot}});
}

bool PhPropertyModel::resolveScriptSlot(const PhDropPayload &payload,
                                        PhDropSlot &slot) {
  auto *drops = PhEngine::getInstance().getSubsystem<PhDropServer>();
  auto *scripting = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
  if (!drops || !scripting || !hasSceneId(_sceneId) ||
      (_nodeId.empty() && _node2dId.empty()))
    return false;
  const PhDropTarget target = _nodeId.empty() ? PhDropTarget::LayerComponent
                                              : PhDropTarget::Component3d;
  if (drops->resolve(target, payload, slot))
    return true;

  // Ambiguous: several classes and none named. Ask rather than guess.
  auto script = std::dynamic_pointer_cast<PhScriptResource>(
      drops->resolveResource(payload));
  const auto classes = scripting->classesOfScript(script);
  if (classes.size() < 2)
    return false;
  QMenu menu(qobject_cast<QWidget *>(parent()));
  for (const PhScriptClass &cls : classes)
    menu.addAction(QString::fromStdString(cls.name));
  QAction *chosen = menu.exec(QCursor::pos());
  if (!chosen)
    return false;
  slot.scriptClassName = chosen->text().toStdString();
  return static_cast<bool>(drops->resolve(target, payload, slot));
}

bool PhPropertyModel::addScriptComponents(
    std::vector<std::pair<PhDropPayload, PhDropSlot>> scripts) {
  auto *drops = PhEngine::getInstance().getSubsystem<PhDropServer>();
  if (!drops || scripts.empty())
    return false;
  // Each node gets its own instance of each class: resolved once per node.
  if (_nodeId.empty()) {
    std::vector<std::function<std::shared_ptr<PhLayerComponent>()>> makers;
    for (const auto &[payload, slot] : scripts)
      makers.push_back([drops, payload, slot] {
        return drops->resolve(PhDropTarget::LayerComponent, payload, slot)
            .component2d;
      });
    return addToSelection<PhLayer, PhLayerComponent>(
        _node2dId, makers, [this] { refreshFromLocalEdit2d(); });
  }
  std::vector<std::function<std::shared_ptr<PhComponent3d>()>> makers;
  for (const auto &[payload, slot] : scripts)
    makers.push_back([drops, payload, slot] {
      return drops->resolve(PhDropTarget::Component3d, payload, slot)
          .component3d;
    });
  return addToSelection<PhNode3d, PhComponent3d>(
      _nodeId, makers, [this] { refreshFromLocalEdit(); });
}

void PhPropertyModel::addLayerComponent(const QString &typeName) {
  const std::string type = typeName.toStdString();
  addToSelection<PhLayer, PhLayerComponent>(
      _node2dId,
      {[type] { return phCreateComponentInstance<PhLayerComponent>(type); }},
      [this] { refreshFromLocalEdit2d(); });
}

void PhPropertyModel::removeLayerComponentAt(int idx) {
  removeFromSelection<PhLayer>(_node2dId, idx,
                               [this] { refreshFromLocalEdit2d(); });
}

void PhPropertyModel::setLayerComponentProperty(int componentIndex,
                                                const QString &name,
                                                const QVariant &value) {
  if (_node2dId.empty())
    return;

  if (hasSceneId(_sceneId)) {
    if (auto runtime = runtimeForSceneId(_sceneId)) {
      const std::string nodeId = _node2dId;
      const std::string sceneId = _sceneId;
      const uint64_t sessionId =
          _sceneEditSessionActive && _sceneEditSessionSceneId == sceneId
              ? _sceneEditSessionId
              : 0;
      postEdit(
          runtime, sessionId,
          [nodeId, componentIndex](PhScene &scene) -> PhObject * {
            return getComp2d(findSceneNodeById<PhLayer>(scene, nodeId),
                             componentIndex);
          },
          [propertyName = name.toStdString(),
           value = phPlainQmlValue(value)](PhObject *object) {
            return phMakeValueEdit(object, propertyName, value);
          });
      refreshAfterRuntimePropertyEdit(runtime,
                                      [this] { refreshFromLocalEdit2d(); });
      return;
    }
  }
}

// ──────────────────────────────────────────────────────────────────────────
// Component cards
// ──────────────────────────────────────────────────────────────────────────

namespace {

template <class NodeT>
typename NodeT::ComponentType *componentAt(NodeT *node, int index) {
  if (!node || index < 0 ||
      static_cast<size_t>(index) >= node->getComponentCount())
    return nullptr;
  return node->getComponentShared(static_cast<size_t>(index)).get();
}

QString clipboardText() {
  const QClipboard *clipboard = QGuiApplication::clipboard();
  return clipboard ? clipboard->text() : QString();
}

// The copy text of the component at `index` on `nodeId`, read where it lives.
template <class NodeT>
std::string componentCopy(const std::shared_ptr<PhSceneRuntime> &runtime,
                          const std::string &nodeId, int index) {
  std::string text;
  if (runtime)
    runtime->runTaskSync(
        [&text, &nodeId, index](PhScene &scene) {
          if (auto *component =
                  componentAt(findSceneNodeById<NodeT>(scene, nodeId), index))
            text = phCopyComponent(*component);
        },
        PhSceneRuntime::Publish::WithNextStep);
  return text;
}

std::vector<const PhTypeInfo *> presentTypesOf(const QVariantList &cards) {
  std::vector<const PhTypeInfo *> types;
  for (const QVariant &card : cards)
    types.push_back(PhTypeRegistry::getTypeByName(
        card.toMap().value("typeName").toString().toStdString()));
  return types;
}

} // namespace

void PhPropertyModel::refreshComponents(bool is2d) {
  if (is2d)
    refreshFromLocalEdit2d();
  else
    refreshFromLocalEdit();
}

template <class NodeT>
void PhPropertyModel::setComponentValues(
    int index, std::function<std::unique_ptr<PhCommand>(PhObject *)> make) {
  constexpr bool is2d = std::is_same_v<NodeT, PhLayer>;
  const std::string nodeId = componentNodeId(is2d);
  if (nodeId.empty() || !make)
    return;
  auto *commandServer = _cs;
  postSceneMutationTask(
      _sceneId,
      [nodeId, index, make, others = _selectionOthers,
       commandServer](PhScene &scene) {
        PhObject *active =
            componentAt(findSceneNodeById<NodeT>(scene, nodeId), index);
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
        const std::string label = planned.front()->getName();
        PhCommandGroupScope group(commandServer, planned.size(), label);
        for (auto &command : planned) {
          if (commandServer)
            commandServer->execute(std::move(command));
          else
            command->execute();
        }
      },
      [this] { refreshComponents(is2d); });
}

void PhPropertyModel::resetComponent(int index, bool is2d) {
  auto make = [](PhObject *component) -> std::unique_ptr<PhCommand> {
    auto command = std::make_unique<PhResetComponentCommand>(component);
    if (!command->changesAnything())
      return nullptr;
    return command;
  };
  if (is2d)
    setComponentValues<PhLayer>(index, make);
  else
    setComponentValues<PhNode3d>(index, make);
}

void PhPropertyModel::setComponentCommand(int index, bool is2d,
                                          const std::string &command) {
  auto make = [command](PhObject *component) -> std::unique_ptr<PhCommand> {
    std::string why;
    auto made = phCreateCommand(
        command, {{"args", nlohmann::json::array({component->getId()})}}, &why);
    if (!made)
      PH_LOG_WARN("{}: {}", command, why);
    return made;
  };
  if (is2d)
    setComponentValues<PhLayer>(index, make);
  else
    setComponentValues<PhNode3d>(index, make);
}

void PhPropertyModel::pasteComponentValues(int index, bool is2d) {
  auto make = [copy = clipboardText().toStdString()](
                  PhObject *component) -> std::unique_ptr<PhCommand> {
    auto command =
        std::make_unique<PhPasteComponentValuesCommand>(component, copy);
    if (!command->changesAnything())
      return nullptr;
    return command;
  };
  if (is2d)
    setComponentValues<PhLayer>(index, make);
  else
    setComponentValues<PhNode3d>(index, make);
}

void PhPropertyModel::copyComponent(int index, bool is2d) {
  auto runtime = runtimeForSceneId(_sceneId);
  const std::string nodeId = componentNodeId(is2d);
  if (nodeId.empty() || !runtime)
    return;
  const std::string text =
      is2d ? componentCopy<PhLayer>(runtime, nodeId, index)
           : componentCopy<PhNode3d>(runtime, nodeId, index);
  if (text.empty())
    return;
  if (QClipboard *clipboard = QGuiApplication::clipboard())
    clipboard->setText(QString::fromStdString(text));
}

void PhPropertyModel::pasteComponentAsNew(bool is2d) {
  // Made here, one per node: making one may resolve a script (an asset read).
  const std::string text = clipboardText().toStdString();
  if (is2d)
    addToSelection<PhLayer, PhLayerComponent>(
        _node2dId, {[text] { return phPasteLayerComponent(text); }},
        [this] { refreshFromLocalEdit2d(); });
  else
    addToSelection<PhNode3d, PhComponent3d>(
        _nodeId, {[text] { return phPasteComponent3d(text); }},
        [this] { refreshFromLocalEdit(); });
}

template <class NodeT>
void PhPropertyModel::duplicateComponentOnNode(int index) {
  constexpr bool is2d = std::is_same_v<NodeT, PhLayer>;
  using ComponentT = typename NodeT::ComponentType;
  const std::string nodeId = componentNodeId(is2d);
  const std::string text =
      componentCopy<NodeT>(runtimeForSceneId(_sceneId), nodeId, index);
  std::shared_ptr<ComponentT> copy;
  if constexpr (is2d)
    copy = phPasteLayerComponent(text);
  else
    copy = phPasteComponent3d(text);
  if (!copy)
    return;
  auto *commandServer = _cs;
  postSceneMutationTask(
      _sceneId,
      [nodeId, index, copy, commandServer](PhScene &scene) {
        auto *node = findSceneNodeById<NodeT>(scene, nodeId);
        if (!node || node->isLockedInHierarchy() ||
            !node->componentConflict(*copy).empty())
          return;
        // Right after the original, as Duplicate puts a node.
        const size_t at = static_cast<size_t>(index) + 1;
        if (commandServer)
          commandServer->execute(
              std::make_unique<PhAddComponentCommand<NodeT>>(node, copy, at));
        else
          node->insertComponent(copy, at);
      },
      [this] { refreshComponents(is2d); });
}

void PhPropertyModel::duplicateComponent(int index, bool is2d) {
  if (is2d)
    duplicateComponentOnNode<PhLayer>(index);
  else
    duplicateComponentOnNode<PhNode3d>(index);
}

template <class NodeT>
void PhPropertyModel::moveComponentOnNode(int index, int before, int step) {
  constexpr bool is2d = std::is_same_v<NodeT, PhLayer>;
  const std::string nodeId = componentNodeId(is2d);
  if (nodeId.empty() || index < 0)
    return;
  auto *commandServer = _cs;
  postSceneMutationTask(
      _sceneId,
      [nodeId, index, before, step, commandServer](PhScene &scene) {
        auto *node = findSceneNodeById<NodeT>(scene, nodeId);
        auto *component = componentAt(node, index);
        if (!component || component->isLockedInHierarchy())
          return;
        const auto all = node->getAllComponents();
        const int count = static_cast<int>(all.size());
        auto shown = [&all](int i) {
          return !all[i]->hasFlag(PhComponentFlag::EditorOnly);
        };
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
          commandServer->execute(
              std::make_unique<PhMoveComponentCommand<NodeT>>(
                  node, static_cast<size_t>(index), static_cast<size_t>(to)));
        else
          node->moveComponent(component, static_cast<size_t>(to));
      },
      [this] { refreshComponents(is2d); });
}

void PhPropertyModel::moveComponent(int index, int before, bool is2d) {
  if (is2d)
    moveComponentOnNode<PhLayer>(index, before, 0);
  else
    moveComponentOnNode<PhNode3d>(index, before, 0);
}

void PhPropertyModel::moveComponentBy(int index, int step, bool is2d) {
  if (step == 0)
    return;
  if (is2d)
    moveComponentOnNode<PhLayer>(index, -1, step);
  else
    moveComponentOnNode<PhNode3d>(index, -1, step);
}

void PhPropertyModel::showComponentMenu(int index, bool is2d) {
  const QVariantList &cards =
      is2d ? _components2dSnapshot : _componentsSnapshot;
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
  const auto present = presentTypesOf(cards);
  const auto copied = phReadCopiedComponent(clipboardText().toStdString());
  const bool pasteable =
      copied && copied->kind == (is2d ? PhSceneObjectKind::LayerComponent
                                      : PhSceneObjectKind::Component3d);
  // Unique and exclusive components: a second one would be refused.
  auto conflictWith = [&present](const std::string &type) {
    const std::string conflict =
        phComponentConflict(PhTypeRegistry::getTypeByName(type), present);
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
      [this, index, is2d] { resetComponent(index, is2d); });
  // What the type says can be done to one of it (PhMeta::ComponentCommands).
  if (const PhTypeInfo *type =
          PhTypeRegistry::getTypeByName(typeName.toStdString());
      type && type->hasMetadata(PhMeta::ComponentCommands)) {
    menu->addSeparator();
    std::istringstream words(type->metaString(PhMeta::ComponentCommands));
    for (std::string command; words >> command;) {
      const PhTypeInfo *commandType = PhTypeRegistry::getTypeByName(command);
      const std::string label = commandType && commandType->hasMetadata("label")
                                    ? commandType->metaString("label")
                                    : command;
      add(QString::fromStdString(label), !locked && commandType,
          [this, index, is2d, command] {
            setComponentCommand(index, is2d, command);
          });
    }
  }
  menu->addSeparator();
  add(tr("Move Up"), !locked && position > 0,
      [this, index, is2d] { moveComponentBy(index, -1, is2d); });
  add(tr("Move Down"), !locked && position < cards.size() - 1,
      [this, index, is2d] { moveComponentBy(index, 1, is2d); });
  menu->addSeparator();
  add(tr("Copy Component"), true,
      [this, index, is2d] { copyComponent(index, is2d); });
  const QString pasteConflict =
      pasteable ? conflictWith(copied->typeName) : QString();
  add(
      tr("Paste Component As New"),
      !nodeLocked && pasteable && pasteConflict.isEmpty(),
      [this, is2d] { pasteComponentAsNew(is2d); }, pasteConflict);
  add(
      tr("Paste Component Values"),
      !locked && pasteable && copied->typeName == typeName.toStdString(),
      [this, index, is2d] { pasteComponentValues(index, is2d); },
      pasteable && copied->typeName != typeName.toStdString()
          ? tr("The clipboard holds a %1")
                .arg(
                    phDisplayTypeName(QString::fromStdString(copied->typeName)))
          : QString());
  const QString duplicateConflict = conflictWith(typeName.toStdString());
  add(
      tr("Duplicate Component"), !nodeLocked && duplicateConflict.isEmpty(),
      [this, index, is2d] { duplicateComponent(index, is2d); },
      duplicateConflict);
  menu->addSeparator();
  add(tr("Remove Component"), !locked, [this, index, is2d] {
    if (is2d)
      removeLayerComponentAt(index);
    else
      removeComponentAt(index);
  });
  menu->addSeparator();
  add(tr("Collapse All"), true, [this] { setAllCardsCollapsed(true); });
  add(tr("Expand All"), true, [this] { setAllCardsCollapsed(false); });
  menu->popup(QCursor::pos());
}

// ──────────────────────────────────────────────────────────────────────────
// Property rows and the transform card
// ──────────────────────────────────────────────────────────────────────────

namespace {

// What the transform card copies, and what its Reset sets back. A 2D node's
// size is copied but not reset: a new node's size is nobody's choice, and
// going back to it would shrink what the node shows to a default square.
const std::vector<std::string> &transformCopied(bool is2d) {
  static const std::vector<std::string> node3d{"position", "rotation", "scale"};
  static const std::vector<std::string> node2d{"position", "rotation", "scale",
                                               "size", "pivot"};
  return is2d ? node2d : node3d;
}
const std::vector<std::string> &transformReset(bool is2d) {
  static const std::vector<std::string> node2d{"position", "rotation", "scale",
                                               "pivot"};
  return is2d ? node2d : transformCopied(false);
}
std::string_view transformKind(bool is2d) {
  return is2d ? "transform2d" : "transform3d";
}

} // namespace

std::function<PhObject *(PhScene &)>
PhPropertyModel::rowTarget(const QString &target, int index, bool is2d) const {
  if (target == "object") {
    if (_objectId.empty())
      return {};
    return [id = _objectId](PhScene &scene) {
      return findSceneObjectById(scene, id);
    };
  }
  const bool component = target == "component";
  const std::string nodeId = componentNodeId(is2d);
  if (nodeId.empty() || (!component && target != "node"))
    return {};
  if (is2d)
    return [nodeId, index, component](PhScene &scene) -> PhObject * {
      auto *node = findSceneNodeById<PhLayer>(scene, nodeId);
      if (component)
        return componentAt(node, index);
      return node;
    };
  return [nodeId, index, component](PhScene &scene) -> PhObject * {
    auto *node = findSceneNodeById<PhNode3d>(scene, nodeId);
    if (component)
      return componentAt(node, index);
    return node;
  };
}

std::string PhPropertyModel::copyRowValue(const QString &target, int index,
                                          bool is2d, const std::string &name) {
  if (target == "resource")
    return _resource ? phCopyPropertyValue(*_resource, name) : std::string();
  auto where = rowTarget(target, index, is2d);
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
    const QString &target, int index, bool is2d, const std::string &name,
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
  auto where = rowTarget(target, index, is2d);
  auto runtime = runtimeForSceneId(_sceneId);
  if (!where || !runtime)
    return;
  postEdit(runtime, 0, where, make);
  refreshAfterRuntimePropertyEdit(runtime,
                                  [this, is2d] { refreshComponents(is2d); });
}

void PhPropertyModel::setNodeValues(
    bool is2d, std::string label,
    std::function<std::vector<std::pair<std::string, PhVariant>>(PhObject &)>
        valuesFor) {
  const std::string nodeId = componentNodeId(is2d);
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
  refreshAfterRuntimePropertyEdit(runtime,
                                  [this, is2d] { refreshComponents(is2d); });
}

void PhPropertyModel::showPropertyMenu(const QString &target, int index,
                                       bool is2d, const QString &name,
                                       bool editable) {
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
  add(tr("Reset to Default"), editable, [=, this] {
    setRowValue(target, index, is2d, property, [property](PhObject &object) {
      return phDefaultPropertyValue(object, property);
    });
  });
  menu->addSeparator();
  add(tr("Copy Value"), true, [=, this] {
    const std::string text = copyRowValue(target, index, is2d, property);
    if (QClipboard *board = QGuiApplication::clipboard();
        board && !text.empty())
      board->setText(QString::fromStdString(text));
  });
  add(tr("Paste Value"), editable && !clipboard.empty(), [=, this] {
    setRowValue(target, index, is2d, property,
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
  menu->popup(QCursor::pos());
}

void PhPropertyModel::showTransformMenu(bool is2d) {
  const bool editable = !headerLocked() && !headerTransformLocked();
  const std::string clipboard = clipboardText().toStdString();
  auto *menu = new QMenu(qobject_cast<QWidget *>(parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  auto add = [this, menu](const QString &text, bool enabled,
                          std::function<void()> act) {
    QAction *action = menu->addAction(text);
    action->setEnabled(enabled);
    connect(action, &QAction::triggered, this, std::move(act));
  };
  add(tr("Reset"), editable, [this, is2d] {
    setNodeValues(is2d, "Reset Transform", [is2d](PhObject &node) {
      std::vector<std::pair<std::string, PhVariant>> values;
      for (const auto &name : transformReset(is2d))
        if (PhVariant value = phDefaultPropertyValue(node, name);
            value.isValid())
          values.emplace_back(name, std::move(value));
      return values;
    });
  });
  menu->addSeparator();
  add(tr("Copy Transform"), true, [this, is2d] {
    const std::string text = [&] {
      std::string out;
      auto where = rowTarget("node", -1, is2d);
      auto runtime = runtimeForSceneId(_sceneId);
      if (where && runtime)
        runtime->runTaskSync(
            [&](PhScene &scene) {
              if (PhObject *node = where(scene))
                out = phCopyProperties(*node, transformCopied(is2d),
                                       transformKind(is2d));
            },
            PhSceneRuntime::Publish::WithNextStep);
      return out;
    }();
    if (QClipboard *board = QGuiApplication::clipboard();
        board && !text.empty())
      board->setText(QString::fromStdString(text));
  });
  add(tr("Paste Transform"),
      editable && phIsPropertiesCopy(clipboard, transformKind(is2d)),
      [this, is2d, clipboard] {
        setNodeValues(
            is2d, "Paste Transform", [is2d, clipboard](PhObject &node) {
              return phPastedProperties(node, clipboard, transformKind(is2d));
            });
      });
  menu->popup(QCursor::pos());
}

QString PhPropertyModel::componentDrag(int index, bool is2d) const {
  for (const QVariant &c : is2d ? _components2dSnapshot : _componentsSnapshot) {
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
