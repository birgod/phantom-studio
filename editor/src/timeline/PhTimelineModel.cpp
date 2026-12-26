#include "timeline/PhTimelineModel.hpp"

#include "PhEditor.hpp"
#include "asset/PhNewAsset.hpp"
#include "core/PhTimecode.hpp"
#include "property/PhReflectedProperties.hpp"
#include "timeline/PhClipTimeline.hpp"
#include "timeline/PhTimelineEdits.hpp"
#include <PhEngine.hpp>
#include <animation/PhAnimationBinding.hpp>
#include <animation/PhAnimationClip.hpp>
#include <animation/PhAnimationValueAdapter.hpp>
#include <animation/PhTimeline.hpp>
#include <animation/PhTimelinePlayer.hpp>
#include <audio/PhMusicalClock.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <command/PhCommandServer.hpp>
#include <command/component/PhAddComponentCommand.hpp>
#include <command/property/PhPropertyEditSession.hpp>
#include <core/PhObject.hpp>
#include <core/PhRef.hpp>
#include <core/PhTransport.hpp>
#include <graph/nodes/animation/PhAnimationNode.hpp>
#include <math/PhTween.hpp>
#include <reflection/PhMeta.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhVariant.hpp>
#include <resource/PhResourceContainer.hpp>
#include <resource/animation/PhAnimationClipResource.hpp>
#include <resource/animation/PhTimelineResource.hpp>
#include <resource/control/PhVariablesResource.hpp>
#include <scene/3d/components/PhAudioSourceComponent3d.hpp>
#include <scene/3d/components/PhMediaPlayerComponent3d.hpp>
#include <scene/3d/components/PhTimelineComponent3d.hpp>
#include <scene/PhAnimationHost.hpp>
#include <scene/PhComponent.hpp>
#include <scene/PhComponentCatalog.hpp>
#include <scene/PhScene.hpp>
#include <scene/PhSceneBoard.hpp>
#include <scene/PhSceneNode.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/PhSceneTransport.hpp>
#include <scene/composite/components/PhAudioPlayerLayerComponent.hpp>
#include <scene/composite/components/PhLottieLayerComponent.hpp>
#include <scene/composite/components/PhMediaPlayerLayerComponent.hpp>
#include <scene/composite/components/PhTimelineLayerComponent.hpp>

#include <QCursor>
#include <QIcon>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QPolygonF>
#include <QVariantMap>
#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <vector>

namespace {

// An Activation clip added without a length gets this much, so it shows as a
// block that can be stretched rather than a sliver that runs on forever. An
// empty Animation clip made from a lane's menu is as long.
constexpr double kDefaultActivationLength = 5.0;
// Points of a curve per clip, for the graph view.
constexpr int kCurveSamples = 96;
constexpr int kEaseSamples = 32;
// Two key times this close are one key.
constexpr double kKeyEpsilon = 1e-6;

QString displayName(PhObject *obj);

// What the panel edits is one of two things: a Timeline component's timeline,
// or the animation clip of something that plays one -- an Animation component,
// a graph's Animation node -- shown as a timeline (PhClipTimeline), so the same
// rows, keys and curves edit both.
bool isTimeline(PhObject *obj) {
  return dynamic_cast<PhTimelineComponent3d *>(obj) ||
         dynamic_cast<PhTimelineLayerComponent *>(obj);
}

bool playsClips(PhObject *obj) {
  return dynamic_cast<PhAnimationHost *>(obj) ||
         dynamic_cast<PhAnimationNode *>(obj);
}

// The clip shown of one that plays them: the one it is at.
std::shared_ptr<PhAnimationClipResource> clipOf(PhObject *obj) {
  if (auto *host = dynamic_cast<PhAnimationHost *>(obj))
    return host->current() ? host->current() : host->clip().shared();
  if (auto *node = dynamic_cast<PhAnimationNode *>(obj))
    return node->clip().shared();
  return nullptr;
}

// The asset a Timeline component plays in place of its own.
std::shared_ptr<PhTimelineResource> timelineAssetOf(PhObject *obj) {
  if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(obj))
    return c3->timelineResource().shared();
  if (auto *c2 = dynamic_cast<PhTimelineLayerComponent *>(obj))
    return c2->timelineResource().shared();
  return nullptr;
}

// A clip that came with a model is made again from its file each time: what
// would be keyed in it would be gone.
bool isImported(const PhAnimationClipResource &clip) {
  return PhResourceContainer::ownerOf(clip) != nullptr;
}

// A property of `obj`, its type's own or a base's; null when it has none.
const PhPropertyInfo *propertyOf(const PhObject &obj, const std::string &name) {
  PhTypeInfo *type = obj.typeInfo();
  return type ? type->resolveProperty(name, nullptr, nullptr) : nullptr;
}

std::string typeNameOf(const PhPropertyInfo &property) {
  return property.type() ? property.type()->name() : std::string();
}

// The node a component is on; the object itself when it is none.
PhObject *nodeOf(PhObject *obj) {
  if (auto *component = dynamic_cast<PhComponent *>(obj))
    if (PhSceneNode *node = component->ownerNode())
      return node;
  return obj;
}

// The owner behind a selection: the object itself when it is one, otherwise
// the selected node's first Timeline component, its Animation, or that of the
// nearest node above it: what is under an animated node is animated there.
PhObject *findOwner(PhScene &scene, const std::string &objectId) {
  PhObject *obj = scene.findObjectById(objectId);
  if (!obj || isTimeline(obj) || playsClips(obj))
    return obj;
  auto *selected = dynamic_cast<PhSceneNode *>(nodeOf(obj));
  if (!selected)
    return nullptr;
  for (PhComponent *component : selected->nodeComponents())
    if (isTimeline(component))
      return component;
  for (PhSceneNode *node = selected; node; node = node->parentNode())
    for (PhComponent *component : node->nodeComponents())
      if (playsClips(component))
        return component;
  return nullptr;
}

// Whether there is a timeline or a clip to show of it.
bool hasShown(PhObject *owner) { return isTimeline(owner) || clipOf(owner); }

// The timeline as the panel shows it: a Timeline component's (the one that
// plays), or a clip's.
PhTimeline timelineOf(PhObject *owner) {
  if (const auto asset = timelineAssetOf(owner))
    return *asset->timeline();
  if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(owner))
    return c3->player().activeTimeline();
  if (auto *c2 = dynamic_cast<PhTimelineLayerComponent *>(owner))
    return c2->player().activeTimeline();
  if (const auto clip = clipOf(owner))
    return PhClipTimeline::of(*clip->clip(),
                              dynamic_cast<PhAnimationHost *>(owner));
  return {};
}

void scrub(PhObject *owner, double time) {
  if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(owner)) {
    c3->setTime(time);
    c3->evaluateNow();
  } else if (auto *c2 = dynamic_cast<PhTimelineLayerComponent *>(owner)) {
    c2->setTime(time);
    c2->evaluateNow();
  } else if (auto *host = dynamic_cast<PhAnimationHost *>(owner)) {
    host->setTime(time);
    host->evaluateNow();
  }
}

bool playingOf(PhObject *owner) {
  if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(owner))
    return c3->playing();
  if (auto *c2 = dynamic_cast<PhTimelineLayerComponent *>(owner))
    return c2->playing();
  if (auto *host = dynamic_cast<PhAnimationHost *>(owner))
    return host->playing();
  if (auto *node = dynamic_cast<PhAnimationNode *>(owner))
    return node->running();
  return false;
}

bool recordingOf(PhObject *owner) {
  return isTimeline(owner) && owner->getProperty("recording").toBool();
}

double timeOf(PhObject *owner) {
  if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(owner))
    return c3->time();
  if (auto *c2 = dynamic_cast<PhTimelineLayerComponent *>(owner))
    return c2->time();
  if (auto *host = dynamic_cast<PhAnimationHost *>(owner))
    return host->time();
  if (auto *node = dynamic_cast<PhAnimationNode *>(owner))
    return node->time();
  return 0.0;
}

// A Timeline component loops itself; a clip says whether it does.
bool loopOf(PhObject *owner) {
  if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(owner))
    return c3->loop();
  if (auto *c2 = dynamic_cast<PhTimelineLayerComponent *>(owner))
    return c2->loop();
  const auto clip = clipOf(owner);
  return clip && clip->loop();
}

template <typename F> void transportOf(PhObject *owner, F &&f) {
  if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(owner))
    f(*c3);
  else if (auto *c2 = dynamic_cast<PhTimelineLayerComponent *>(owner))
    f(*c2);
  else if (auto *host = dynamic_cast<PhAnimationHost *>(owner))
    f(*host);
}

QString kindName(PhTimelineTrackKind kind) {
  switch (kind) {
  case PhTimelineTrackKind::Animation:
    return QStringLiteral("Animation");
  case PhTimelineTrackKind::Audio:
    return QStringLiteral("Audio");
  case PhTimelineTrackKind::Media:
    return QStringLiteral("Media");
  case PhTimelineTrackKind::Activation:
    return QStringLiteral("Activation");
  case PhTimelineTrackKind::Marker:
    return QStringLiteral("Marker");
  case PhTimelineTrackKind::Music:
    return QStringLiteral("Music");
  case PhTimelineTrackKind::Timeline:
    return QStringLiteral("Timeline");
  case PhTimelineTrackKind::Scene:
    return QStringLiteral("Scene");
  }
  return {};
}

// Which candidate list a track kind picks its clips from; empty when its clips
// point at no object (Animation embeds its keys and names its object on the
// track, a Marker is a name).
QString candidateKey(PhTimelineTrackKind kind) {
  switch (kind) {
  case PhTimelineTrackKind::Audio:
    return QStringLiteral("audio");
  case PhTimelineTrackKind::Media:
    return QStringLiteral("media");
  case PhTimelineTrackKind::Activation:
    return QStringLiteral("nodes");
  case PhTimelineTrackKind::Timeline:
    return QStringLiteral("timelines");
  case PhTimelineTrackKind::Scene:
    return QStringLiteral("scenes");
  default:
    return {};
  }
}

// Not the user's: editor gizmos, helpers the hierarchy hides, what a prefab
// shows.
bool isEditorObject(PhObject *obj) {
  if (auto *node = dynamic_cast<PhSceneNode *>(obj))
    return node->hasFlag(PhNodeFlag::EditorOnly) || !phIsListed(*node);
  if (auto *component = dynamic_cast<PhComponent *>(obj))
    return component->hasFlag(PhComponentFlag::EditorOnly) ||
           !component->ownerNode() || isEditorObject(component->ownerNode());
  return false;
}

// What a person calls an object: a component by the node it sits on.
QString displayName(PhObject *obj) {
  const PhObject *named = nodeOf(obj);
  const std::string &name = named->name();
  return QString::fromStdString(name.empty() ? named->id() : name);
}

// "Renderer", of RendererComponent3d.
QString componentName(const PhObject &component) {
  QString type = QString::fromStdString(component.typeName());
  for (const char *suffix : {"Component3d", "Component2d", "LayerComponent"})
    if (type.endsWith(QLatin1String(suffix)))
      type.chop(static_cast<int>(qstrlen(suffix)));
  return type;
}

