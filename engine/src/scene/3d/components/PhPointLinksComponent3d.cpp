#include "scene/3d/components/PhPointLinksComponent3d.hpp"

#include "PhEngine.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPointLinks.hpp"
#include "resource/3d/PhPointCloudResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhShownPoints3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

struct PhPointLinksComponent3d::Impl {
  PhRef<PhNode3d> source;
  float distance = 0.1f;
  int most = 3;
  bool sourceColor = true;
  float width = 0.002f;
  PhColor color{1.0f, 1.0f, 1.0f, 0.5f};
  float brightness = 1.0f;
  PhParticleBlend blend = PhParticleBlend::Additive;
  PhStatus status;

  PhPointLinks links;
  // What is the same however they are seen.
  PhPointLinks::View view() const;
  PhMatrix4f toWorld = PhMatrix4f::Identity();
  // What they were found among: held, or another's buffer could come to lie
  // where this one's was.
  struct Found {
    std::shared_ptr<PhGpuBuffer> points;
    uint32_t count = 0;
    float distance = 0.0f;
    int most = 0;
    bool colored = false;
    bool operator==(const Found &) const = default;
  };
  std::optional<Found> found;

  bool find(const PhPointCloudResource::Draw &points, float reach);
};

PhPointLinks::View PhPointLinksComponent3d::Impl::view() const {
  PhPointLinks::View view;
  view.model = toWorld;
  view.width = width;
  view.tint = color;
  view.brightness = brightness;
  view.additive = blend == PhParticleBlend::Additive;
  return view;
}

bool PhPointLinksComponent3d::Impl::find(
    const PhPointCloudResource::Draw &points, float reach) {
  Found wanted{points.buffer, points.count, reach, most, sourceColor};
  if (found == wanted)
    return true;
  found.reset();
  links.clear();
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  const auto commands = server && server->device()
                            ? server->device()->acquireCommandBuffer()
                            : nullptr;
  if (!commands)
    return false;
  PhPointLinks::Finding finding;
  finding.points = points.buffer.get();
  finding.layout = points.layout;
  finding.count = points.count;
  finding.distance = reach;
  finding.most = most;
  finding.colored = sourceColor;
  const bool made = links.find(*commands, finding);
  if (!commands->submit(false) || !made) {
    links.clear();
    return false;
  }
  found = std::move(wanted);
  return true;
}

PhPointLinksComponent3d::PhPointLinksComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}
PhPointLinksComponent3d::~PhPointLinksComponent3d() = default;

PhRef<PhNode3d> PhPointLinksComponent3d::source() const {
  return _impl->source;
}
void PhPointLinksComponent3d::setSource(PhRef<PhNode3d> source) {
  if (_impl->source.get() == source.get())
    return;
  _impl->source = std::move(source);
  notifyPropertyChanged("source");
}

#define PH_LINKS_VALUE(Type, Name, getter, value)                              \
  void PhPointLinksComponent3d::set##Name(Type given) {                        \
    const auto next = value;                                                   \
    if (_impl->getter == next)                                                 \
      return;                                                                  \
    _impl->getter = next;                                                      \
    notifyPropertyChanged(#getter);                                            \
  }                                                                            \
  Type PhPointLinksComponent3d::getter() const { return _impl->getter; }

PH_LINKS_VALUE(float, Distance, distance, std::max(given, 0.0f))
PH_LINKS_VALUE(int, Most, most,
               std::clamp(given, 1, int(PhPointLinks::MostOfEach)))
PH_LINKS_VALUE(bool, SourceColor, sourceColor, given)
PH_LINKS_VALUE(float, Width, width, std::max(given, 0.0f))
PH_LINKS_VALUE(const PhColor &, Color, color, given)
PH_LINKS_VALUE(float, Brightness, brightness, std::max(given, 0.0f))
PH_LINKS_VALUE(PhParticleBlend, Blend, blend, given)
#undef PH_LINKS_VALUE

PhDiagnostic PhPointLinksComponent3d::status() const {
  return _impl->status.get();
}
const PhPointLinks &PhPointLinksComponent3d::links() const {
  return _impl->links;
}

bool PhPointLinksComponent3d::drawsInPass(PhRender3dPass pass) const {
  return pass == PhRender3dPass::Transparent;
}

