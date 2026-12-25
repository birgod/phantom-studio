#include "scene/3d/components/PhCopyEffectorComponent3d.hpp"

#include "audio/device/PhBusEar.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhShapeOutline3d.hpp"
#include "scene/PhFalloffProperties.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace {

const PhColor kGizmoColor{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor kGizmoSelectedColor{1.0f, 0.6f, 0.1f, 1.0f};
constexpr float kMarkerRadiusPx = 16.0f;

PhVector3f originOf(const PhMatrix4f &world) {
  return {world(0, 3), world(1, 3), world(2, 3)};
}

void collect(const PhNode3d &node, uint32_t mask,
             std::vector<PhMeshCopies::Effector> &found) {
  if (!node.isActive() || node.hasFlag(PhNodeFlag::EditorOnly))
    return;
  for (const auto *each : node.getComponents<PhCopyEffectorComponent3d>())
    if (found.size() < PhMeshCopies::MaxEffectors && (each->group() & mask) &&
        each->isEnabled() && !each->hasFlag(PhComponentFlag::EditorOnly))
      if (auto placed = each->placed())
        found.push_back(*placed);
  for (size_t i = 0; i < node.childCount(); ++i)
    collect(*node.getChild(i), mask, found);
}

// One of the settings, read and written as a property.
template <auto Member> auto read() {
  return [](const PhCopyEffectorComponent3d &component) {
    return component.effector().*Member;
  };
}
template <auto Member> auto write(const char *property) {
  return [property](PhCopyEffectorComponent3d &component, const auto &value) {
    component.change(Member, value, property);
  };
}
// The same, not below `Least`.
template <auto Member> auto writeFrom(const char *property, float least) {
  return [property, least](PhCopyEffectorComponent3d &component, float value) {
    component.change(Member, std::max(value, least), property);
  };
}
// One of what it hears.
template <auto Member> auto readHearing() {
  return [](const PhCopyEffectorComponent3d &component) {
    return component.hearing().*Member;
  };
}
template <auto Member> auto writeHearing(const char *property) {
  return [property](PhCopyEffectorComponent3d &component, const auto &value) {
    component.hear(Member, value, property);
  };
}
// The same within bounds, and only a number.
template <auto Member, typename T>
auto writeHearing(const char *property, T least, T most) {
  return [=](PhCopyEffectorComponent3d &component, T value) {
    if (std::isfinite(static_cast<double>(value)))
      component.hear(Member, std::clamp(value, least, most), property);
  };
}
template <auto Member> auto writeShare(const char *property) {
  return [property](PhCopyEffectorComponent3d &component, float value) {
    component.change(Member, std::clamp(value, 0.0f, 1.0f), property);
  };
}

} // namespace

struct PhCopyEffectorComponent3d::Ears {
  PhBusSpectrum spectrum;
  PhBusWave wave;
};

PhCopyEffectorComponent3d::PhCopyEffectorComponent3d() {
  _status.setOwner(this);
}
PhCopyEffectorComponent3d::~PhCopyEffectorComponent3d() = default;

std::string PhCopyEffectorComponent3d::busOptions() const {
  return PhBusEar::options();
}

std::vector<float> PhCopyEffectorComponent3d::levels() const {
  return _levels ? *_levels : std::vector<float>();
}

void PhCopyEffectorComponent3d::setPicture(PhRef<PhTextureResource> picture) {
  if (_picture.shared() == picture.shared())
    return;
  _picture = std::move(picture);
  notifyPropertyChanged("picture");
}

bool PhCopyEffectorComponent3d::hasLiveContent() const {
  switch (_effector.kind) {
  case PhCopyEffectorKind::Sound:
    return !_hearing.bus.empty();
  case PhCopyEffectorKind::Picture:
    return _picture && _picture->isLive();
  default:
    return _effector.isMoving();
  }
}

void PhCopyEffectorComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  if (_effector.kind == PhCopyEffectorKind::Sound) {
    listen();
  } else {
    // Nothing is kept for one that does not listen.
    _ears.reset();
    _levels.reset();
  }
  if (_effector.kind != PhCopyEffectorKind::Picture)
    return;
  if (!_picture) {
    _status.info("Choose the picture.");
    return;
  }
  _picture->update();
  if (!_picture->isGpuReady())
    _picture->prepareGpuResources();
  if (_picture->isLive())
    ++_pictureVersion;
  if (const PhGpuTexture *shown =
          _picture->isGpuReady() ? _picture->gpuTexture() : nullptr)
    _status.ok(std::format("{} x {} pixels.", shown->width(), shown->height()));
  else
    _status.info("The picture is not there yet.");
}