// How long a player plays: its transport's word once it has opened its source,
// else what the component says.
double playerLength(PhObject *obj) {
  if (PhTransport *t = phFindTransport(obj))
    if (const double d = t->duration(); d > 0.0)
      return d;
  if (propertyOf(*obj, "duration")) {
    const PhVariant v = obj->getProperty("duration");
    if (v.isValid())
      return std::max(v.toReal(), 0.0);
  }
  return 0.0;
}

// What an Animation track's target is called: a node by its name, a component
// by its node's and its type's ("Cube › Renderer").
QString targetName(PhObject *obj) {
  return dynamic_cast<PhComponent *>(obj)
             ? displayName(obj) + QStringLiteral(" › ") + componentName(*obj)
             : displayName(obj);
}

// What the numbers of a variable are keyed as; empty for one without any.
std::string keyTypeOf(const PhVariablesResource &variables,
                      const std::string &name) {
  static const std::map<std::string, std::string> types = {
      {"number", "double"},
      {"bool", "bool"},
      {"color", "Color"},
      {"vec2", "Vector2f"},
      {"vec3", "Vector3f"}};
  const auto type = types.find(variables.typeOf(name));
  return type == types.end() ? std::string() : type->second;
}

// What an Animation track animates: an object of the scene, or a Variables
// asset (one it names is open, as the player has it).
PhObject *targetOf(PhScene &scene, const std::string &id) {
  if (id.empty())
    return nullptr;
  if (PhObject *obj = scene.findObjectById(id))
    return obj;
  PhAnimationBinding binding("current[]", id);
  binding.resolve(&scene);
  return binding.object();
}

const PhTimelinePlayer *playerOf(PhObject *obj) {
  if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(obj))
    return &c3->player();
  if (auto *c2 = dynamic_cast<PhTimelineLayerComponent *>(obj))
    return &c2->player();
  return nullptr;
}

// Whether a clip of `owner`'s timeline can play `obj`: another timeline, that
// does not play this one in its turn.
bool canPlay(PhScene &scene, PhObject *owner, PhObject *obj) {
  const PhTimelinePlayer *mine = playerOf(owner);
  const auto *other =
      dynamic_cast<const PhTimelinePlayer *>(phFindTransport(obj));
  return mine && other && other != mine &&
         !PhTimelinePlayer::conducts(&scene, *other, *mine);
}

// The other scenes that are open and do not play this one in their turn.
QVariantList scenesFor(const PhScene &scene) {
  QVariantList scenes;
  for (const auto &entry : PhSceneBoard::scenes()) {
    if (!entry.player || entry.id == scene.id() ||
        PhSceneBoard::plays(entry.id, scene.id()))
      continue;
    QVariantMap other;
    other["id"] = QString::fromStdString(entry.id);
    other["name"] =
        QString::fromStdString(entry.name.empty() ? entry.id : entry.name);
    other["duration"] = entry.duration;
    scenes.push_back(other);
  }
  return scenes;
}

// `variables` are the project's Variables assets, as the pickers list them.
QVariantMap candidatesOf(PhScene &scene, PhObject *owner,
                         const QVariantList &variables) {
  QVariantList audio, media, nodes, timelines, objects;
  for (PhObject *obj : scene.collectObjects()) {
    if (!obj || isEditorObject(obj))
      continue;
    QVariantMap target;
    target["id"] = QString::fromStdString(obj->id());
    target["name"] = targetName(obj);
    target["duration"] = 0.0;
    objects.push_back(target);

    QVariantMap entry;
    entry["id"] = QString::fromStdString(obj->id());
    entry["name"] = displayName(obj);
    if (dynamic_cast<PhAudioPlayerLayerComponent *>(obj) ||
        dynamic_cast<PhAudioSourceComponent3d *>(obj)) {
      entry["duration"] = playerLength(obj);
      audio.push_back(entry);
    } else if (dynamic_cast<PhMediaPlayerLayerComponent *>(obj) ||
               dynamic_cast<PhLottieLayerComponent *>(obj) ||
               dynamic_cast<PhMediaPlayerComponent3d *>(obj)) {
      entry["duration"] = playerLength(obj);
      media.push_back(entry);
    } else if (isTimeline(obj)) {
      if (canPlay(scene, owner, obj)) {
        entry["duration"] = playerLength(obj);
        timelines.push_back(entry);
      }
    } else if (dynamic_cast<PhSceneNode *>(obj)) {
      // The scene lists no root, so every node here is one a person made.
      entry["duration"] = 0.0;
      nodes.push_back(entry);
    }
  }
  auto byName = [](const QVariant &a, const QVariant &b) {
    return QString::localeAwareCompare(a.toMap()["name"].toString(),
                                       b.toMap()["name"].toString()) < 0;
  };
  std::sort(audio.begin(), audio.end(), byName);
  std::sort(media.begin(), media.end(), byName);
  std::sort(nodes.begin(), nodes.end(), byName);
  std::sort(timelines.begin(), timelines.end(), byName);
  QVariantList scenes = scenesFor(scene);
  std::sort(scenes.begin(), scenes.end(), byName);
  for (const QVariant &asset : variables) {
    QVariantMap target = asset.toMap();
    target["duration"] = 0.0;
    objects.push_back(target);
  }
  std::sort(objects.begin(), objects.end(), byName);
  QVariantMap out;
  out["audio"] = audio;
  out["media"] = media;
  out["nodes"] = nodes;
  out["timelines"] = timelines;
  out["scenes"] = scenes;
  out["objects"] = objects;
  return out;
}

// A value a graph declares, one member of a property that is an object by name
// (PhMeta::Widget "parameters"), as a key of it goes by.
struct Member {
  std::string name;
  std::string path;     // PhAnimationBinding's
  std::string typeName; // the adapter's
  PhVariant value;      // what it is now, of that type
};

std::vector<double> numbersOf(const PhVariant &value) {
  if (value.isNumeric())
    return {value.toDouble()};
  if (value.isBool())
    return {value.toBool() ? 1.0 : 0.0};
  std::vector<double> numbers;
  if (const auto list = value.getAs<std::vector<PhVariant>>())
    for (const PhVariant &number : *list)
      numbers.push_back(number.isNumeric() ? number.toDouble() : 0.0);
  return numbers;
}

std::vector<Member> membersOf(PhObject &obj, const PhPropertyInfo &property) {
  using Members = std::map<std::string, PhVariant>;
  // PhShaderGraphParameter::type, in the adapters' names.
  static const std::map<std::string, std::string> types = {
      {"float", "float"}, {"float2", "Vector2f"}, {"float3", "Vector3f"},
      {"color", "Color"}, {"bool", "bool"},       {"gradient", "Gradient"}};
  std::vector<Member> out;
  const std::string source = property.meta(PhMeta::WidgetSource);
  if (source.empty() || !propertyOf(obj, source))
    return out;
  const auto declared = obj.getProperty(source).getAs<std::vector<PhVariant>>();
  const auto set = obj.getProperty(property.name()).getAs<Members>();
  if (!declared)
    return out;
  for (const PhVariant &entry : *declared) {
    const auto fields = entry.getAs<Members>();
    if (!fields || !fields->contains("name") || !fields->contains("type"))
      continue;
    const auto type = types.find(fields->at("type").toString());
    if (type == types.end())
      continue;
    const std::string name = fields->at("name").toString();
    auto *adapter = PhAnimationAdapterRegistry::find(type->second);
    if (!adapter)
      adapter = PhAnimationAdapterRegistry::scalarFallback();
    const bool isWhole = adapter->isWhole();
    const auto read = [&](const PhVariant &value) {
      return isWhole ? adapter->numbersOf(value) : numbersOf(value);
    };
    // What is set, and the graph's own for the numbers that are not.
    std::vector<double> numbers;
    if (const auto own = fields->find("default"); own != fields->end())
      numbers = read(own->second);
    if (set && set->contains(name)) {
      std::vector<double> given = read(set->at(name));
      if (!isWhole && given.size() < numbers.size())
        given.insert(given.end(),
                     numbers.begin() +
                         static_cast<std::ptrdiff_t>(given.size()),
                     numbers.end());
      if (!given.empty())
        numbers = std::move(given);
    }
    if (!isWhole)
      numbers.resize(static_cast<size_t>(adapter->channelCount()));
    out.push_back({name, property.name() + "[" + name + "]", type->second,
                   adapter->compose(numbers)});
  }
  return out;
}

bool holdsMembers(const PhPropertyInfo &property) {
  return property.meta(PhMeta::Widget) == "parameters";
}

// A path has no row in the panel, being edited in the view, and is keyed all
// the same while the object is drawn by it.
bool isKeyedWhole(PhObject &obj, const PhPropertyInfo &property) {
  const auto *adapter = PhAnimationAdapterRegistry::find(typeNameOf(property));
  if (!adapter || !adapter->isWhole())
    return false;
  const std::string when = property.meta(PhMeta::EditorVisibleWhen);
  return when.empty() ||
         obj.getProperty(when) == property.meta(PhMeta::EditorVisibleEquals);
}

// The properties of `obj` a key can be set on, its type's own first and then
// each base's: writable, a row the panel shows, and of a type an animation
// adapter takes (a vector, a colour, a rotation, a flag) or a plain number. The
// values its graph declares are offered one by one.
QVariantList animatableOf(PhObject *obj) {
  // 32- and 64-bit integers by the names reflection gives them
  // (PhTypeTraits::integerName): int64_t is "long" on every platform.
  static const std::set<std::string> numbers = {
      "float", "double", "int", "unsigned int", "long", "unsigned long"};
  // Numbers whose bits are the value: nothing lies between two of them.
  static const std::set<std::string> masks = {"flags", "layer"};
  QVariantList out;
  std::set<std::string> seen;
  if (!obj || !obj->typeInfo())
    return out;
  if (const auto *variables = dynamic_cast<PhVariablesResource *>(obj)) {
    for (const std::string &name : variables->names()) {
      const std::string typeName = keyTypeOf(*variables, name);
      if (typeName.empty())
        continue;
      QVariantMap m;
      m["path"] = QString::fromStdString("current[" + name + "]");
      m["label"] = QString::fromStdString(name);
      m["typeName"] = QString::fromStdString(typeName);
      m["declaredBy"] = QString::fromStdString(variables->name());
      out.push_back(m);
    }
    return out;
  }
  for (const PhTypeInfo *type : obj->typeInfo()->lineage()) {
    for (const PhPropertyInfo &property : type->properties()) {
      const std::string &name = property.name();
      // A type that declares a base's property again answers for it, also when
      // its answer is that there is nothing to key.
      if (!seen.insert(name).second || masks.contains(name) ||
          property.isReadOnly() ||
          (!property.meta(PhMeta::EditorVisible) &&
           !isKeyedWhole(*obj, property)))
        continue;
      if (holdsMembers(property)) {
        for (const Member &member : membersOf(*obj, property)) {
          QVariantMap m;
          m["path"] = QString::fromStdString(member.path);
          m["label"] = QString::fromStdString(member.name);
          m["typeName"] = QString::fromStdString(member.typeName);
          m["declaredBy"] = QString::fromStdString(type->name());
          out.push_back(m);
        }
        continue;
      }
      const std::string typeName = typeNameOf(property);
      if (!PhAnimationAdapterRegistry::find(typeName) &&
          !numbers.contains(typeName))
        continue;
      QVariantMap m;
      const std::string label = property.meta(PhMeta::Label);
      m["path"] = QString::fromStdString(name);
      m["label"] = label.empty() ? phHumanizeName(QString::fromStdString(name))
                                 : QString::fromStdString(label);
      m["typeName"] = QString::fromStdString(typeName);
      m["declaredBy"] = QString::fromStdString(type->name());
      out.push_back(m);
    }
  }
  // What most keys are for comes first, as the panel's card has it.
  std::ranges::stable_sort(
      out, {},
      [order = phNodeTransformProperties(obj->typeInfo())](const QVariant &m) {
        return std::ranges::find(order,
                                 m.toMap()["path"].toString().toStdString()) -
               order.begin();
      });
  return out;
}

