#include "PhNoiseComponent2d.hpp"
#include "PhComponentRules.hpp"
#include "PhMaterial2d.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>

namespace {
struct NoiseFragUniform {
  float lowColor[4];
  float highColor[4];
  float params[4]; // xy: cells across the node, z: phase fraction, w: roughness
  int config[4];   // x: type, y: octaves, z: seed, w: phase integer
};
static_assert(sizeof(NoiseFragUniform) == 64);

class NoiseMaterial2d : public PhMaterial2d {
public:
  PhNoiseType type = PhNoiseType::Perlin;
  float scale = 64.0f;
  int octaves = 3;
  float roughness = 0.5f;
  int seed = 0;
  PhColor lowColor{0.0f, 0.0f, 0.0f, 1.0f};
  PhColor highColor{1.0f, 1.0f, 1.0f, 1.0f};

  // Set by the component each time it is asked for the material.
  PhVector2f cells{1.0f, 1.0f};
  // How far the noise has evolved, in cells. Split into whole cells and the
  // fraction so the shader never sees a large float: after an hour at speed 10
  // a float would already have lost the fraction that animates it.
  double phase = 0.0;

  const char *shaderKey() const override { return "noise"; }
  const char *vertShaderPath() const override {
    return "exe://shader/sprite.vert.spv";
  }
  const char *fragShaderPath() const override {
    return "exe://shader/noise.frag.spv";
  }
  bool usesTexture() const override { return false; }

  PhByteArray fragmentUniform(float opacity, bool,
                              const PhColor &tint) const override {
    const PhColor mod = tint * opacity;
    const PhColor low = lowColor * mod;
    const PhColor high = highColor * mod;
    const double whole = std::floor(phase);

    NoiseFragUniform frag{};
    frag.lowColor[0] = low.r;
    frag.lowColor[1] = low.g;
    frag.lowColor[2] = low.b;
    frag.lowColor[3] = low.a;
    frag.highColor[0] = high.r;
    frag.highColor[1] = high.g;
    frag.highColor[2] = high.b;
    frag.highColor[3] = high.a;
    frag.params[0] = cells.x();
    frag.params[1] = cells.y();
    frag.params[2] = static_cast<float>(phase - whole);
    frag.params[3] = roughness;
    frag.config[0] = static_cast<int>(type);
    frag.config[1] = octaves;
    frag.config[2] = seed;
    // Wraps rather than saturating; the shader only hashes it.
    frag.config[3] = static_cast<int>(static_cast<int64_t>(whole));
    return PhByteArray(reinterpret_cast<const uint8_t *>(&frag), sizeof(frag));
  }
};

constexpr int kMaxOctaves = 8;
} // namespace

struct PhNoiseComponent2d::Impl {
  mutable NoiseMaterial2d material;
  float speed = 0.0f;
  std::optional<std::chrono::steady_clock::time_point> lastStep;
};

PhNoiseComponent2d::PhNoiseComponent2d() : _impl(std::make_unique<Impl>()) {}
PhNoiseComponent2d::~PhNoiseComponent2d() = default;

#define PH_NOISE_ACCESSORS(Type, Name, member, prop, clamp)                    \
  Type PhNoiseComponent2d::get##Name() const {                                 \
    return _impl->material.member;                                             \
  }                                                                            \
  void PhNoiseComponent2d::set##Name(Type value) {                             \
    value = clamp(value);                                                      \
    if (_impl->material.member == value)                                       \
      return;                                                                  \
    _impl->material.member = value;                                            \
    notifyPropertyChanged(prop);                                               \
  }

namespace {
PhNoiseType keepType(PhNoiseType v) { return v; }
int keepInt(int v) { return v; }
// A cell smaller than this is below a pixel on any surface; zero would divide.
float clampScale(float v) { return std::max(v, 0.01f); }
int clampOctaves(int v) { return std::clamp(v, 1, kMaxOctaves); }
float clampRoughness(float v) { return std::clamp(v, 0.0f, 1.0f); }
} // namespace