void PhPointLinksComponent3d::lateUpdateContent() {
  Impl &d = *_impl;
  PhNode3d *owner = d.source.get();
  if (!owner)
    owner = node();
  if (!owner)
    return;
  const auto shown = PhShownPoints3d::of(*owner);
  d.toWorld = shown.toWorld;
  PhPointCloudResource::Draw points;
  if (shown.cloud)
    points = shown.cloud->takeDraw();
  // In the points' own space, which may be of another size.
  const float scale = std::cbrt(
      std::abs(d.toWorld.toEigen().topLeftCorner<3, 3>().determinant()));
  bool made = true;
  if (points.count > 0 && scale > 0.0f && d.distance > 0.0f) {
    made = d.find(points, d.distance / scale);
  } else {
    d.links.clear();
    d.found.reset();
  }

  // ⚠️ Not how many: another status is a change, and a live cloud has another
  // count every time.
  if (!made)
    d.status.error("The GPU could not find the lines.");
  else if (!shown.cloud)
    d.status.info(d.source ? "The source shows no point cloud."
                           : "Add a point cloud or a sensor to this node, or "
                             "choose the node that has one.");
  else if (points.count > PhPointLinks::MostPoints)
    d.status.warning("Too many points: only the first 500,000 have lines.");
  else
    d.status.ok("Ready");
}

void PhPointLinksComponent3d::render3d(const PhRender3dContext &context) {
  const Impl &d = *_impl;
  if (context.pass != PhRender3dPass::Transparent || d.links.isEmpty())
    return;
  PhPointLinks::View view = d.view();
  view.sampleCount = context.sampleCount;
  view.viewProjection = context.viewProjection;
  view.cameraPosition = context.cameraPosition;
  view.viewportHeight = context.viewportHeight;
  view.fog = context.fog;
  d.links.draw(context.commandBuffer, view);
}

void PhPointLinksComponent3d::renderDepth3d(
    const PhDepthRender3dContext &context) {
  const Impl &d = *_impl;
  if (!context.forMarks || d.links.isEmpty())
    return;
  PhPointLinks::View view = d.view();
  view.colorFormat = PhGpuTextureFormat::R8;
  view.viewProjection = context.viewProjection;
  view.cameraPosition = context.cameraPosition;
  view.viewportHeight = context.height;
  view.fog = context.fog;
  view.mark = context.picture;
  d.links.draw(context.commandBuffer, view);
}

void PhPointLinksComponent3d::onStop() {
  _impl->links.release();
  _impl->found.reset();
  PhComponent3d::onStop();
}

PH_REGISTRATION {
  using C = PhPointLinksComponent3d;
  PhType<C>("PointLinksComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Point Links")
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::Description,
                "Draws lines between the points of a point cloud or a sensor "
                "that are near one another.")
      .readOnlyProperty("status", &C::status)
      .meta(PhMeta::Description, "What is missing.")
      .property("source", &C::source, &C::setSource)
      .meta(PhMeta::Description,
            "The node whose point cloud or sensor to draw them for. Without "
            "one, this node's.")
      .property("distance", &C::distance, &C::setDistance)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How near two points are for a line between them. It fades out up "
            "to there. Finding them takes the GPU longer the more points there "
            "are within it: keep it to a few neighbours.")
      .property("most", &C::most, &C::setMost)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, PhPointLinks::MostOfEach)
      .meta(PhMeta::Description,
            "How many lines each point has at most to those that come after it "
            "in the cloud: to the nearest.")
      .property("width", &C::width, &C::setWidth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How wide the lines are. One thinner than the picture can show is "
            "fainter instead.")
      .property("sourceColor", &C::sourceColor, &C::setSourceColor)
      .meta(PhMeta::Description,
            "They go from the colour of the one point to the other's, times "
            "Color.")
      .property("color", &C::color, &C::setColor)
      .meta(PhMeta::Description,
            "Their colour, the alpha how much there is of a line between two "
            "points in one place.")
      .property("brightness", &C::brightness, &C::setBrightness)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description, "A factor on the light. Above 1 is brighter "
                                 "than white, which Bloom makes glow.")
      .property("blend", &C::blend, &C::setBlend)
      .meta(PhMeta::Description, "Additive adds their light, Alpha covers what "
                                 "is behind.");
}