// What a key at `path` takes: the type it is keyed as, and the value now.
std::optional<std::pair<std::string, PhVariant>>
keyableAt(PhObject &obj, const std::string &path) {
  const PhAnimationBinding binding(path, "");
  if (const auto *variables = dynamic_cast<PhVariablesResource *>(&obj)) {
    const std::string variable(binding.key());
    const std::string typeName = keyTypeOf(*variables, variable);
    return typeName.empty()
               ? std::nullopt
               : std::optional(std::pair(typeName, variables->value(variable)));
  }
  const std::string name(binding.property());
  const PhPropertyInfo *property = propertyOf(obj, name);
  if (!property)
    return std::nullopt;
  if (binding.key().empty())
    return std::pair(typeNameOf(*property), obj.getProperty(name));
  if (holdsMembers(*property))
    for (const Member &member : membersOf(obj, *property))
      if (member.path == path)
        return std::pair(member.typeName, member.value);
  return std::nullopt;
}

// What a channel of a property is called: "x", "r", ... or "value".
QString channelName(const std::string &typeName, int channel) {
  if (auto *adapter = PhAnimationAdapterRegistry::find(typeName))
    if (channel < adapter->channelCount())
      return QString::fromUtf8(adapter->channelName(channel));
  return QStringLiteral("value");
}

// Where between 0 and `span` seconds of the timeline a clip's curve is looked
// at: all along it, and closer where a key eases into the next, which may be a
// short while of a long clip.
std::vector<double> samplesOf(const PhAnimationChannel &channel, double span,
                              double scale) {
  std::vector<double> times;
  for (int i = 0; i <= kCurveSamples; ++i)
    times.push_back(span * i / kCurveSamples);
  const auto &keys = channel.keys();
  for (size_t i = 0; i + 1 < keys.size(); ++i)
    if (keys[i].interp == PhKeyInterp::Eased ||
        keys[i].interp == PhKeyInterp::Handles)
      for (int k = 0; k <= kEaseSamples; ++k)
        times.push_back(std::lerp(keys[i].time, keys[i + 1].time,
                                  static_cast<double>(k) / kEaseSamples) /
                        scale);
  std::sort(times.begin(), times.end());
  return times;
}

// An Animation track's properties, as its rows show them: each path its clips
// key, with its keys in timeline time (one per clip and time, for the row's
// diamonds) and each channel's keys and sampled curve (for the graph view).
// `animatable` has what they are called (animatableOf).
QVariantList propertiesOf(const PhTimelineTrack &track,
                          const QVariantList &animatable) {
  struct Row {
    std::string typeName;
    QVariantList keys;
    std::map<int, QVariantList> channelKeys;
    std::map<int, QVariantList> channelSegments;
  };
  std::vector<std::string> order;
  std::map<std::string, Row> rows;

  for (size_t ci = 0; ci < track.clips.size(); ++ci) {
    const PhTimelineClip &clip = track.clips[ci];
    const double scale = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
    // How far the clip's curves are drawn: its footprint, or its keys.
    double span = clip.footprint();
    for (const auto &at : clip.animation.tracks())
      span = std::max(span, at.endTime() / scale);

    for (const auto &at : clip.animation.tracks()) {
      if (!rows.contains(at.path()))
        order.push_back(at.path());
      Row &row = rows[at.path()];
      row.typeName = at.typeName();
      // Of a whole value the curve is how far it has come along its keys.
      const bool whole = at.adapter()->isWhole();
      std::vector<double> times; // this clip's key times on the row
      for (size_t chi = 0; chi < at.channels().size(); ++chi) {
        const auto &ch = at.channels()[chi];
        for (size_t ki = 0; ki < ch.keys().size(); ++ki) {
          const PhKeyframe &k = ch.keys()[ki];
          QVariantMap km;
          km["clip"] = static_cast<int>(ci);
          km["local"] = k.time;
          km["time"] = clip.start + k.time / scale;
          km["value"] = whole ? static_cast<double>(ki) : k.value;
          km["interp"] = static_cast<int>(k.interp);
          if (k.interp == PhKeyInterp::Handles) {
            km["leave"] = QPointF(k.ease.leave.x(), k.ease.leave.y());
            km["arrive"] = QPointF(k.ease.arrive.x(), k.ease.arrive.y());
          }
          row.channelKeys[static_cast<int>(chi)].push_back(km);
          if (std::none_of(times.begin(), times.end(), [&](double t) {
                return std::abs(t - k.time) < kKeyEpsilon;
              })) {
            times.push_back(k.time);
            QVariantMap rk;
            rk["clip"] = static_cast<int>(ci);
            rk["local"] = k.time;
            rk["time"] = clip.start + k.time / scale;
            rk["interp"] = static_cast<int>(k.interp);
            rk["easing"] = static_cast<int>(k.ease.easing);
            row.keys.push_back(rk);
          }
        }
        if (span > 0.0) {
          QVariantList segment;
          for (const double t : samplesOf(ch, span, scale)) {
            const auto place =
                whole ? ch.placeAt(t * scale) : PhAnimationChannel::Place();
            QVariantMap sm;
            sm["time"] = clip.start + t;
            sm["value"] = whole
                              ? static_cast<double>(place.key) + place.progress
                              : ch.evaluate(t * scale);
            segment.push_back(sm);
          }
          row.channelSegments[static_cast<int>(chi)].push_back(segment);
        }
      }
    }
  }

  QVariantList out;
  for (const std::string &path : order) {
    const Row &row = rows[path];
    QVariantList channels;
    for (const auto &[index, keys] : row.channelKeys) {
      QVariantMap cm;
      cm["index"] = index;
      cm["name"] = channelName(row.typeName, index);
      const auto *adapter = PhAnimationAdapterRegistry::find(row.typeName);
      cm["whole"] = adapter && adapter->isWhole();
      cm["keys"] = keys;
      auto seg = row.channelSegments.find(index);
      cm["segments"] =
          seg != row.channelSegments.end() ? seg->second : QVariantList{};
      channels.push_back(cm);
    }
    QVariantMap pm;
    pm["path"] = QString::fromStdString(path);
    pm["label"] = pm["path"];
    for (const QVariant &offered : animatable)
      if (const QVariantMap m = offered.toMap(); m["path"] == pm["path"])
        pm["label"] = m["label"];
    pm["typeName"] = QString::fromStdString(row.typeName);
    pm["keys"] = row.keys;
    pm["channels"] = channels;
    out.push_back(pm);
  }
  return out;
}

// How much of what a clip plays goes by in a second of the timeline.
double playedPerSecond(PhScene &scene, const PhTimeline &tl,
                       PhTimelineTrackKind kind, const PhTimelineClip &clip) {
  const double scale = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
  if (kind != PhTimelineTrackKind::Audio && kind != PhTimelineTrackKind::Media)
    return scale;
  const PhTransport *player = phFindTransport(&scene, clip.reference);
  if (!player)
    return scale;
  // With the music, both of them.
  const double speed = player->tempo() > 0.0 && tl.tempo() > 0.0
                           ? player->rate() * tl.tempo() / player->tempo()
                           : player->speed();
  return std::max(speed, 1e-3) * scale;
}

QVariantList buildTracks(PhScene &scene, PhObject *owner,
                         const PhTimeline &tl) {
  QVariantList out;
  int trackIndex = 0;
  const auto shownClip = clipOf(owner);
  for (const auto &track : tl.tracks()) {
    const bool pointsAtObject = !candidateKey(track.kind).isEmpty();
    const QVariantList scenes = track.kind == PhTimelineTrackKind::Scene
                                    ? scenesFor(scene)
                                    : QVariantList{};
    QVariantList clips;
    int clipIndex = 0;
    for (const auto &clip : track.clips) {
      if (shownClip && clip.animation.tracks().empty())
        continue;
      QVariantMap cm;
      cm["index"] = clipIndex++;
      cm["start"] = clip.start;
      cm["duration"] = clip.footprint();
      cm["timeScale"] = clip.timeScale > 1e-9 ? clip.timeScale : 1.0;
      cm["reference"] = QString::fromStdString(clip.reference);
      if (PhTimelineEdits::hasFrom(track.kind)) {
        cm["from"] = clip.from;
        // How far its front edge can be drawn out.
        cm["room"] = clip.from / playedPerSecond(scene, tl, track.kind, clip);
      } else if (track.kind == PhTimelineTrackKind::Activation) {
        cm["room"] = clip.start;
      }
      // A clip that names an object shows that object's name, and says so
      // when the object is gone; a marker shows its own name.
      QString label;
      bool missing = false;
      if (track.kind == PhTimelineTrackKind::Scene) {
        cm["fadeIn"] = clip.fadeIn;
        cm["fadeOut"] = clip.fadeOut;
        missing = true;
        for (const QVariant &other : scenes)
          if (const QVariantMap m = other.toMap(); m["id"] == cm["reference"]) {
            label = m["name"].toString();
            missing = false;
          }
      } else if (pointsAtObject && !clip.reference.empty()) {
        PhObject *obj = scene.findObjectById(clip.reference);
        if (obj)
          label = displayName(obj);
        missing = !obj || (track.kind == PhTimelineTrackKind::Timeline &&
                           !canPlay(scene, owner, obj));
      }
      if (shownClip)
        label = QString::fromStdString(shownClip->name());
      if (label.isEmpty())
        label = clip.reference.empty() ? kindName(track.kind)
                                       : QString::fromStdString(clip.reference);
      if (track.kind == PhTimelineTrackKind::Marker) {
        cm["action"] = static_cast<int>(clip.action);
        cm["jumpTo"] = QString::fromStdString(clip.jumpTo);
        if (clip.action == PhTimelineMarkerAction::Pause) {
          label = QStringLiteral("⏸ ") + label;
        } else if (clip.action == PhTimelineMarkerAction::Jump) {
          missing = !tl.markerTime(clip.jumpTo);
          label += QStringLiteral(" → ") + cm["jumpTo"].toString();
        }
      }
      cm["label"] = label;
      cm["missing"] = missing;
      if (track.kind == PhTimelineTrackKind::Timeline)
        if (PhObject *obj = scene.findObjectById(clip.reference))
          cm["node"] = QString::fromStdString(nodeOf(obj)->id());
      clips.push_back(cm);
    }
    QVariantMap tm;
    tm["index"] = trackIndex++;
    tm["kind"] = static_cast<int>(track.kind);
    tm["kindName"] = kindName(track.kind);
    tm["name"] = QString::fromStdString(track.name);
    tm["muted"] = track.muted;
    tm["record"] = track.record;
    tm["clips"] = clips;
    tm["target"] = QString::fromStdString(track.target);
    if (track.kind == PhTimelineTrackKind::Animation) {
      PhObject *target = targetOf(scene, track.target);
      // Under its name, what it animates.
      const bool isOfClip = shownClip != nullptr;
      const bool isOutput = isOfClip && !dynamic_cast<PhAnimationHost *>(owner);
      const QString said =
          QString::fromStdString(isOfClip ? track.name : track.target);
      if (isOutput) {
        tm["name"] = displayName(owner);
        tm["note"] = QObject::tr("Outputs its values to the graph");
      } else if (target) {
        tm["note"] =
            isOfClip ? said : QStringLiteral("→ ") + targetName(target);
        if (isOfClip)
          tm["name"] = targetName(target);
      } else {
        tm["note"] = said.isEmpty()
                         ? QObject::tr("No target: drop an object here")
                         : QObject::tr("⚠ missing: %1").arg(said);
        tm["noteWarns"] = true;
        tm["targetMissing"] = !said.isEmpty();
      }
      const QVariantList animatable = animatableOf(target);
      tm["properties"] = propertiesOf(track, animatable);
      tm["animatable"] = animatable;
    }
    out.push_back(tm);
  }
  return out;
}