void PhCopyEffectorComponent3d::listen() {
  const PhCopyEffectorHearing &h = _hearing;
  if (h.bus.empty())
    _status.info("Choose the bus to listen to.");
  else if (!PhBusEar::isThere(h.bus))
    _status.warning(std::format("The mix has no bus called {}.", h.bus));
  else
    _status.ok(std::format("Listening to {}.", h.bus));
  if (!_ears)
    _ears = std::make_unique<Ears>();
  std::vector<float> levels(static_cast<size_t>(h.bands), 0.0f);
  if (h.sound == PhCopyEffectorSound::Spectrum) {
    _ears->spectrum.listen({.bus = h.bus,
                            .bands = h.bands,
                            .lowest = h.lowest,
                            .highest = std::max(h.highest, h.lowest * 1.01f),
                            .quietest = std::min(h.quietest, h.loudest),
                            .falls = h.falls});
    const auto &heard = _ears->spectrum.levels();
    const float span = h.loudest - h.quietest;
    for (size_t i = 0; i < std::min(levels.size(), heard.size()); ++i) {
      const float over = static_cast<float>(heard[i]) - h.quietest;
      levels[i] = span > 0.0f   ? std::clamp(over / span, 0.0f, 1.0f)
                  : over > 0.0f ? 1.0f
                                : 0.0f;
    }
  } else {
    _ears->wave.listen(h.bus, h.seconds);
    // One that does not go on is no sound any more.
    constexpr double kGone = 0.25; // seconds
    if (const auto wave = _ears->wave.shown(h.seconds);
        !wave.empty() && _ears->wave.quiet() < kGone)
      for (size_t i = 0; i < levels.size(); ++i) {
        // The furthest out of each stretch, so that no beat falls between two.
        const size_t from =
            std::min(i * wave.size() / levels.size(), wave.size() - 1);
        const size_t to =
            std::max((i + 1) * wave.size() / levels.size(), from + 1);
        const float out = *std::ranges::max_element(
            wave.subspan(from, to - from), {},
            [](float value) { return std::abs(value); });
        levels[i] = std::isfinite(out) ? std::clamp(out, -1.0f, 1.0f) : 0.0f;
      }
  }
  if (!_levels || *_levels != levels)
    _levels = std::make_shared<const std::vector<float>>(std::move(levels));
}

void PhCopyEffectorComponent3d::setRadius(float radius) {
  radius = std::max(radius, 0.0f);
  if (_radius == radius)
    return;
  _radius = radius;
  notifyPropertyChanged("radius");
}

void PhCopyEffectorComponent3d::setBoxSize(const PhVector3f &size) {
  const PhVector3f kept(std::max(size.x(), 0.0f), std::max(size.y(), 0.0f),
                        std::max(size.z(), 0.0f));
  if (_boxSize == kept)
    return;
  _boxSize = kept;
  notifyPropertyChanged("boxSize");
}

void PhCopyEffectorComponent3d::setLength(float length) {
  length = std::max(length, 0.0f);
  if (_length == length)
    return;
  _length = length;
  notifyPropertyChanged("length");
}

void PhCopyEffectorComponent3d::setFalloffCurve(
    const PhAnimationChannel &curve) {
  if (_effector.hasCurve(curve))
    return;
  _effector.falloffCurve = curve;
  notifyPropertyChanged("falloffCurve");
}

void PhCopyEffectorComponent3d::setGroup(uint32_t group) {
  if (_group == group)
    return;
  _group = group;
  notifyPropertyChanged("group");
}

