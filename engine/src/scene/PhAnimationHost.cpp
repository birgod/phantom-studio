#include "scene/PhAnimationHost.hpp"

#include "animation/PhAnimationValueAdapter.hpp"
#include "animation/PhPreviewValues.hpp"
#include "core/PhLog.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhScene.hpp"

#include <algorithm>
#include <utility>

PhAnimationHost::~PhAnimationHost() = default;

PhAnimationHost *PhAnimationHost::of(PhObject *object) {
  if (auto *host = dynamic_cast<PhAnimationHost *>(object))
    return host;
  if (const auto *node = dynamic_cast<const PhSceneNode *>(object))
    for (PhComponent *component : node->nodeComponents())
      if (auto *host = dynamic_cast<PhAnimationHost *>(component))
        return host;
  return nullptr;
}

void PhAnimationHost::setClip(PhRef<PhAnimationResource> clip) {
  if (_clip.get() == clip.get())
    return;
  _clip = clip.shared();
  changeTo(_clip, playing() ? _fade : 0.0);
  notifyChanged("clip");
}

void PhAnimationHost::setClips(std::vector<Clip> clips) {
  _clips = std::move(clips);
  notifyChanged("clips");
}

std::vector<PhAnimationHost::Clip> PhAnimationHost::playableClips() const {
  std::vector<Clip> all;
  if (_clip)
    all.push_back(_clip);
  for (const Clip &clip : _clips)
    if (clip && std::ranges::find(all, clip) == all.end())
      all.push_back(clip);
  return all;
}

PhAnimationHost::Clip
PhAnimationHost::findPlayable(const std::string &name) const {
  const auto all = playableClips();
  for (const auto of : {&PhObject::id, &PhObject::name})
    if (const auto it = std::ranges::find_if(
            all, [&](const Clip &clip) { return (*clip.*of)() == name; });
        it != all.end())
      return *it;
  return nullptr;
}

void PhAnimationHost::setAutoPlay(bool autoPlay) {
  if (_autoPlay == autoPlay)
    return;
  _autoPlay = autoPlay;
  notifyChanged("autoPlay");
}

void PhAnimationHost::setSpeed(double speed) {
  if (_player.speed() == speed)
    return;
  _player.setSpeed(speed);
  notifyChanged("speed");
}

void PhAnimationHost::setFade(double seconds) {
  seconds = std::max(seconds, 0.0);
  if (_fade == seconds)
    return;
  _fade = seconds;
  notifyChanged("fade");
}

void PhAnimationHost::setBlendPosition(const PhVector2f &position) {
  if (_blendPosition == position)
    return;
  _blendPosition = position;
  notifyChanged("blendPosition");
}

std::string PhAnimationHost::playingClip() const {
  return _current ? _current->name() : std::string();
}

void PhAnimationHost::setTime(double time) {
  _player.setTime(std::max(time, 0.0));
  _isPlaced = true;
}

void PhAnimationHost::changeTo(const Clip &clip, double fade) {
  _current = clip;
  if (_current && !_current->isLoaded())
    _current->load();
  _player.changeTo(
      _current ? _current->mixAt(_blendPosition) : PhAnimationMix(), fade);
}

bool PhAnimationHost::refresh() {
  if (!_current)
    return false;
  PhAnimationMix mix = _current->mixAt(_blendPosition);
  if (mix == _player.mix())
    return false;
  _player.setMix(std::move(mix));
  return true;
}

void PhAnimationHost::play() {
  if (!_current)
    changeTo(_clip, 0.0);
  if (_current)
    _player.play();
}

void PhAnimationHost::pause() { _player.pause(); }

void PhAnimationHost::stop() {
  _player.stop();
  if (_current != _clip)
    changeTo(_clip, 0.0);
}

bool PhAnimationHost::playClip(const std::string &name, double fade) {
  if (const Clip clip = findPlayable(name)) {
    if (!playing() || !_current)
      fade = 0.0;
    else if (fade < 0.0)
      fade = _fade;
    changeTo(clip, fade);
    _player.play();
    return true;
  }
  const auto *node = animatedNode();
  PH_LOG_WARN("Animation on '{}' has no clip named '{}'",
              node ? node->name() : "", name);
  return false;
}

void PhAnimationHost::show(Clip clip) {
  _player.stop();
  changeTo(clip, 0.0);
}

void PhAnimationHost::evaluateNow() {
  if (!_current)
    changeTo(_clip, 0.0);
  refresh();
  _isPlaced = false;
  _player.evaluate(nodeFinder());
}

void PhAnimationHost::sample(double time,
                             const PhAnimationPlayer::Write &write) {
  if (!_current)
    changeTo(_clip, 0.0);
  refresh();
  setTime(time);
  _isPlaced = false;
  _player.evaluate(nodeFinder(), write);
}