// What a clip's tracks can be pointed at: `node`, what is on it and under it,
// where a path reaches.
void collectReached(const PhAnimationHost &host, PhSceneNode &node,
                    QVariantList &out) {
  std::vector<PhObject *> objects{&node};
  for (PhComponent *component : node.nodeComponents())
    objects.push_back(component);
  for (PhObject *obj : objects)
    if (!isEditorObject(obj) && host.pathOf(*obj)) {
      QVariantMap entry;
      entry["id"] = QString::fromStdString(obj->id());
      entry["name"] = targetName(obj);
      entry["duration"] = 0.0;
      out.push_back(entry);
    }
  for (PhSceneNode *child : node.childNodes())
    collectReached(host, *child, out);
}

// What can be keyed on `obj`, for a menu of it: {name, id, properties}, and a
// `reason` instead of an id when no path of the host's reaches it.
QVariantMap keyableOf(const PhAnimationHost &host, PhObject *obj,
                      const QString &name) {
  QVariantMap out;
  out["name"] = name;
  if (host.pathOf(*obj)) {
    out["id"] = QString::fromStdString(obj->id());
    out["properties"] = animatableOf(obj);
  } else {
    out["reason"] = QObject::tr(
        "Another node beside it has the same name: rename one of them");
  }
  return out;
}

// That of a node, its `parts` (what is on it) and its `children`.
QVariantMap keyableTree(const PhAnimationHost &host, PhSceneNode &node) {
  QVariantMap out = keyableOf(host, &node, displayName(&node));
  if (out.contains("reason"))
    return out;
  QVariantList parts, children;
  for (PhComponent *component : node.nodeComponents())
    if (!isEditorObject(component))
      parts.push_back(keyableOf(host, component, componentName(*component)));
  for (PhSceneNode *child : node.childNodes())
    if (!isEditorObject(child))
      children.push_back(keyableTree(host, *child));
  out["parts"] = parts;
  out["children"] = children;
  return out;
}

// Puts `resource` in the place of `from` wherever `host` has it.
std::vector<PhScenePropertyEdit>
replaceClip(PhAnimationHost &host, PhObject &component,
            const std::shared_ptr<PhAnimationClipResource> &from,
            const std::shared_ptr<PhAnimationClipResource> &resource) {
  std::vector<PhScenePropertyEdit> edits;
  if (host.clip().shared() == from)
    if (auto edit = phMakeRefEdit(&component, "clip", resource->id(), resource))
      edits.push_back(std::move(*edit));
  auto clips = host.clips();
  if (std::ranges::find(clips, from) != clips.end()) {
    std::ranges::replace(clips, from, resource);
    edits.push_back({PhRef<PhObject>(&component), "clips",
                     PhVariant(std::make_shared<decltype(clips)>(clips))});
  }
  return edits;
}

// An Animation component of the kind that goes on `node`; null for a kind
// without one.
std::shared_ptr<PhComponent> makeAnimation(const PhSceneNode &node) {
  for (const char *type : {"AnimationComponent3d", "AnimationLayerComponent",
                           "AnimationComponent2d"})
    if (auto component = phMakeNodeComponent(type);
        component && node.acceptsComponent(*component))
      return component;
  return nullptr;
}

// The curve of an easing, small, for its row in a menu.
QIcon easingIcon(PhTweenEasing easing, const QPalette &palette) {
  constexpr int kSide = 20, kSharp = 2;
  QPixmap pixmap(kSide * kSharp, kSide * kSharp);
  pixmap.setDevicePixelRatio(kSharp);
  pixmap.fill(Qt::transparent);
  QPolygonF curve;
  for (int x = 1; x <= 2 * kSide - 1; ++x) {
    const double u = (x - 1) / (2.0 * kSide - 2.0);
    // Room above and below for those that go past their ends.
    curve << QPointF(x / 2.0, 15.0 - 10.0 * PhTween::ease(u, easing));
  }
  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(QPen(palette.color(QPalette::Text), 1.5));
  painter.drawPolyline(curve);
  return QIcon(pixmap);
}

} // namespace

PhTimelineModel::PhTimelineModel(QObject *parent) : QObject(parent) {
  _preview.setTimerType(Qt::PreciseTimer);
  _preview.setInterval(16);
  connect(&_preview, &QTimer::timeout, this, &PhTimelineModel::advancePreview);
}

PhTimelineModel::~PhTimelineModel() {
  if (_cs && _historyCallbackId)
    _cs->historyChanged().disconnect(_historyCallbackId);
}

void PhTimelineModel::setCommandServer(PhCommandServer *cs) {
  if (_cs && _historyCallbackId)
    _cs->historyChanged().disconnect(_historyCallbackId);
  _cs = cs;
  _historyCallbackId = 0;
  if (!_cs)
    return;
  // The callback comes from whichever thread ran the command; the snapshot is
  // read by a task on the scene's own thread, queued after the change.
  QPointer<PhTimelineModel> guard(this);
  _historyCallbackId =
      _cs->historyChanged().connect([guard](const PhHistoryChangedEvent &) {
        if (guard)
          QMetaObject::invokeMethod(
              guard,
              [guard]() {
                if (guard)
                  guard->refresh();
              },
              Qt::QueuedConnection);
      });
}

std::shared_ptr<PhSceneRuntime> PhTimelineModel::runtime() const {
  if (_sceneId.empty())
    return nullptr;
  auto &ss = PhEditor::engine().getSubsystem<PhSceneServer>();
  return ss.findRuntimeForSceneId(_sceneId);
}

void PhTimelineModel::setSelection(
    const PhSelectionModel::Selection &selection) {
  endPreview();
  _sceneId = selection.sceneId;
  _objectId = selection.activeId();
  _notice.clear();
  refresh();
}

void PhTimelineModel::publishSnapshot(Snapshot snapshot) {
  // While it plays, and where it paused: a stopped timeline's time is the last
  // scrub, and a snapshot of an earlier one would pull a playhead being
  // dragged back.
  if (snapshot.playing || _snapshot.playing)
    _playhead = snapshot.time;
  _snapshot = std::move(snapshot);
  emit changed();
  emit playheadChanged();
}

void PhTimelineModel::runAndSnapshot(
    std::function<void(PhScene &, PhObject *)> edit,
    std::function<void()> published) {
  auto rt = runtime();
  if (!rt) {
    publishSnapshot({});
    return;
  }
  QPointer<PhTimelineModel> guard(this);
  const std::string objectId = _objectId;
  rt->postTask([guard, objectId, edit = std::move(edit),
                published = std::move(published),
                variables =
                    phRefCandidates("VariablesResource")](PhScene &scene) {
    PhObject *owner = findOwner(scene, objectId);
    if (owner && edit)
      edit(scene, owner);

    Snapshot snapshot;
    snapshot.hasTarget = owner && hasShown(owner);
    PhObject *selected = scene.findObjectById(objectId);
    if (PhObject *obj = owner      ? owner
                        : selected ? nodeOf(selected)
                                   : nullptr;
        obj && !snapshot.hasTarget) {
      auto *node = dynamic_cast<PhSceneNode *>(obj);
      snapshot.name = displayName(obj);
      snapshot.canAnimate =
          owner || (node && !isEditorObject(node) && makeAnimation(*node));
    }
    if (snapshot.hasTarget) {
      snapshot.name = displayName(owner);
      auto *host = dynamic_cast<PhAnimationHost *>(owner);
      if (const auto clip = clipOf(owner)) {
        snapshot.showsClip = true;
        snapshot.clipId = QString::fromStdString(clip->id());
        snapshot.readOnly = isImported(*clip);
        const auto all =
            host ? host->playableClips() : std::vector<PhAnimationHost::Clip>{};
        for (const auto &each : all) {
          QVariantMap entry;
          entry["id"] = QString::fromStdString(each->id());
          entry["name"] = QString::fromStdString(each->name());
          snapshot.clips.push_back(entry);
        }
      }
      snapshot.targetable = isTimeline(owner) || host;
      const PhTimeline tl = timelineOf(owner);
      snapshot.tracks = buildTracks(scene, owner, tl);
      snapshot.duration = tl.effectiveDuration();
      snapshot.timelineDuration = tl.duration();
      snapshot.clipsEnd = PhTimelineEdits::clipsEnd(tl);
      if (host) {
        QVariantList objects;
        if (PhSceneNode *node = host->animatedNode())
          collectReached(*host, *node, objects);
        snapshot.candidates["objects"] = objects;
      } else if (isTimeline(owner)) {
        snapshot.candidates = candidatesOf(scene, owner, variables);
      }
      snapshot.time = timeOf(owner);
      snapshot.playing = playingOf(owner);
      snapshot.loop = loopOf(owner);
      snapshot.recording = recordingOf(owner);
      snapshot.frameRate = static_cast<int>(tl.frameRate());
      snapshot.tempo = tl.tempo();
      snapshot.beatsPerBar = tl.beatsPerBar();
      snapshot.beatUnit = tl.beatUnit();
      snapshot.firstBar = tl.firstBar();
      if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(owner)) {
        snapshot.timecodeOffset = c3->chaseOffset();
        snapshot.chasing = c3->player().chasing();
        snapshot.chaseStatus = QString::fromStdString(c3->chaseStatus());
      } else if (auto *c2 = dynamic_cast<PhTimelineLayerComponent *>(owner)) {
        snapshot.timecodeOffset = c2->chaseOffset();
        snapshot.chasing = c2->player().chasing();
        snapshot.chaseStatus = QString::fromStdString(c2->chaseStatus());
      }
    }

    if (guard)
      QMetaObject::invokeMethod(
          guard,
          [guard, snapshot, published]() {
            if (guard)
              guard->publishSnapshot(snapshot);
            if (guard && published)
              published();
          },
          Qt::QueuedConnection);
  });
  if (!rt->isThreaded())
    rt->flush();
}