std::optional<PhMeshCopies::Effector>
PhCopyEffectorComponent3d::placed() const {
  const PhMatrix4f world =
      node() ? node()->worldMatrix() : PhMatrix4f::Identity();
  if (!_effector.isFinite() || !world.toEigen().allFinite() ||
      world.toEigen().topLeftCorner<3, 3>().determinant() == 0.0f)
    return std::nullopt;
  PhMeshCopies::Effector placed;
  placed.effector = _effector;
  PhTransformf frame(world);
  const float reach =
      _effector.area == PhFalloffArea::Linear ? _length * 0.5f : _radius;
  const PhVector3f half = _effector.area == PhFalloffArea::Box
                              ? PhVector3f(_boxSize * 0.5f)
                              : PhVector3f(reach, reach, reach);
  placed.halfSize = half.cwiseProduct(PhVector3f(frame.scale().cwiseAbs()));
  if (!placed.halfSize.toEigen().allFinite())
    return std::nullopt;
  frame.setScale({1.0f, 1.0f, 1.0f});
  placed.matrix = frame.toMatrix();
  if (const PhScene *scene = node() ? node()->scene() : nullptr;
      scene &&
      (_effector.isMoving() || _effector.kind == PhCopyEffectorKind::Spring))
    placed.time = scene->contentTime();
  if (_effector.kind == PhCopyEffectorKind::Sound) {
    placed.levels = _levels;
  } else if (_effector.kind == PhCopyEffectorKind::Picture && _picture &&
             _picture->isGpuReady()) {
    placed.texture = _picture->gpuTexture();
    placed.sampler = _picture->gpuSampler();
    placed.premultiplied = _picture->isPremultiplied();
    placed.version = _pictureVersion;
  }
  return placed;
}

std::vector<PhMeshCopies::Effector>
PhCopyEffectorComponent3d::reaching(const PhNode3d &node, uint32_t mask) {
  std::vector<PhMeshCopies::Effector> found;
  const PhNode3d *root = &node;
  while (const PhNode3d *parent = root->parent())
    root = parent;
  if (mask)
    collect(*root, mask, found);
  return found;
}

void PhCopyEffectorComponent3d::renderGizmo(
    const PhEditorDrawContext &context) {
  const auto shown = placed();
  if (!node() || !shown)
    return;
  const PhColor &color = context.selected ? kGizmoSelectedColor : kGizmoColor;
  const PhVector3f origin = originOf(shown->matrix);
  const float pixel = context.worldPerPixel(origin);

  // Three little squares in a row, the middle one lifted out of it.
  for (int i = -1; i <= 1; ++i) {
    const PhVector3f at = origin +
                          context.cameraRight * (float(i) * 11.0f * pixel) +
                          context.cameraUp * ((i == 0 ? 7.0f : -4.0f) * pixel);
    context.batch.addPoint(at, i == 0 ? 9.0f : 7.0f, color);
  }
  if (!context.selected)
    return;

  const PhShapeOutline3d outline{context.batch, shown->matrix, color};
  const PhVector3f x = PhVector3f::UnitX(), y = PhVector3f::UnitY(),
                   z = PhVector3f::UnitZ();
  outline.area(_effector, shown->halfSize);
  // How far it moves them, or which way a wave goes.
  if (_effector.drives())
    outline.line(PhVector3f::Zero(), _effector.offset * _effector.strength);
  if (_effector.kind == PhCopyEffectorKind::Picture) {
    // The picture's edges, and a tick on the upper one.
    const PhVector3f across = x * (_effector.pictureSize.x() * 0.5f);
    const PhVector3f up = y * (_effector.pictureSize.y() * 0.5f);
    outline.line(-across - up, across - up);
    outline.line(across - up, across + up);
    outline.line(across + up, up);
    outline.line(up, -across + up);
    outline.line(-across + up, -across - up);
    outline.line(up, up * 0.9f);
  }
  const bool bandsAhead = _effector.kind == PhCopyEffectorKind::Sound &&
                          _effector.along == PhCopyEffectorAlong::Direction;
  if (_effector.kind == PhCopyEffectorKind::Sound &&
      _effector.along == PhCopyEffectorAlong::Distance)
    outline.ellipse(PhVector3f::Zero(), x * _effector.size, z * _effector.size);
  if (bandsAhead ||
      (_effector.kind == PhCopyEffectorKind::Wave && !_effector.rings)) {
    const PhVector3f tip = z * (bandsAhead ? _effector.size : 60.0f * pixel);
    outline.line(PhVector3f::Zero(), tip);
    for (const PhVector3f &side : {x, PhVector3f(-x)})
      outline.line(tip, tip - z * (15.0f * pixel) + side * (7.0f * pixel));
  }
}