PH_NOISE_ACCESSORS(PhNoiseType, Type, type, "type", keepType)
PH_NOISE_ACCESSORS(float, Scale, scale, "scale", clampScale)
PH_NOISE_ACCESSORS(int, Octaves, octaves, "octaves", clampOctaves)
PH_NOISE_ACCESSORS(float, Roughness, roughness, "roughness", clampRoughness)
PH_NOISE_ACCESSORS(int, Seed, seed, "seed", keepInt)

#undef PH_NOISE_ACCESSORS

PhColor PhNoiseComponent2d::getLowColor() const {
  return _impl->material.lowColor;
}
void PhNoiseComponent2d::setLowColor(const PhColor &color) {
  if (_impl->material.lowColor == color)
    return;
  _impl->material.lowColor = color;
  notifyPropertyChanged("lowColor");
}

PhColor PhNoiseComponent2d::getHighColor() const {
  return _impl->material.highColor;
}
void PhNoiseComponent2d::setHighColor(const PhColor &color) {
  if (_impl->material.highColor == color)
    return;
  _impl->material.highColor = color;
  notifyPropertyChanged("highColor");
}

float PhNoiseComponent2d::getSpeed() const { return _impl->speed; }
void PhNoiseComponent2d::setSpeed(float speed) {
  if (_impl->speed == speed)
    return;
  _impl->speed = speed;
  notifyPropertyChanged("speed");
}

bool PhNoiseComponent2d::hasLiveContent() const { return _impl->speed != 0.0f; }

void PhNoiseComponent2d::onUpdateContent() {
  // Wall time, not the scene's: it moves in a stopped editor, as a movie does.
  // The phase accumulates rather than being time x speed, so changing the speed
  // carries on from here instead of jumping.
  if (_impl->speed == 0.0f) {
    _impl->lastStep.reset();
    return;
  }
  const auto now = std::chrono::steady_clock::now();
  if (_impl->lastStep)
    _impl->material.phase +=
        std::chrono::duration<double>(now - *_impl->lastStep).count() *
        _impl->speed;
  _impl->lastStep = now;
}

PhMaterial2d *PhNoiseComponent2d::material() const {
  auto &material = _impl->material;
  const auto *node = getNode();
  const PhVector2f size = node ? node->size() : PhVector2f{1.0f, 1.0f};
  material.cells = size / material.scale;
  return &material;
}

PH_REGISTRATION {
  PhType<PhNoiseComponent2d>("NoiseComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Noise")
      .type_meta(PhMeta::PresetCategory, "2D")
      .type_meta(PhMeta::PresetCompanions, "RendererComponent2d")
      .type_meta(PhMeta::ExclusiveRoles,
                 phExclusiveRoles(PhMaterialProvider2d::Role))
      .begin_enum<PhNoiseType>("NoiseType")
      .value("White", PhNoiseType::White)
      .value("Value", PhNoiseType::Value)
      .value("Perlin", PhNoiseType::Perlin)
      .value("Cellular", PhNoiseType::Cellular)
      .end_enum()
      .property(
          "type",
          [](const PhNoiseComponent2d &n) {
            return static_cast<int>(n.getType());
          },
          [](PhNoiseComponent2d &n, int v) {
            n.setType(static_cast<PhNoiseType>(v));
          })
      .meta(PhMeta::Enum, "NoiseType")
      .property("scale", &PhNoiseComponent2d::getScale,
                &PhNoiseComponent2d::setScale)
      .meta(PhMeta::Min, 0.01f)
      .property("octaves", &PhNoiseComponent2d::getOctaves,
                &PhNoiseComponent2d::setOctaves)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, kMaxOctaves)
      .meta(PhMeta::Widget, "slider")
      .property("roughness", &PhNoiseComponent2d::getRoughness,
                &PhNoiseComponent2d::setRoughness)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("speed", &PhNoiseComponent2d::getSpeed,
                &PhNoiseComponent2d::setSpeed)
      .property("seed", &PhNoiseComponent2d::getSeed,
                &PhNoiseComponent2d::setSeed)
      .property("lowColor", &PhNoiseComponent2d::getLowColor,
                &PhNoiseComponent2d::setLowColor)
      .property("highColor", &PhNoiseComponent2d::getHighColor,
                &PhNoiseComponent2d::setHighColor);
}