void PhTimelineModel::refresh() { runAndSnapshot({}); }

void PhTimelineModel::follow() {
  auto rt = runtime();
  if (!rt)
    return;
  // Nothing plays in a scene that stands still, and to ask has it drawn again.
  if (!_snapshot.recording &&
      rt->lifecycleSnapshot().sceneState != PhScene::SceneState::Running)
    return;
  QPointer<PhTimelineModel> guard(this);
  rt->postTask([guard, objectId = _objectId, playing = _snapshot.playing,
                recording = _snapshot.recording](PhScene &scene) {
    PhObject *owner = findOwner(scene, objectId);
    if (!owner ||
        (playingOf(owner) == playing && recordingOf(owner) == recording))
      return;
    if (guard)
      QMetaObject::invokeMethod(
          guard,
          [guard]() {
            if (guard)
              guard->refresh();
          },
          Qt::QueuedConnection);
  });
  if (!rt->isThreaded())
    rt->flush();
}

QString PhTimelineModel::timecodeAt(double seconds) const {
  const auto rate = static_cast<PhFrameRate>(_snapshot.frameRate);
  const PhTimecode offset = PhTimecode::fromString(
      _snapshot.timecodeOffset.empty() ? "00:00:00:00"
                                       : _snapshot.timecodeOffset,
      rate);
  const PhTimecode start =
      offset.isValid() ? offset : PhTimecode(0, 0, 0, 0, rate);
  const PhTimecode at = PhTimecode::fromSeconds(start.toSeconds() + seconds,
                                                rate, start.dropFrame());
  return QString::fromStdString(at.toString());
}

// Route a copy-edit of what is shown through the command system: the builder
// computes the new timeline on the runtime thread, and the runtime turns the
// old->new change into an undoable command; then re-scrub so the scene reflects
// the edit and refresh the snapshot. A timeline is taken whole, by the asset
// when one plays; a clip takes back its keys and its length.
void PhTimelineModel::postTimelineEdit(
    std::function<bool(PhScene &, PhTimeline &)> edit, After after) {
  auto rt = runtime();
  if (!rt || !_cs)
    return;
  const std::string objectId = _objectId;

  rt->postPropertyEdits(
      0,
      [objectId, edit = std::move(edit)](PhScene &scene) {
        std::vector<PhScenePropertyEdit> edits;
        PhObject *owner = findOwner(scene, objectId);
        if (!owner)
          return edits;
        if (isTimeline(owner)) {
          const auto asset = timelineAssetOf(owner);
          PhObject *held = asset ? asset.get() : owner;
          const auto now = held->getProperty("timeline").getAs<PhTimeline>();
          if (!now)
            return edits;
          PhTimeline edited = *now;
          if (edit(scene, edited))
            edits.push_back({PhRef<PhObject>(held), "timeline",
                             PhVariant(std::make_shared<PhTimeline>(edited))});
          return edits;
        }

        const auto clip = clipOf(owner);
        if (!clip || isImported(*clip))
          return edits;
        const auto now = clip->clip();
        const auto *host = dynamic_cast<PhAnimationHost *>(owner);
        PhTimeline timeline = PhClipTimeline::of(*now, host);
        if (!edit(scene, timeline))
          return edits;
        const auto edited = PhClipTimeline::edited(*now, host, scene, timeline);
        if (!edited)
          return edits;
        const PhRef<PhObject> target(clip.get());
        if (edited->duration() != now->duration())
          edits.push_back({target, "duration", PhVariant(edited->duration())});
        else
          edits.push_back(
              {target, "tracks",
               PhVariant(std::make_shared<std::vector<PhAnimationTrack>>(
                   edited->tracks()))});
        return edits;
      },
      _cs, true, "Edit " + _snapshot.name.toStdString());
  if (after == After::Show)
    showEdited();
  else
    refresh();
}

void PhTimelineModel::showEdited() {
  auto rt = runtime();
  if (!rt)
    return;
  rt->postTask([objectId = _objectId, playhead = _playhead](PhScene &scene) {
    if (auto *owner = findOwner(scene, objectId))
      scrub(owner, playhead);
  });
  refresh();
}

void PhTimelineModel::setPlayhead(double time) {
  endPreview();
  _playhead = std::max(time, 0.0);
  emit playheadChanged();
  runAndSnapshot(
      [time = _playhead](PhScene &, PhObject *owner) { scrub(owner, time); });
}

void PhTimelineModel::play() {
  const auto rt = runtime();
  if (rt && _snapshot.showsClip && _snapshot.targetable &&
      rt->lifecycleSnapshot().sceneState == PhScene::SceneState::Stopped) {
    if (_snapshot.duration <= 0.0)
      return;
    if (_playhead >= _snapshot.duration)
      _playhead = 0.0;
    _previewed.start();
    _preview.start();
    emit changed();
    return;
  }
  runAndSnapshot([](PhScene &, PhObject *owner) {
    transportOf(owner, [](auto &t) { t.play(); });
  });
}

void PhTimelineModel::advancePreview() {
  const auto rt = runtime();
  if (!rt || _snapshot.duration <= 0.0 ||
      rt->lifecycleSnapshot().sceneState != PhScene::SceneState::Stopped) {
    endPreview();
    return;
  }
  if (_previewPending->exchange(true))
    return;
  _playhead += static_cast<double>(_previewed.nsecsElapsed()) * 1e-9;
  _previewed.start();
  if (_playhead >= _snapshot.duration) {
    if (_snapshot.loop) {
      _playhead = std::fmod(_playhead, _snapshot.duration);
    } else {
      _playhead = _snapshot.duration;
      endPreview();
    }
  }
  emit playheadChanged();
  rt->postTask([objectId = _objectId, time = _playhead,
                pending = _previewPending](PhScene &scene) {
    if (auto *owner = findOwner(scene, objectId))
      scrub(owner, time);
    *pending = false;
  });
}

void PhTimelineModel::endPreview() {
  if (!_preview.isActive())
    return;
  _preview.stop();
  // A task a closed scene never ran would hold the next one still.
  _previewPending = std::make_shared<std::atomic<bool>>(false);
  emit changed();
}

void PhTimelineModel::pause() {
  if (_preview.isActive()) {
    endPreview();
    return;
  }
  runAndSnapshot([](PhScene &, PhObject *owner) {
    transportOf(owner, [](auto &t) { t.pause(); });
  });
}

void PhTimelineModel::stop() {
  endPreview();
  _playhead = 0.0;
  runAndSnapshot([](PhScene &, PhObject *owner) {
    // Stopped, an Animation is back at the clip it is set to, and the panel
    // stays at the one it shows.
    const auto shown = clipOf(owner);
    transportOf(owner, [](auto &t) { t.stop(); });
    if (auto *host = dynamic_cast<PhAnimationHost *>(owner))
      host->show(shown);
    scrub(owner, 0.0);
  });
}

void PhTimelineModel::setRecording(bool recording) {
  runAndSnapshot([recording](PhScene &, PhObject *owner) {
    if (auto *c3 = dynamic_cast<PhTimelineComponent3d *>(owner))
      c3->setRecording(recording);
    else if (auto *c2 = dynamic_cast<PhTimelineLayerComponent *>(owner))
      c2->setRecording(recording);
  });
}

void PhTimelineModel::addTrack(PhTimelineTrackKind kind, const QString &name) {
  const std::string n = name.toStdString();
  postTimelineEdit([kind, n](PhScene &, PhTimeline &tl) {
    tl.addTrack(kind, n);
    return true;
  });
}

void PhTimelineModel::setTrackMuted(int track, bool muted) {
  postTimelineEdit([track, muted](PhScene &, PhTimeline &tl) {
    auto tracks = tl.tracks();
    if (track < 0 || track >= static_cast<int>(tracks.size()) ||
        tracks[static_cast<size_t>(track)].muted == muted)
      return false;
    tracks[static_cast<size_t>(track)].muted = muted;
    tl.setTracks(std::move(tracks));
    return true;
  });
}

void PhTimelineModel::setTrackRecord(int track, bool record) {
  postTimelineEdit([track, record](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::setTrackRecord(tl, track, record);
  });
}

void PhTimelineModel::renameTrack(int track, const QString &name) {
  const std::string n = name.trimmed().toStdString();
  postTimelineEdit([track, n](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::renameTrack(tl, track, n);
  });
}

void PhTimelineModel::deleteTrack(int track) {
  postTimelineEdit([track](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::deleteTrack(tl, track);
  });
}

void PhTimelineModel::moveTrack(int track, int to) {
  postTimelineEdit([track, to](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::moveTrack(tl, track, to);
  });
}

void PhTimelineModel::addClip(int track, double start, double duration,
                              const QString &reference) {
  const std::string ref = reference.toStdString();
  postTimelineEdit(
      [track, start, duration, ref](PhScene &scene, PhTimeline &tl) {
        auto tracks = tl.tracks();
        if (track < 0 || track >= static_cast<int>(tracks.size()))
          return false;
        auto &target = tracks[static_cast<size_t>(track)];
        PhTimelineClip clip;
        clip.start = std::max(start, 0.0);
        clip.duration = duration;
        clip.reference = ref;
        if (clip.duration <= 0.0) {
          // Unsized: as long as the player it starts plays, read on the scene's
          // own thread where the player lives.
          clip.duration = 0.0;
          if (target.kind == PhTimelineTrackKind::Audio ||
              target.kind == PhTimelineTrackKind::Media ||
              target.kind == PhTimelineTrackKind::Timeline) {
            if (PhObject *obj = scene.findObjectById(ref))
              clip.duration = playerLength(obj);
            // One with nothing in it yet is as good as an empty clip.
            if (clip.duration <= 0.0 &&
                target.kind == PhTimelineTrackKind::Timeline)
              clip.duration = kDefaultActivationLength;
          } else if (target.kind == PhTimelineTrackKind::Scene) {
            clip.duration = kDefaultActivationLength;
            for (const auto &entry : PhSceneBoard::scenes())
              if (entry.id == ref && entry.duration > 0.0)
                clip.duration = entry.duration;
          } else if (target.kind == PhTimelineTrackKind::Activation ||
                     target.kind == PhTimelineTrackKind::Music ||
                     target.kind == PhTimelineTrackKind::Animation) {
            clip.duration = kDefaultActivationLength;
          }
        }
        target.clips.push_back(std::move(clip));
        tl.setTracks(std::move(tracks));
        return true;
      });
}

void PhTimelineModel::setClip(int track, int clip, double start,
                              double duration, const QString &reference) {
  const std::string ref = reference.toStdString();
  postTimelineEdit(
      [track, clip, start, duration, ref](PhScene &, PhTimeline &tl) {
        return PhTimelineEdits::setClip(tl, track, clip, start, duration, ref);
      });
}

void PhTimelineModel::setClipSpeed(int track, int clip, double speed) {
  postTimelineEdit([track, clip, speed](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::setClipSpeed(tl, track, clip, speed);
  });
}

void PhTimelineModel::setClipFades(int track, int clip, double fadeIn,
                                   double fadeOut) {
  postTimelineEdit([=](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::setClipFades(tl, track, clip, fadeIn, fadeOut);
  });
}