float PhCopyEffectorComponent3d::pick(const PhPickContext &context) const {
  return node() ? context.hitMarker(originOf(node()->worldMatrix()),
                                    kMarkerRadiusPx)
                : -1.0f;
}

bool PhCopyEffectorComponent3d::pickRect(
    const PhRectPickContext &context) const {
  return node() && context.containsPoint(originOf(node()->worldMatrix()));
}

PH_REGISTRATION {
  using C = PhCopyEffectorComponent3d;
  using E = PhCopyEffector;
  using Kind = PhCopyEffectorKind;
  using Area = PhFalloffArea;
  using Along = PhCopyEffectorAlong;
  using Sound = PhCopyEffectorSound;
  using H = PhCopyEffectorHearing;
  PhEnum<Sound>("CopyEffectorSound")
      .module("Scene3d")
      .value("Spectrum", Sound::Spectrum)
      .value("Wave", Sound::Wave);
  PhType<C> type("CopyEffectorComponent3d");
  type.module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Copy Effector")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(
          PhMeta::Description,
          "Works on the copies of Mesh Copies that are near it: moves, "
          "turns, sizes and colours them, all alike, at random, by noise, "
          "in waves, by a sound or by a picture, turns them to it, or "
          "hides them. Or it puts what those before it did on steps, on "
          "springs, or evens it out.")
      .property("kind", read<&E::kind>(), write<&E::kind>("kind"))
      .meta(PhMeta::Description,
            "Move: all alike. Random: each its own, up to as far either way. "
            "Noise: those near one another nearly alike. Wave: to and fro. "
            "Aim: turns their front (+Z) to its middle. Hide: shrinks them to "
            "nothing. Sound: as loud as the band of a bus is that each goes "
            "by. Picture: as bright as a picture is where each stands, in its "
            "colours. Quantise: puts them on steps. Spring: they go after "
            "where they should be, and swing there. Smooth: evens out what "
            "the effectors before it did to one and to those next to it.")
      .readOnlyProperty("hasStatus",
                        [](const C &c) {
                          return c.effector().kind == Kind::Sound ||
                                 c.effector().kind == Kind::Picture;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("status", &C::status)
      .meta(PhMeta::EditorVisibleWhen, "hasStatus")
      .meta(PhMeta::Description, "How the sound or the picture is doing.")
      .property("area", read<&E::area>(), write<&E::area>("area"))
      .meta(PhMeta::Description,
            "Where it works. Linear: more and more along an axis, and all of "
            "it from there on.")
      .property("radius", &C::radius, &C::setRadius)
      .meta(PhMeta::EditorVisibleWhen, "area")
      .meta(PhMeta::EditorVisibleEquals, Area::Sphere)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "The sphere's.")
      .property("boxSize", &C::boxSize, &C::setBoxSize)
      .meta(PhMeta::EditorVisibleWhen, "area")
      .meta(PhMeta::EditorVisibleEquals, Area::Box)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "The box's, from side to side.")
      .property("falloff", read<&E::falloff>(),
                writeShare<&E::falloff>("falloff"))
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Description,
            "How softly it begins at the edge of its area: 0 all at once, 1 "
            "growing all the way to the middle.");
  phRegisterFalloff(type);
  type.property("length", &C::length, &C::setLength)
      .meta(PhMeta::EditorVisibleWhen, "isLinear")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far it is from where there is nothing of it to where there "
            "is all of it, the node in the middle.")
      .property("outside", read<&E::outside>(), write<&E::outside>("outside"))
      .meta(PhMeta::Description, "Works all round its area in place of in it.")
      .property("strength", read<&E::strength>(),
                write<&E::strength>("strength"))
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How much of it is done: 0 nothing, 1 all of it. Below 0 it is "
            "done the other way round: Aim turns them away.")
      .readOnlyProperty("isDriving",
                        [](const C &c) { return c.effector().drives(); })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("offset", read<&E::offset>(), write<&E::offset>("offset"))
      .meta(PhMeta::EditorVisibleWhen, "isDriving")
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far it moves them, along the effector's own axes.")
      .property("rotation", read<&E::rotation>(),
                write<&E::rotation>("rotation"))
      .meta(PhMeta::EditorVisibleWhen, "isDriving")
      .meta(PhMeta::Unit, "°")
      .meta(PhMeta::Description,
            "How far it turns each, round the copy's own axes.")
      .property("scale", read<&E::scale>(), write<&E::scale>("scale"))
      .meta(PhMeta::EditorVisibleWhen, "isDriving")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How many times as large it makes them along their own axes; 1 "
            "leaves them as they are.")
      .property("colorAmount", read<&E::colorAmount>(),
                writeShare<&E::colorAmount>("colorAmount"))
      .meta(PhMeta::EditorVisibleWhen, "isDriving")
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Description,
            "How much of the effector's colour they take in place of their "
            "own; of a Picture, that times the picture's.")
      .property("color", read<&E::color>(), write<&E::color>("color"))
      .meta(PhMeta::EditorVisibleWhen, "isDriving")
      .meta(PhMeta::Description, "The colour they take.")
      .readOnlyProperty("isFlowing",
                        [](const C &c) {
                          return c.effector().kind == Kind::Noise ||
                                 c.effector().kind == Kind::Wave;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("hasSize",
                        [](const C &c) {
                          return c.effector().kind == Kind::Noise ||
                                 c.effector().kind == Kind::Wave ||
                                 (c.effector().kind == Kind::Sound &&
                                  c.effector().along != Along::Number);
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("size", read<&E::size>(), writeFrom<&E::size>("size", 1e-3f))
      .meta(PhMeta::EditorVisibleWhen, "hasSize")
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How large the noise is, a wave from crest to crest, or how far it "
            "is from a sound's lowest band to its highest.")
      .property("speed", read<&E::speed>(), write<&E::speed>("speed"))
      .meta(PhMeta::EditorVisibleWhen, "isFlowing")
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How fast the noise changes, or how many waves go by a second; 0 "
            "holds them still.")
      .property("rings", read<&E::rings>(), write<&E::rings>("rings"))
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, Kind::Wave)
      .meta(PhMeta::Description,
            "The waves go out from its middle. Off, along its front (+Z).")
      .readOnlyProperty("isSeeded",
                        [](const C &c) {
                          return c.effector().kind == Kind::Random ||
                                 c.effector().kind == Kind::Noise;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("seed", read<&E::seed>(), write<&E::seed>("seed"))
      .meta(PhMeta::EditorVisibleWhen, "isSeeded")
      .meta(PhMeta::Description,
            "What its randomness follows from: the same seed is the same "
            "every time.")
      .readOnlyProperty(
          "isHearing",
          [](const C &c) { return c.effector().kind == Kind::Sound; })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("isHearingBands",
                        [](const C &c) {
                          return c.effector().kind == Kind::Sound &&
                                 c.hearing().sound == Sound::Spectrum;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .readOnlyProperty("isHearingWave",
                        [](const C &c) {
                          return c.effector().kind == Kind::Sound &&
                                 c.hearing().sound == Sound::Wave;
                        })
      .meta(PhMeta::Transient)
      .meta(PhMeta::EditorVisible, false)
      .property("bus", readHearing<&H::bus>(), writeHearing<&H::bus>("bus"))
      .meta(PhMeta::OptionsMethod, "busOptions")
      .meta(PhMeta::EditorVisibleWhen, "isHearing")
      .meta(PhMeta::Description,
            "The bus of the mix to go by. Master is what reaches the "
            "speakers.")
      .property("sound", readHearing<&H::sound>(),
                writeHearing<&H::sound>("sound"))
      .meta(PhMeta::EditorVisibleWhen, "isHearing")
      .meta(PhMeta::Description,
            "Spectrum: how loud it is at each height. Wave: the wave itself, "
            "to and fro.")
      .property("along", read<&E::along>(), write<&E::along>("along"))
      .meta(PhMeta::EditorVisibleWhen, "isHearing")
      .meta(PhMeta::Description,
            "Which band each copy goes by. Number: the first copy the lowest, "
            "the next the next, and round again. Distance: the lowest at its "
            "middle, the highest as far out as Size. Direction: the same, "
            "along its front (+Z).")
      .property(
          "bands", readHearing<&H::bands>(),
          writeHearing<&H::bands, int>("bands", 1, PhBusSpectrum::MostBands))
      .meta(PhMeta::EditorVisibleWhen, "isHearing")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, PhBusSpectrum::MostBands)
      .meta(PhMeta::Description,
            "How many it is taken apart into. As many as a grid has across, "
            "each row shows all of it.")
      .property("lowest", readHearing<&H::lowest>(),
                writeHearing<&H::lowest, float>("lowest", 1.0f, 96000.0f))
      .meta(PhMeta::EditorVisibleWhen, "isHearingBands")
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Description, "Where the lowest band begins.")
      .property("highest", readHearing<&H::highest>(),
                writeHearing<&H::highest, float>("highest", 1.0f, 96000.0f))
      .meta(PhMeta::EditorVisibleWhen, "isHearingBands")
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Description, "Where the highest band ends.")
      .property("quietest", readHearing<&H::quietest>(),
                writeHearing<&H::quietest, float>("quietest", -120.0f, 24.0f))
      .meta(PhMeta::EditorVisibleWhen, "isHearingBands")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Description, "A band no louder than this does nothing.")
      .property("loudest", readHearing<&H::loudest>(),
                writeHearing<&H::loudest, float>("loudest", -120.0f, 24.0f))
      .meta(PhMeta::EditorVisibleWhen, "isHearingBands")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Description, "One as loud as this does all of it.")
      .property("falls", readHearing<&H::falls>(),
                writeHearing<&H::falls, float>("falls", 1.0f, 10000.0f))
      .meta(PhMeta::EditorVisibleWhen, "isHearingBands")
      .meta(PhMeta::Unit, "dB/s")
      .meta(PhMeta::Description,
            "How fast a band goes down again once it is quieter. It goes up "
            "at once.")
      .property("seconds", readHearing<&H::seconds>(),
                writeHearing<&H::seconds, float>("seconds", 0.001f, 1.0f))
      .meta(PhMeta::EditorVisibleWhen, "isHearingWave")
      .meta(PhMeta::Step, 0.005)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How much of the wave there is from the first band to the last.")
      .method("busOptions", &C::busOptions)
      .property("picture", &C::picture, &C::setPicture)
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, Kind::Picture)
      .meta(PhMeta::Description,
            "What it looks at: a picture, a video, or what a camera draws. "
            "The first four pictures work on the same copies.")
      .property("pictureSize", read<&E::pictureSize>(),
                write<&E::pictureSize>("pictureSize"))
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, Kind::Picture)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How wide and high it lies about the effector, seen from its "
            "front (+Z) and going through all that is before and behind it. "
            "Turn the node by -90° about X to lay it on the floor.")
      .property("moveStep", read<&E::moveStep>(),
                write<&E::moveStep>("moveStep"))
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, Kind::Quantise)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "From one place to the next along the effector's axes; 0 leaves "
            "them where they are.")
      .property("turnStep", read<&E::turnStep>(),
                write<&E::turnStep>("turnStep"))
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, Kind::Quantise)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Unit, "°")
      .meta(PhMeta::Description,
            "From one turn to the next about the effector's axes; 0 leaves "
            "them turned as they are.")
      .property("sizeStep", read<&E::sizeStep>(),
                writeFrom<&E::sizeStep>("sizeStep", 0.0f))
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, Kind::Quantise)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "From one size to the next, as times the mesh's own; those of "
            "less than half a step are gone. 0 leaves them as large as they "
            "are.")
      .property("springStrength", read<&E::springStrength>(),
                writeFrom<&E::springStrength>("springStrength", 0.0f))
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, Kind::Spring)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 1)
      .meta(PhMeta::Description,
            "How hard they are drawn to where they should be: at 60 they "
            "swing a little more than once a second, at four times that twice "
            "as fast. 0 has them there at once.")
      .property("springDamping", read<&E::springDamping>(),
                writeShare<&E::springDamping>("springDamping"))
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, Kind::Spring)
      .meta(PhMeta::Widget, "slider")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Description,
            "How soon they come to rest: 1 without going past, 0 never.")
      .property("neighbors", read<&E::neighbors>(),
                [](C &c, int value) {
                  c.change(&E::neighbors,
                           std::clamp(value, 0, E::MostNeighbors), "neighbors");
                })
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, Kind::Smooth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, E::MostNeighbors)
      .meta(PhMeta::Description,
            "How many before and after each it goes by, the near counting "
            "more. Of several shapes those of the same one.")
      .property("group", &C::group, &C::setGroup)
      .meta(PhMeta::Description,
            "Which copies it works on, a bit each: those with one of these in "
            "their Effector Mask.");
}