PhVariant PhAnimationHost::withoutIt(const PhAnimationTrack &track,
                                     const PhAnimationBinding &binding) {
  PhObject &object = *binding.object();
  const auto known = _without.find(track.path());
  // Only shown (PhAnimationPreview), it is what the object has of its own;
  // else what it had when this began.
  const PhScene *scene = animatedNode()->scene();
  const bool isShown =
      !scene || scene->sceneState() == PhScene::SceneState::Stopped;
  const std::string property(binding.property());
  if (known != _without.end() &&
      (!isShown || PhPreviewValues::holds(object, property)))
    return known->second;
  PhVariant value =
      PhPreviewValues::holds(object, property) && binding.key().empty()
          ? PhPreviewValues::own(object, property)
          : PhAnimationPlayer::valueNow(track, binding);
  return _without.insert_or_assign(track.path(), std::move(value))
      .first->second;
}

void PhAnimationHost::direct(const std::vector<Directed> &played,
                             const PhAnimationPlayer::Write &write) {
  if (!animatedNode())
    return;
  _isDirected = true;
  struct Value {
    const PhAnimationBinding *binding;
    PhVariant value;
  };
  std::map<std::string, Value, std::less<>> values;
  const PhAnimationNodeFinder find = nodeFinder();
  if (_current && (_player.playing() || _player.isFading()))
    _player.evaluate(
        find, [&](const PhAnimationBinding &binding, const PhVariant &value) {
          values.insert_or_assign(binding.path(), Value{&binding, value});
        });
  for (const auto &[clip, time, weight] : played) {
    if (!clip->isLoaded())
      clip->load();
    const PhAnimationMix mix = clip->mixAt(_blendPosition);
    _player.sample(mix, time, find,
                   [&](const PhAnimationBinding &binding,
                       const PhAnimationTrack &track, const PhVariant &value) {
                     auto it = values.find(track.path());
                     if (it == values.end())
                       it = values
                                .emplace(
                                    track.path(),
                                    Value{&binding, withoutIt(track, binding)})
                                .first;
                     PhVariant &under = it->second.value;
                     under = weight < 1.0 && under.isValid()
                                 ? track.adapter()->blend(under, value, weight)
                                 : value;
                   });
  }
  for (const auto &[_, each] : values)
    write(*each.binding, each.value);
}

void PhAnimationHost::start() {
  _player.stop();
  _isDirected = false;
  _without.clear();
  changeTo(_clip, 0.0);
  _isPlaced = false;
  if (_autoPlay)
    play();
}

void PhAnimationHost::step(double deltaTime) {
  const bool isDue = refresh() || std::exchange(_isPlaced, false) ||
                     _player.playing() || _player.isFading();
  const bool isOver = _player.advance(deltaTime);
  const bool isDirected = std::exchange(_isDirected, false);
  if (!isDirected)
    _without.clear();
  // Standing still it writes nothing, and what it moved is anyone's.
  if (isDue && !isDirected)
    _player.evaluate(nodeFinder());
  if (isOver)
    _finished.notify({playingClip()});
}

PhAnimationNodeFinder PhAnimationHost::nodeFinder() const {
  return [node = animatedNode()](const std::string &path) -> PhObject * {
    if (!node)
      return nullptr;
    const size_t hash = path.rfind('#');
    PhSceneNode *owner = node->findNodeByPath(path.substr(0, hash));
    if (!owner || hash == std::string::npos)
      return owner;
    return owner->findNodeComponent(path.substr(hash + 1));
  };
}

std::optional<std::string>
PhAnimationHost::pathOf(const PhObject &object) const {
  const auto *component = dynamic_cast<const PhComponent *>(&object);
  const PhSceneNode *root = animatedNode();
  const PhSceneNode *node = component
                                ? component->ownerNode()
                                : dynamic_cast<const PhSceneNode *>(&object);
  std::string path;
  for (; node && node != root; node = node->parentNode())
    path = path.empty() ? node->name() : node->name() + "/" + path;
  if (!node)
    return std::nullopt;
  if (component)
    path += "#" + component->typeName();
  // Names are not always a way back: siblings share one, and one may hold a
  // character that ends a part of the path.
  if (path.find_first_of(":[") != std::string::npos ||
      nodeFinder()(path) != &object)
    return std::nullopt;
  return path;
}

bool PhAnimationHost::animates(const PhObject &object,
                               std::string_view property) const {
  const PhAnimationNodeFinder find = nodeFinder();
  for (const Clip &clip : playableClips())
    for (const PhAnimationMix::Clip &keys : clip->allClips())
      for (const PhAnimationTrack &track : keys->tracks()) {
        const PhAnimationBinding binding(track.path(), "");
        if (binding.property() == property &&
            find(std::string(binding.nodePath())) == &object)
          return true;
      }
  return false;
}

PH_REGISTRATION {
  PhType<PhAnimationFinished>("AnimationFinished")
      .module("Animation")
      .typeMeta(PhMeta::Description,
                "An animation clip has come to its end. One that loops never "
                "does.")
      .constructor<>()
      .property("clip", &PhAnimationFinished::clip);
}