void PhTimelineModel::openTimelineOf(int track, int clip) {
  const QString node =
      trackAt(track)["clips"].toList().value(clip).toMap()["node"].toString();
  if (!node.isEmpty())
    emit nodeRequested(node, QString::fromStdString(_sceneId));
}

void PhTimelineModel::setMarkerAction(int track, int clip, int action,
                                      const QString &jumpTo) {
  const auto wanted = static_cast<PhTimelineMarkerAction>(action);
  const std::string target = jumpTo.toStdString();
  postTimelineEdit([track, clip, wanted, target](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::setMarkerAction(tl, track, clip, wanted, target);
  });
}

void PhTimelineModel::moveClip(int track, int clip, double newStart) {
  postTimelineEdit([track, clip, newStart](PhScene &, PhTimeline &tl) {
    auto tracks = tl.tracks();
    if (track < 0 || track >= static_cast<int>(tracks.size()))
      return false;
    auto &clips = tracks[static_cast<size_t>(track)].clips;
    if (clip < 0 || clip >= static_cast<int>(clips.size()))
      return false;
    clips[static_cast<size_t>(clip)].start = newStart < 0.0 ? 0.0 : newStart;
    tl.setTracks(std::move(tracks));
    return true;
  });
}

void PhTimelineModel::trimClip(int track, int clip, double newStart) {
  postTimelineEdit([track, clip, newStart](PhScene &scene, PhTimeline &tl) {
    if (track < 0 || track >= static_cast<int>(tl.tracks().size()))
      return false;
    const PhTimelineTrack &t = tl.tracks()[static_cast<size_t>(track)];
    if (clip < 0 || clip >= static_cast<int>(t.clips.size()))
      return false;
    const double perSecond =
        playedPerSecond(scene, tl, t.kind, t.clips[static_cast<size_t>(clip)]);
    return PhTimelineEdits::trimClip(tl, track, clip, newStart, perSecond);
  });
}

void PhTimelineModel::setClipFrom(int track, int clip, double from) {
  postTimelineEdit([track, clip, from](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::setClipFrom(tl, track, clip, from);
  });
}

void PhTimelineModel::duplicateClip(int track, int clip) {
  postTimelineEdit([track, clip](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::duplicateClip(tl, track, clip);
  });
}

void PhTimelineModel::packClip(int track, int clip) {
  postTimelineEdit([track, clip](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::packClip(tl, track, clip);
  });
}

void PhTimelineModel::deleteClip(int track, int clip) {
  postTimelineEdit([track, clip](PhScene &, PhTimeline &tl) {
    auto tracks = tl.tracks();
    if (track < 0 || track >= static_cast<int>(tracks.size()))
      return false;
    auto &clips = tracks[static_cast<size_t>(track)].clips;
    if (clip < 0 || clip >= static_cast<int>(clips.size()))
      return false;
    clips.erase(clips.begin() + clip);
    tl.setTracks(std::move(tracks));
    return true;
  });
}

void PhTimelineModel::setTimelineDuration(double duration) {
  duration = std::max(duration, 0.0);
  postTimelineEdit([duration](PhScene &, PhTimeline &tl) {
    if (tl.duration() == duration)
      return false;
    tl.setDuration(duration);
    return true;
  });
}

void PhTimelineModel::setBeats(double tempo, int beatsPerBar, int beatUnit,
                               double firstBar) {
  postTimelineEdit([=](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::setBeats(tl, tempo, beatsPerBar, beatUnit,
                                     firstBar);
  });
}

void PhTimelineModel::takeBeatsFromClock() {
  auto *audio = PhEditor::engine().findSubsystem<PhAudioServer>();
  if (!audio)
    return;
  const PhMusicalClock &clock = audio->music();
  postTimelineEdit([tempo = clock.tempo(), beats = clock.beatsPerBar(),
                    unit = clock.beatUnit()](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::setBeats(tl, tempo, beats, unit, tl.firstBar());
  });
}

void PhTimelineModel::fitDurationToClips() {
  postTimelineEdit([](PhScene &, PhTimeline &tl) {
    const double end = PhTimelineEdits::clipsEnd(tl);
    if (end <= 0.0 || tl.duration() == end)
      return false;
    tl.setDuration(end);
    return true;
  });
}

// ── Animation tracks ────────────────────────────────────────────────────────

void PhTimelineModel::setTrackTarget(int track, const QString &objectId) {
  const std::string id = objectId.toStdString();
  postTimelineEdit([track, id](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::setTrackTarget(tl, track, id);
  });
}

void PhTimelineModel::addKey(int track, const QString &path) {
  const std::string p = path.toStdString();
  const double time = _playhead;
  // Of several that were changed, the others are still to be keyed.
  postTimelineEdit(
      [track, p, time](PhScene &scene, PhTimeline &tl) {
        // The value to key is the target's, as it is now -- read here, on the
        // scene's thread, where the object lives.
        if (track < 0 || track >= static_cast<int>(tl.tracks().size()))
          return false;
        PhObject *obj =
            targetOf(scene, tl.tracks()[static_cast<size_t>(track)].target);
        const auto keyable = obj ? keyableAt(*obj, p) : std::nullopt;
        return keyable &&
               PhTimelineEdits::addKey(tl, track, time, p, keyable->first,
                                       keyable->second);
      },
      After::Keep);
  emit trackExpandRequested(track);
}

void PhTimelineModel::moveKeys(int track, int clip, const QString &path,
                               double from, double to) {
  const std::string p = path.toStdString();
  postTimelineEdit([track, clip, p, from, to](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::moveKeys(tl, track, clip, p, from, to);
  });
}

void PhTimelineModel::deleteKeys(int track, int clip, const QString &path,
                                 double time) {
  const std::string p = path.toStdString();
  postTimelineEdit([track, clip, p, time](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::deleteKeys(tl, track, clip, p, time);
  });
}

void PhTimelineModel::moveChannelKey(int track, int clip, const QString &path,
                                     int channel, double from, double to,
                                     double value) {
  const std::string p = path.toStdString();
  postTimelineEdit(
      [track, clip, p, channel, from, to, value](PhScene &, PhTimeline &tl) {
        return PhTimelineEdits::moveChannelKey(tl, track, clip, p, channel,
                                               from, to, value);
      });
}

void PhTimelineModel::setKeyHandles(int track, int clip, const QString &path,
                                    int channel, double time, QPointF leave,
                                    QPointF arrive) {
  const std::string p = path.toStdString();
  const auto handle = [](QPointF at) {
    return PhVector2f(static_cast<float>(at.x()), static_cast<float>(at.y()));
  };
  postTimelineEdit([track, clip, p, channel, time, leave = handle(leave),
                    arrive = handle(arrive)](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::setKeyHandles(tl, track, clip, p, channel, time,
                                          leave, arrive);
  });
}

void PhTimelineModel::removeProperty(int track, const QString &path) {
  const std::string p = path.toStdString();
  postTimelineEdit([track, p](PhScene &, PhTimeline &tl) {
    return PhTimelineEdits::removeProperty(tl, track, p);
  });
}

void PhTimelineModel::setLoop(bool loop) {
  auto rt = runtime();
  if (!rt || !_cs)
    return;
  const std::string objectId = _objectId;
  rt->postPropertyEdit(
      0,
      [objectId, loop](PhScene &scene) -> std::optional<PhScenePropertyEdit> {
        PhObject *owner = findOwner(scene, objectId);
        if (!owner || loopOf(owner) == loop)
          return std::nullopt;
        const auto clip = clipOf(owner);
        if (clip && isImported(*clip))
          return std::nullopt;
        return PhScenePropertyEdit{
            PhRef<PhObject>(clip ? static_cast<PhObject *>(clip.get()) : owner),
            "loop", PhVariant(loop)};
      },
      _cs);
  refresh();
}

// ── Clips ───────────────────────────────────────────────────────────────────

void PhTimelineModel::chooseClip(const QString &id) {
  runAndSnapshot(
      [id = id.toStdString(), time = _playhead](PhScene &, PhObject *owner) {
        auto *host = dynamic_cast<PhAnimationHost *>(owner);
        if (!host)
          return;
        for (const auto &clip : host->playableClips())
          if (clip->id() == id) {
            if (host->playing()) {
              host->playClip(id);
            } else {
              host->show(clip);
              scrub(owner, time);
            }
            return;
          }
      });
}

void PhTimelineModel::newClip() {
  const QString path =
      phCreateAskedAsset(QStringLiteral("AnimationClipResource"),
                         tr("%1 Animation").arg(_snapshot.name));
  if (path.isEmpty())
    return;
  if (const auto clip = std::dynamic_pointer_cast<PhAnimationClipResource>(
          phResolveAssetResource(path)))
    useClip(clip);
  phOpenMadeAsset(path);
}

void PhTimelineModel::useClip(
    const std::shared_ptr<PhAnimationClipResource> &clip) {
  auto rt = runtime();
  if (!rt || !_cs)
    return;
  rt->postTask([objectId = _objectId, clip, cs = _cs](PhScene &scene) {
    PhObject *owner = findOwner(scene, objectId);
    const auto set = [&](PhScenePropertyEdit edit) {
      if (const auto *node = dynamic_cast<PhNode *>(owner);
          node && node->isPropertyLocked(edit.name))
        return;
      PhPropertyEditSession session;
      session.apply(cs, edit.target.get(), std::move(edit.name),
                    std::move(edit.value));
    };
    if (auto *host = dynamic_cast<PhAnimationHost *>(owner)) {
      if (!host->clip().get()) {
        if (auto edit = phMakeRefEdit(owner, "clip", clip->id(), clip))
          set(std::move(*edit));
      } else {
        auto clips = host->clips();
        clips.push_back(clip);
        set({PhRef<PhObject>(owner), "clips",
             PhVariant(std::make_shared<decltype(clips)>(clips))});
      }
      host->show(clip);
      return;
    }
    if (owner && playsClips(owner)) {
      if (auto edit = phMakeRefEdit(owner, "clip", clip->id(), clip))
        set(std::move(*edit));
      return;
    }
    PhObject *selected = scene.findObjectById(objectId);
    auto *node =
        selected ? dynamic_cast<PhSceneNode *>(nodeOf(selected)) : nullptr;
    auto component = node ? makeAnimation(*node) : nullptr;
    if (!component || node->isLockedInHierarchy())
      return;
    // Set before it is added, so that the one step to undo is both.
    dynamic_cast<PhAnimationHost &>(*component).setClip(clip);
    cs->execute(std::make_unique<PhAddComponentCommand>(node, component));
  });
  refresh();
}

void PhTimelineModel::editCopy() {
  auto rt = runtime();
  if (!rt || !_cs || !_snapshot.readOnly)
    return;
  std::shared_ptr<PhAnimationClipResource> source;
  rt->runTaskSync(
      [&](PhScene &scene) { source = clipOf(findOwner(scene, _objectId)); });
  if (!source)
    return;
  const QString path =
      phCreateAskedAsset(QStringLiteral("AnimationClipResource"),
                         QString::fromStdString(source->name()));
  if (path.isEmpty())
    return;
  if (const auto copy = std::dynamic_pointer_cast<PhAnimationClipResource>(
          phResolveAssetResource(path)))
    replaceWithCopy(copy);
  phOpenMadeAsset(path);
}

