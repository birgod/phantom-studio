#include "scene/3d/components/PhReflectionProbeComponent3d.hpp"

#include "PhEngine.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPanoramaRenderer.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhShapeOutline3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

namespace {

const PhColor kGizmoColor{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor kGizmoSelectedColor{1.0f, 0.6f, 0.1f, 1.0f};
constexpr float kGizmoRadiusPx = 14.0f;

// Pictures and models are read as the scene begins: a still probe looks on
// until they will be there.
constexpr double kSettles = 1.0;
// Directions a rough reflection is made of: a room has no sun in it that a few
// would miss.
constexpr uint32_t kSamples = 64;

PhVector3f originOf(const PhMatrix4f &world) {
  return {world(0, 3), world(1, 3), world(2, 3)};
}

} // namespace

struct PhReflectionProbeComponent3d::Impl {
  PhVector3f size{10.0f, 10.0f, 10.0f};
  bool fitsRoom = false;
  bool hidesNode = true;
  uint32_t cullingMask = 0xffffffffu;
  uint32_t affects = 0xffffffffu;
  PhReflectionUpdate update = PhReflectionUpdate::EveryStep;
  float intensity = 1.0f;
  int faceSize = 256;

  bool plays = false;
  double played = 0.0;
  bool isAsked = true;

  PhPanoramaRenderer faces;
  std::unique_ptr<PhGpuTexture> picture;
  std::unique_ptr<PhGpuSampler> sampler;
  PhEnvironmentMap map;
  PhVector3f takenAt{0.0f, 0.0f, 0.0f};