void PhTimelineModel::replaceWithCopy(
    const std::shared_ptr<PhAnimationClipResource> &copy) {
  auto rt = runtime();
  if (!rt || !_cs)
    return;
  rt->postTask([objectId = _objectId, copy, cs = _cs](PhScene &scene) {
    PhObject *owner = findOwner(scene, objectId);
    const auto source = clipOf(owner);
    if (!source || source == copy)
      return;
    copy->setClip(*source->clip());
    std::vector<PhScenePropertyEdit> edits;
    auto *host = dynamic_cast<PhAnimationHost *>(owner);
    if (host)
      edits = replaceClip(*host, *owner, source, copy);
    else if (auto edit = phMakeRefEdit(owner, "clip", copy->id(), copy))
      edits.push_back(std::move(*edit));
    std::erase_if(edits, [](const PhScenePropertyEdit &edit) {
      const auto *node = dynamic_cast<PhNode *>(edit.target.get());
      return node && node->isPropertyLocked(edit.name);
    });
    if (edits.empty())
      return;
    {
      PhCommandGroupScope group(cs, edits.size(), "Edit a Copy");
      for (PhScenePropertyEdit &edit : edits) {
        PhPropertyEditSession session;
        session.apply(cs, edit.target.get(), std::move(edit.name),
                      std::move(edit.value));
      }
    }
    if (host)
      host->show(copy);
  });
  refresh();
}

void PhTimelineModel::showAsset(const std::shared_ptr<PhResource> &asset) {
  if (!asset)
    return;
  auto &scenes = PhEditor::engine().getSubsystem<PhSceneServer>();
  const auto plays = [&](PhObject *obj) {
    if (auto *host = dynamic_cast<PhAnimationHost *>(obj))
      return std::ranges::any_of(host->playableClips(), [&](const auto &clip) {
        return clip == asset;
      });
    return obj && (timelineAssetOf(obj) == asset || clipOf(obj) == asset);
  };
  const auto show = [&](PhObject *obj) {
    if (auto *host = dynamic_cast<PhAnimationHost *>(obj);
        host && host->current() != asset && !host->playing())
      host->show(std::dynamic_pointer_cast<PhAnimationClipResource>(asset));
  };

  // What is shown already, or else the first that plays it: of this scene, and
  // then of the others.
  if (auto rt = runtime()) {
    bool isShown = false;
    rt->runTaskSync([&](PhScene &scene) {
      PhObject *owner = findOwner(scene, _objectId);
      if ((isShown = plays(owner)))
        show(owner);
    });
    if (isShown) {
      _notice.clear();
      refresh();
      return;
    }
  }
  std::vector<std::string> ids{_sceneId};
  for (const auto &info : scenes.sceneInfos())
    if (info.id != _sceneId)
      ids.push_back(info.id);
  for (const std::string &sceneId : ids) {
    auto rt = sceneId.empty() ? nullptr : scenes.findRuntimeForSceneId(sceneId);
    if (!rt)
      continue;
    std::string ownerId, nodeId;
    rt->runTaskSync([&](PhScene &scene) {
      for (PhObject *obj : scene.collectObjects())
        if (dynamic_cast<PhComponent *>(obj) && !isEditorObject(obj) &&
            plays(obj)) {
          show(obj);
          ownerId = obj->id();
          nodeId = nodeOf(obj)->id();
          return;
        }
    });
    if (ownerId.empty())
      continue;
    emit nodeRequested(QString::fromStdString(nodeId),
                       QString::fromStdString(sceneId));
    // The one that plays it, where its node has another besides.
    _sceneId = sceneId;
    _objectId = ownerId;
    _notice.clear();
    refresh();
    return;
  }
  const bool isClip =
      std::dynamic_pointer_cast<PhAnimationClipResource>(asset) != nullptr;
  _sceneId.clear();
  _objectId.clear();
  _notice = (isClip ? tr("Nothing in the open scenes plays “%1”.\nTo edit it, "
                         "put it on a node's Animation component.")
                    : tr("Nothing in the open scenes plays “%1”.\nTo edit it, "
                         "put it on a node's Timeline component."))
                .arg(QString::fromStdString(asset->name()));
  publishSnapshot({});
}

QString PhTimelineModel::emptyText() const {
  if (!_notice.isEmpty())
    return _notice;
  return _snapshot.canAnimate
             ? tr("“%1” has no animation yet.").arg(_snapshot.name)
             : tr("Select something to animate, or a Timeline.");
}

void PhTimelineModel::showAddPropertyMenu() {
  auto rt = runtime();
  if (!rt)
    return;
  QVariantMap tree;
  rt->runTaskSync([&](PhScene &scene) {
    if (auto *host =
            dynamic_cast<PhAnimationHost *>(findOwner(scene, _objectId)))
      if (PhSceneNode *node = host->animatedNode())
        tree = keyableTree(*host, *node);
  });
  if (tree.isEmpty())
    return;
  auto *menu = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->setToolTipsVisible(true);
  addKeyables(*menu, tree);
  menu->popup(QCursor::pos());
}

void PhTimelineModel::addKeyables(QMenu &menu, const QVariantMap &entry) {
  const QString id = entry["id"].toString();
  QStringList keyed;
  for (const QVariant &track : std::as_const(_snapshot.tracks))
    if (const QVariantMap t = track.toMap(); t["target"].toString() == id)
      for (const QVariant &p : t["properties"].toList())
        keyed << p.toMap()["path"].toString();
  addPropertyActions(menu, entry["properties"].toList(), keyed,
                     [this, id](const QString &path) { keyObject(id, path); });
  for (const char *below : {"parts", "children"}) {
    bool isFirst = true;
    for (const QVariant &each : entry[below].toList()) {
      const QVariantMap m = each.toMap();
      const QString reason = m["reason"].toString();
      if (reason.isEmpty() && m["properties"].toList().isEmpty() &&
          m["children"].toList().isEmpty())
        continue;
      if (std::exchange(isFirst, false) && !menu.isEmpty())
        menu.addSeparator();
      if (!reason.isEmpty()) {
        QAction *action = menu.addAction(m["name"].toString());
        action->setEnabled(false);
        action->setToolTip(reason);
        continue;
      }
      QMenu *sub = menu.addMenu(m["name"].toString());
      sub->setToolTipsVisible(true);
      addKeyables(*sub, m);
    }
  }
}

void PhTimelineModel::addPropertyActions(
    QMenu &menu, const QVariantList &properties, const QStringList &keyed,
    const std::function<void(const QString &)> &add) {
  QString declaredBy;
  for (const QVariant &p : properties) {
    const QVariantMap m = p.toMap();
    const QString path = m["path"].toString();
    if (const QString by = m["declaredBy"].toString(); by != declaredBy) {
      if (!declaredBy.isEmpty())
        menu.addSeparator();
      declaredBy = by;
    }
    menu.addAction(m["label"].toString(), this, [add, path] { add(path); })
        ->setEnabled(!keyed.contains(path));
  }
}

void PhTimelineModel::keyObject(const QString &objectId, const QString &path) {
  int row = static_cast<int>(_snapshot.tracks.size());
  for (int i = 0; i < _snapshot.tracks.size(); ++i)
    if (trackAt(i)["target"].toString() == objectId)
      row = i;
  postTimelineEdit(
      [ownerId = _objectId, id = objectId.toStdString(), p = path.toStdString(),
       time = _playhead](PhScene &scene, PhTimeline &tl) {
        auto *host = dynamic_cast<PhAnimationHost *>(findOwner(scene, ownerId));
        PhObject *obj = scene.findObjectById(id);
        if (!host || !obj)
          return false;
        const auto keyable = keyableAt(*obj, p);
        const int track = PhClipTimeline::objectTrack(tl, *host, *obj);
        return keyable && track >= 0 &&
               PhTimelineEdits::addKey(tl, track, time, p, keyable->first,
                                       keyable->second);
      },
      After::Keep);
  emit trackExpandRequested(row);
}

// ── Context menus ───────────────────────────────────────────────────────────

QVariantMap PhTimelineModel::trackAt(int track) const {
  if (track < 0 || track >= _snapshot.tracks.size())
    return {};
  return _snapshot.tracks[track].toMap();
}

QVariantList PhTimelineModel::candidatesFor(int kind) const {
  const QString key = candidateKey(static_cast<PhTimelineTrackKind>(kind));
  return key.isEmpty() ? QVariantList{} : _snapshot.candidates[key].toList();
}

void PhTimelineModel::addClipActions(QMenu &menu, int track, double time) {
  const QVariantMap t = trackAt(track);
  if (t.isEmpty())
    return;
  const auto kind = static_cast<PhTimelineTrackKind>(t["kind"].toInt());
  // The clip the action makes is appended, so it lands at the track's count.
  const int made = t["clips"].toList().size();

  if (kind == PhTimelineTrackKind::Marker) {
    const QString name = tr("Marker %1").arg(made + 1);
    menu.addAction(tr("Add Marker Here"), this,
                   [this, track, time, name, made] {
                     addClip(track, time, 0.0, name);
                     emit clipSelectionRequested(track, made);
                   });
    menu.addAction(tr("Add Marker with Length Here"), this,
                   [this, track, time, name, made] {
                     addClip(track, time, kDefaultActivationLength, name);
                     emit clipSelectionRequested(track, made);
                   });
    return;
  }
  if (kind == PhTimelineTrackKind::Animation) {
    // Keys are added on the track's property rows; an empty clip is where
    // they go when they should start somewhere other than the first key.
    menu.addAction(tr("Add Empty Clip Here"), this, [this, track, time, made] {
      addClip(track, time, 0.0, QString());
      emit clipSelectionRequested(track, made);
    });
    return;
  }

  if (kind == PhTimelineTrackKind::Music) {
    // It names nothing: there is one clock, and what plays by it is in graphs.
    menu.addAction(tr("Start Music Here"), this, [this, track, time, made] {
      addClip(track, time, 0.0, QString());
      emit clipSelectionRequested(track, made);
    });
    return;
  }

  const QVariantList candidates = candidatesFor(static_cast<int>(kind));
  if (candidates.isEmpty()) {
    menu.addAction(kind == PhTimelineTrackKind::Activation
                       ? tr("No nodes in this scene")
                   : kind == PhTimelineTrackKind::Timeline
                       ? tr("No other timelines in this scene to play")
                   : kind == PhTimelineTrackKind::Scene
                       ? tr("No other scenes are open")
                       : tr("No %1 players in this scene")
                             .arg(kindName(kind).toLower()))
        ->setEnabled(false);
    return;
  }
  QMenu *add = menu.addMenu(tr("Add Clip Here"));
  for (const QVariant &c : candidates) {
    const QVariantMap m = c.toMap();
    const QString id = m["id"].toString();
    const double length = m["duration"].toDouble();
    const QString text =
        length > 0.0
            ? tr("%1  (%2 s)").arg(m["name"].toString()).arg(length, 0, 'f', 2)
            : m["name"].toString();
    add->addAction(text, this, [this, track, time, id, made] {
      addClip(track, time, 0.0, id);
      emit clipSelectionRequested(track, made);
    });
  }
}