  // Across the whole way round, which is four faces.
  int width() const {
    return static_cast<int>(std::bit_ceil(static_cast<uint32_t>(faceSize))) * 4;
  }
  bool ensurePicture();
};

bool PhReflectionProbeComponent3d::Impl::ensurePicture() {
  if (picture && static_cast<int>(picture->width()) == width() && sampler)
    return true;
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  auto *device = server ? server->device() : nullptr;
  if (!device)
    return false;
  auto texture = device->newTexture();
  texture->setType(PhGpuTextureType::Texture2D);
  texture->setFormat(PhPostProcessChain::HdrFormat);
  texture->setUsage(PhGpuTextureUsage::ColorTarget |
                    PhGpuTextureUsage::Sampler);
  texture->setSize(width(), width() / 2);
  texture->setMipLevels(1);
  if (!texture->create())
    return false;
  if (!sampler) {
    auto made = device->newSampler();
    made->setMinFilter(PhGpuSamplerFilter::Linear);
    made->setMagFilter(PhGpuSamplerFilter::Linear);
    made->setAddressModeU(PhGpuSamplerAddressMode::Repeat);
    made->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
    made->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
    if (!made->create())
      return false;
    sampler = std::move(made);
  }
  picture = std::move(texture);
  return true;
}

PhReflectionProbeComponent3d::PhReflectionProbeComponent3d()
    : _impl(std::make_unique<Impl>()) {}
PhReflectionProbeComponent3d::~PhReflectionProbeComponent3d() = default;

PhVector3f PhReflectionProbeComponent3d::size() const { return _impl->size; }
void PhReflectionProbeComponent3d::setSize(const PhVector3f &size) {
  const PhVector3f positive(Eigen::Vector3f(size.toEigen().cwiseMax(0.0f)));
  if (_impl->size == positive)
    return;
  _impl->size = positive;
  notifyPropertyChanged("size");
}

bool PhReflectionProbeComponent3d::fitsRoom() const { return _impl->fitsRoom; }
void PhReflectionProbeComponent3d::setFitsRoom(bool fits) {
  if (_impl->fitsRoom == fits)
    return;
  _impl->fitsRoom = fits;
  notifyPropertyChanged("fitsRoom");
}

bool PhReflectionProbeComponent3d::hidesNode() const {
  return _impl->hidesNode;
}
void PhReflectionProbeComponent3d::setHidesNode(bool hides) {
  if (_impl->hidesNode == hides)
    return;
  _impl->hidesNode = hides;
  _impl->isAsked = true;
  notifyPropertyChanged("hidesNode");
}

PhReflectionUpdate PhReflectionProbeComponent3d::update() const {
  return _impl->update;
}
void PhReflectionProbeComponent3d::setUpdate(PhReflectionUpdate update) {
  if (_impl->update == update)
    return;
  _impl->update = update;
  notifyPropertyChanged("update");
}

void PhReflectionProbeComponent3d::capture() { _impl->isAsked = true; }

float PhReflectionProbeComponent3d::intensity() const {
  return _impl->intensity;
}
void PhReflectionProbeComponent3d::setIntensity(float intensity) {
  intensity = std::max(intensity, 0.0f);
  if (_impl->intensity == intensity)
    return;
  _impl->intensity = intensity;
  notifyPropertyChanged("intensity");
}

int PhReflectionProbeComponent3d::faceSize() const { return _impl->faceSize; }
void PhReflectionProbeComponent3d::setFaceSize(int size) {
  size = std::clamp(size, 32, 1024);
  if (_impl->faceSize == size)
    return;
  _impl->faceSize = size;
  _impl->isAsked = true;
  notifyPropertyChanged("faceSize");
}

bool PhReflectionProbeComponent3d::wantsLook() const {
  const Impl &d = *_impl;
  // While nothing plays it is being set up, and shows what comes of it.
  return node() && (d.update == PhReflectionUpdate::EveryStep || d.isAsked ||
                    !d.plays || d.played < kSettles || !d.map.isReady());
}

PhPanoramaRenderer *
PhReflectionProbeComponent3d::beginLook(const PhColor &background) {
  Impl &d = *_impl;
  // Sharp at the first level; a sky's is a quarter of what it is made from.
  d.map.setDetail(d.width(), kSamples);
  return d.ensurePicture() && d.faces.ensureCreated(d.faceSize, background)
             ? &d.faces
             : nullptr;
}

bool PhReflectionProbeComponent3d::foldLook(PhGpuCommandBuffer &commands,
                                            const PhColor &background,
                                            const PhVector3f &eye) {
  _impl->takenAt = eye;
  return _impl->faces.composite(commands, *_impl->picture,
                                PhEnvironmentLayout::Equirectangular,
                                background);
}

bool PhReflectionProbeComponent3d::finishLook() {
  Impl &d = *_impl;
  if (!d.map.update(*d.picture, *d.sampler,
                    PhEnvironmentLayout::Equirectangular))
    return false;
  d.isAsked = false;
  return true;
}

bool PhReflectionProbeComponent3d::getRenderData(
    PhEnvironmentRenderData &out) const {
  const Impl &d = *_impl;
  if (!node() || !d.map.isReady())
    return false;
  out = {};
  out.irradiance = d.map.irradiance();
  out.reflection = d.map.reflection();
  out.mapSampler = d.map.sampler();
  out.reflectionMipCount = d.map.reflectionMipCount();
  out.intensity = d.intensity;
  out.showBackground = false;
  out.isRoom = d.fitsRoom && volume() > 0.0f;
  out.takenAt = d.takenAt;
  if (out.isRoom)
    out.toBox = toBox();
  return true;
}

// The world to the area as -1..1 each way. The node's scale is not in it, as
// it is not in the size.
PhMatrix4f PhReflectionProbeComponent3d::toBox() const {
  const PhTransformf placed(node()->worldMatrix());
  Eigen::Affine3f box = Eigen::Affine3f::Identity();
  box.translate(placed.position().toEigen());
  box.rotate(placed.rotation().toEigen().normalized());
  box.scale(Eigen::Vector3f((_impl->size.toEigen() * 0.5f)
                                .cwiseMax(Eigen::Vector3f::Constant(1e-6f))));
  return PhMatrix4f(Eigen::Matrix4f(box.inverse().matrix()));
}

bool PhReflectionProbeComponent3d::contains(const PhVector3f &point) const {
  if (!node() || !(volume() > 0.0f))
    return false;
  const Eigen::Affine3f box(toBox().toEigen());
  return ((box * point.toEigen()).cwiseAbs().array() <= 1.0f).all();
}

float PhReflectionProbeComponent3d::volume() const {
  return _impl->size.toEigen().prod();
}

void PhReflectionProbeComponent3d::onUpdate(double deltaTime) {
  PhComponent3d::onUpdate(deltaTime);
  _impl->played += deltaTime;
}
void PhReflectionProbeComponent3d::onStart() {
  PhComponent3d::onStart();
  _impl->plays = true;
  _impl->played = 0.0;
}
void PhReflectionProbeComponent3d::onStop() {
  _impl->plays = false;
  PhComponent3d::onStop();
}
void PhReflectionProbeComponent3d::onUnload() {
  _impl->faces.invalidate();
  _impl->map.invalidate();
  _impl->picture.reset();
  _impl->sampler.reset();
  _impl->isAsked = true;
  PhComponent3d::onUnload();
}

void PhReflectionProbeComponent3d::renderGizmo(
    const PhEditorDrawContext &context) {
  if (!node())
    return;
  const PhMatrix4f world = node()->worldMatrix();
  const PhVector3f origin = originOf(world);
  const PhColor &color = context.selected ? kGizmoSelectedColor : kGizmoColor;

  // A ball with a window in it.
  const float pixel = context.worldPerPixel(origin);
  context.batch.addCircle(origin, context.cameraRight, context.cameraUp,
                          kGizmoRadiusPx * pixel, 2.0f, color, 32);
  const auto at = [&](float x, float y) {
    return PhVector3f(origin + context.cameraRight * (x * pixel) +
                      context.cameraUp * (y * pixel));
  };
  const PhVector3f window[] = {at(-8.0f, 2.0f), at(-8.0f, 8.0f),
                               at(-2.0f, 8.0f), at(-2.0f, 2.0f)};
  for (int i = 0; i < 4; ++i)
    context.batch.addLine(window[i], window[(i + 1) % 4], 1.5f, color);
  if (!context.selected || !(volume() > 0.0f))
    return;

  const PhTransformf placed(world);
  const PhShapeOutline3d outline{
      context.batch,
      PhTransformf(placed.position(), placed.rotation()).toMatrix(), color};
  outline.box(_impl->size);
}

float PhReflectionProbeComponent3d::pick(const PhPickContext &context) const {
  return node() ? context.hitMarker(originOf(node()->worldMatrix()),
                                    kGizmoRadiusPx)
                : -1.0f;
}
bool PhReflectionProbeComponent3d::pickRect(
    const PhRectPickContext &context) const {
  return node() && context.containsPoint(originOf(node()->worldMatrix()));
}

uint32_t PhReflectionProbeComponent3d::cullingMask() const {
  return _impl->cullingMask;
}

void PhReflectionProbeComponent3d::setCullingMask(uint32_t layers) {
  if (_impl->cullingMask == layers)
    return;
  _impl->cullingMask = layers;
  _impl->isAsked = true;
  notifyPropertyChanged("cullingMask");
}

uint32_t PhReflectionProbeComponent3d::affects() const {
  return _impl->affects;
}

void PhReflectionProbeComponent3d::setAffects(uint32_t layers) {
  if (_impl->affects == layers)
    return;
  _impl->affects = layers;
  notifyPropertyChanged("affects");
}

PH_REGISTRATION {
  PhEnum<PhReflectionUpdate>("ReflectionUpdate")
      .module("Scene3d")
      .value("EveryStep", PhReflectionUpdate::EveryStep)
      .value("Still", PhReflectionUpdate::Still);

  using C = PhReflectionProbeComponent3d;
  PhType<C>("ReflectionProbeComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Reflection Probe")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .typeMeta(PhMeta::Description,
                "Sees the scene all round from where it is, and has what is "
                "about it reflect that: a mirror ball shows the room and who "
                "walks through it. For Open PBR materials, and shader graphs "
                "that are lit.")
      .property("size", &C::size, &C::setSize)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "The area whose things reflect it: those with their middle in it. "
            "Those on its own node and under it always do. Where areas "
            "overlap the smallest is taken.")
      .property("fitsRoom", &C::fitsRoom, &C::setFitsRoom)
      .meta(PhMeta::Description,
            "The area is a room, with its walls where the area ends: a "
            "reflection is then right near a wall too, as on a shining floor.")
      .property("hidesNode", &C::hidesNode, &C::setHidesNode)
      .meta(PhMeta::Description,
            "Leaves the node it is on, and what is under it, out of what it "
            "sees: the ball it is put on would be all there is.")
      .property("cullingMask", &PhReflectionProbeComponent3d::cullingMask,
                &PhReflectionProbeComponent3d::setCullingMask)
      .meta(PhMeta::Description,
            "Which nodes it sees, by their Layer, a bit each, and the sky and "
            "the fog too.")
      .property("affects", &PhReflectionProbeComponent3d::affects,
                &PhReflectionProbeComponent3d::setAffects)
      .meta(
          PhMeta::Description,
          "Which nodes reflect it, by their Layer, a bit each. The others take "
          "the next one, or the environment.")
      .property("update", &C::update, &C::setUpdate)
      .meta(PhMeta::Description,
            "Every Step has what moves move in the reflection, and draws the "
            "scene six times more. Still looks as the scene begins, and when "
            "told to by capture.")
      .property("intensity", &C::intensity, &C::setIntensity)
      .property("faceSize", &C::faceSize, &C::setFaceSize)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Description,
            "Of each of the six pictures: how sharp a mirror shows it.")
      .method("capture", &C::capture)
      .meta(PhMeta::Description, "Has a Still one look again.");
}