void PhTimelineModel::showClipMenu(int track, int clip) {
  const QVariantList clips = trackAt(track)["clips"].toList();
  if (clip < 0 || clip >= clips.size())
    return;
  const QVariantMap c = clips[clip].toMap();
  const double start = c["start"].toDouble();
  const int made = clips.size();

  // Non-blocking, as the other panels' menus: an edit refreshes the snapshot
  // and rebuilds the delegate whose click opened the menu.
  auto *menu = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->addAction(tr("Move Playhead to Start"), this,
                  [this, start] { setPlayhead(start); });
  if (!c["node"].toString().isEmpty())
    menu->addAction(tr("Open Timeline"), this,
                    [this, track, clip] { openTimelineOf(track, clip); });
  // What is shown of a clip is not arranged: there is nothing more to do.
  if (_snapshot.showsClip) {
    menu->popup(QCursor::pos());
    return;
  }
  menu->addSeparator();
  menu->addAction(tr("Duplicate"), this, [this, track, clip, made] {
    duplicateClip(track, clip);
    emit clipSelectionRequested(track, made);
  });
  menu->addAction(tr("Close Gap Before"), this,
                  [this, track, clip] { packClip(track, clip); });
  menu->addSeparator();
  QAction *del = menu->addAction(tr("Delete"), this, [this, track, clip] {
    deleteClip(track, clip);
    emit clipSelectionRequested(-1, -1);
  });
  del->setShortcut(QKeySequence::Delete);
  menu->popup(QCursor::pos());
}

void PhTimelineModel::showLaneMenu(int track, double time) {
  if (trackAt(track).isEmpty())
    return;
  auto *menu = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  if (!_snapshot.showsClip) {
    addClipActions(*menu, track, std::max(time, 0.0));
    menu->addSeparator();
  }
  menu->addAction(tr("Move Playhead Here"), this,
                  [this, time] { setPlayhead(time); });
  menu->popup(QCursor::pos());
}

void PhTimelineModel::showAddTrackMenu() {
  auto *menu = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  const auto offer = [this, menu](const QString &text, PhTimelineTrackKind kind,
                                  const QString &name) {
    menu->addAction(text, this, [this, kind, name] { addTrack(kind, name); });
  };
  using enum PhTimelineTrackKind;
  offer(tr("Animation"), Animation, "Animation");
  offer(tr("Audio"), Audio, "Audio");
  offer(tr("Media"), Media, "Media");
  offer(tr("Activation"), Activation, "Activation");
  offer(tr("Marker"), Marker, "Marker");
  offer(tr("Music"), Music, "Music");
  offer(tr("Timeline"), Timeline, "Timelines");
  offer(tr("Scene"), Scene, "Scenes");
  menu->popup(QCursor::pos());
}

// Of the target as it is when asked: what can be keyed on it changes without an
// edit here, as when its graph has compiled.
void PhTimelineModel::showTrackMenu(int track) {
  runAndSnapshot({}, [this, track] { openTrackMenu(track); });
}

void PhTimelineModel::openTrackMenu(int track) {
  const QVariantMap t = trackAt(track);
  if (t.isEmpty())
    return;
  const bool muted = t["muted"].toBool();
  const int count = _snapshot.tracks.size();

  auto *menu = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  if (static_cast<PhTimelineTrackKind>(t["kind"].toInt()) ==
      PhTimelineTrackKind::Animation) {
    // What the track animates, and which of its properties.
    const QString current = t["target"].toString();
    if (_snapshot.targetable) {
      QMenu *targets = menu->addMenu(tr("Target"));
      const QVariantList objects = _snapshot.candidates["objects"].toList();
      if (objects.isEmpty())
        targets->addAction(tr("No objects in this scene"))->setEnabled(false);
      for (const QVariant &o : objects) {
        const QVariantMap m = o.toMap();
        const QString id = m["id"].toString();
        QAction *a =
            targets->addAction(m["name"].toString(), this, [this, track, id] {
              setTrackTarget(track, id);
            });
        a->setCheckable(true);
        a->setChecked(id == current);
      }
    }

    QMenu *add = menu->addMenu(tr("Add Property"));
    const QVariantList animatable = t["animatable"].toList();
    QStringList keyed;
    for (const QVariant &p : t["properties"].toList())
      keyed << p.toMap()["path"].toString();
    if (current.isEmpty())
      add->addAction(_snapshot.targetable
                         ? tr("There is nothing here to animate: set a target "
                              "first")
                         : tr("This clip animates no object: its keys are "
                              "edited here, its values read in the graph"))
          ->setEnabled(false);
    else if (animatable.isEmpty())
      add->addAction(tr("Nothing on the target can be animated"))
          ->setEnabled(false);
    addPropertyActions(
        *add, animatable, keyed,
        [this, track](const QString &path) { addKey(track, path); });
    menu->addSeparator();
  }
  // A clip's track is an object it moves: not renamed, moved or deleted here.
  if (_snapshot.showsClip) {
    menu->popup(QCursor::pos());
    return;
  }
  addClipActions(*menu, track, _playhead);
  menu->addSeparator();
  menu->addAction(tr("Rename"), this,
                  [this, track] { emit trackRenameRequested(track); });
  menu->addAction(muted ? tr("Unmute") : tr("Mute"), this,
                  [this, track, muted] { setTrackMuted(track, !muted); });
  menu->addAction(tr("Move Up"), this,
                  [this, track] { moveTrack(track, track - 1); })
      ->setEnabled(track > 0);
  menu->addAction(tr("Move Down"), this,
                  [this, track] { moveTrack(track, track + 1); })
      ->setEnabled(track + 1 < count);
  menu->addSeparator();
  menu->addAction(tr("Delete Track"), this, [this, track] {
    deleteTrack(track);
    emit clipSelectionRequested(-1, -1);
  });
  menu->popup(QCursor::pos());
}

void PhTimelineModel::showPropertyMenu(int track, const QString &path) {
  const QVariantMap t = trackAt(track);
  if (t.isEmpty())
    return;
  const bool hasTarget = !t["target"].toString().isEmpty();
  auto *menu = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->addAction(tr("Add Key at Playhead"), this,
                  [this, track, path] { addKey(track, path); })
      ->setEnabled(hasTarget);
  menu->addSeparator();
  menu->addAction(tr("Remove Property"), this,
                  [this, track, path] { removeProperty(track, path); });
  menu->popup(QCursor::pos());
}

void PhTimelineModel::showKeyMenu(int track, int clip, const QString &path,
                                  double time) {
  const QVariantList clips = trackAt(track)["clips"].toList();
  if (clip < 0 || clip >= clips.size())
    return;
  const QVariantMap c = clips[clip].toMap();
  const double at = c["start"].toDouble() + time / c["timeScale"].toDouble();
  const std::string p = path.toStdString();

  auto *menu = new QMenu(qobject_cast<QWidget *>(QObject::parent()));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->addAction(tr("Move Playhead to Key"), this,
                  [this, at] { setPlayhead(at); });
  menu->addSeparator();
  // What it does now.
  int interpNow = -1, easingNow = -1;
  for (const QVariant &property : trackAt(track)["properties"].toList())
    if (const QVariantMap row = property.toMap(); row["path"] == path)
      for (const QVariant &each : row["keys"].toList())
        if (const QVariantMap key = each.toMap();
            key["clip"] == clip &&
            std::abs(key["local"].toDouble() - time) < kKeyEpsilon) {
          interpNow = key["interp"].toInt();
          easingNow = key["easing"].toInt();
        }
  const auto add = [&](QMenu *to, const QString &name, PhKeyInterp interp,
                       std::optional<PhKeyEase> ease = {}) {
    QAction *action =
        to->addAction(name, this, [this, track, clip, p, time, interp, ease] {
          postTimelineEdit([=](PhScene &, PhTimeline &tl) {
            return PhTimelineEdits::setKeyInterp(tl, track, clip, p, time,
                                                 interp, ease);
          });
        });
    action->setCheckable(true);
    action->setChecked(interpNow == static_cast<int>(interp) &&
                       (interp != PhKeyInterp::Eased ||
                        easingNow == static_cast<int>(ease->easing)));
    return action;
  };
  // Hold, straight, or smooth into the next key.
  add(menu, tr("Smooth"), PhKeyInterp::Auto);
  add(menu, tr("Linear"), PhKeyInterp::Linear);
  add(menu, tr("Hold"), PhKeyInterp::Constant);
  // Off this one slowly, onto the next, or both, each by a number of functions.
  using enum PhTweenEasing;
  static constexpr struct {
    const char *name;
    PhTweenEasing in, out, inOut;
  } kFamilies[] = {
      {QT_TR_NOOP("Sine"), EaseInSine, EaseOutSine, EaseInOutSine},
      {QT_TR_NOOP("Quad"), EaseInQuad, EaseOutQuad, EaseInOutQuad},
      {QT_TR_NOOP("Cubic"), EaseInCubic, EaseOutCubic, EaseInOutCubic},
      {QT_TR_NOOP("Quart"), EaseInQuart, EaseOutQuart, EaseInOutQuart},
      {QT_TR_NOOP("Quint"), EaseInQuint, EaseOutQuint, EaseInOutQuint},
      {QT_TR_NOOP("Expo"), EaseInExpo, EaseOutExpo, EaseInOutExpo},
      {QT_TR_NOOP("Circ"), EaseInCirc, EaseOutCirc, EaseInOutCirc},
      {QT_TR_NOOP("Back"), EaseInBack, EaseOutBack, EaseInOutBack},
      {QT_TR_NOOP("Elastic"), EaseInElastic, EaseOutElastic, EaseInOutElastic},
      {QT_TR_NOOP("Bounce"), EaseInBounce, EaseOutBounce, EaseInOutBounce}};
  const auto addEases = [&](const QString &name, auto easingOf) {
    QMenu *eases = menu->addMenu(name);
    for (const auto &family : kFamilies) {
      PhKeyEase ease;
      ease.easing = easingOf(family);
      add(eases, tr(family.name), PhKeyInterp::Eased, ease)
          ->setIcon(easingIcon(ease.easing, eases->palette()));
    }
  };
  addEases(tr("Ease In"), [](const auto &family) { return family.in; });
  addEases(tr("Ease Out"), [](const auto &family) { return family.out; });
  addEases(tr("Ease In Out"), [](const auto &family) { return family.inOut; });
  // By handles in the graph, which begin as what it does now.
  std::optional<PhKeyEase> handles;
  if (interpNow == static_cast<int>(PhKeyInterp::Eased))
    handles = PhKeyEase::like(static_cast<PhTweenEasing>(easingNow));
  else if (interpNow == static_cast<int>(PhKeyInterp::Linear))
    handles = PhKeyEase::like(PhTweenEasing::Linear);
  add(menu, tr("Custom Curve"), PhKeyInterp::Handles, handles);
  menu->addSeparator();
  QAction *del =
      menu->addAction(tr("Delete Key"), this, [this, track, clip, path, time] {
        deleteKeys(track, clip, path, time);
      });
  del->setShortcut(QKeySequence::Delete);
  menu->popup(QCursor::pos());
}
