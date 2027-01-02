#include "PhEngine.hpp"
#include "core/PhShowClock.hpp"
#include "core/PhStepProfile.hpp"
#include "core/PhViewOccluders.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuSettings.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhCubeFace.hpp"
#include "math/PhViewSides.hpp"
#include "render/PhLensWarp.hpp"
#include "render/PhMeshMotion.hpp"
#include "render/PhMotionPicture.hpp"
#include "render/PhPictureSample.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhScreenPasses.hpp"
#include "render/PhScreenReflections.hpp"
#include "render/PhStereoPicture.hpp"
#include "render/PhTemporalAntialias.hpp"
#include "render/PhUvPicture.hpp"
#include "render/PhViewLines.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"
#include "resource/texture/PhRenderTextureResource.hpp"
#include "scene/3d/PhDrawnVolume3d.hpp"
#include "scene/3d/PhLightSource3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhPostEffect3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhScene3dImpl.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhEnvironmentComponent3d.hpp"
#include "scene/3d/components/PhFogComponent3d.hpp"
#include "scene/3d/components/PhLightComponent3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/3d/components/PhPanoramicCameraComponent3d.hpp"
#include "scene/3d/components/PhPanoramicProjectorComponent3d.hpp"
#include "scene/3d/components/PhParticleComponent3d.hpp"
#include "scene/3d/components/PhProjectorComponent3d.hpp"
#include "scene/3d/components/PhReflectionProbeComponent3d.hpp"
#include "scene/3d/components/PhTransformGizmoComponent3d.hpp"
#include "scene/3d/components/PhUvCameraComponent3d.hpp"
#include "scene/3d/components/PhVisibleRangeComponent3d.hpp"
#include "scene/PhCameraFeed.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhSceneObjectDirectory.hpp"
#include "settings/PhSettingsServer.hpp"
#include "video/PhVideoFrame.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iterator>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>

// One frame of this scene: walk the tree to find what lights it, what it
// projects and what looks at it, bake the maps those need, then draw. The tree
// is only read here -- every result leaves as a plain description
// (PhFrameLighting, PhEnvironmentRenderData) that the renderer and the
// materials can use without knowing a node exists.

namespace {

// Linear and premultiplied, as everything in a scene target is.
PhColor inScene(const PhColor &authored) {
  return {std::pow(authored.r, 2.2f) * authored.a,
          std::pow(authored.g, 2.2f) * authored.a,
          std::pow(authored.b, 2.2f) * authored.a, authored.a};
}

// PhRender3dContext::meshError, as the person has it.
float meshErrorSet() {
  const auto *settings = PhSettingsServer::section<PhGpuSettings>();
  return settings ? settings->meshError : 1.0f;
}

bool cullsHidden() {
  const auto *settings = PhSettingsServer::section<PhGpuSettings>();
  return !settings || settings->occlusionCulling;
}

// `tiles` is where prepareLightMaps put each projector's occlusion map. A
// projector with no entry got no tile -- the atlas was full -- and is dropped
// rather than left reading whatever else is in that corner of the texture.
void collectProjectors(
    const std::vector<PhLightSource3d *> &sources,
    const std::unordered_map<const PhProjectorComponent3d *, PhVector3f> &tiles,
    const std::unordered_map<const PhPanoramicProjectorComponent3d *,
                             PhVector3f> &panoramicTiles,
    std::vector<PhProjectorRenderData> &out) {
  for (PhLightSource3d *source : sources) {
    PhProjectorRenderData data;
    if (auto *projector = dynamic_cast<PhProjectorComponent3d *>(source)) {
      const auto tile = tiles.find(projector);
      if (tile == tiles.end() || !projector->getRenderData(data))
        continue;
      data.occlusionTile = tile->second;
    } else if (auto *panoramic =
                   dynamic_cast<PhPanoramicProjectorComponent3d *>(source)) {
      // One that covers every direction draws in the same pass; what it is is a
      // different shape, not a different kind of drawing.
      const auto tile = panoramicTiles.find(panoramic);
      if (tile == panoramicTiles.end() || !panoramic->getRenderData(data))
        continue;
      data.occlusionTile = tile->second;
    } else {
      continue;
    }
    data.affects = source->affects();
    out.push_back(data);
  }
}

// The components of a kind that take part, in document order.
template <typename T>
std::vector<T *> componentsIn(const PhScene3d &scene,
                              const PhSceneWalks3d::Roster &roster,
                              PhScene3dRenderMode mode) {
  std::vector<T *> in;
  for (T *each : *roster.all<T>(scene))
    if (PhSceneWalks3d::isIn(*each, mode == PhScene3dRenderMode::Editor))
      in.push_back(each);
  return in;
}

// The smoke that is in the way of lights.
std::vector<PhSmokeCaster> smokeIn(const PhScene3d &scene,
                                   const PhSceneWalks3d::Roster &roster,
                                   PhScene3dRenderMode mode) {
  std::vector<PhSmokeCaster> in;
  for (const auto *field : componentsIn<PhDrawnVolume3d>(scene, roster, mode))
    if (auto smoke = field->shadowCaster())
      in.push_back(std::move(*smoke));
  return in;
}

// Every source that lights the scene, lamps and projectors alike, and the
// decals after them, in document order but for their sortingOrder. One list, so
// the index a source has here is the index its light has in the frame's
// lighting and the tile it was given in the atlas.
std::vector<PhLightSource3d *>
lightSourcesIn(const PhScene3d &scene, const PhSceneWalks3d::Roster &roster,
               PhScene3dRenderMode mode) {
  auto in = componentsIn<PhLightSource3d>(scene, roster, mode);
  std::ranges::stable_sort(in, {}, [](const PhLightSource3d *source) {
    return std::pair(source->isDecal(), source->sortingOrder());
  });
  return in;
}

// A decal lights nothing.
bool hasLight(const std::vector<PhLightRenderData> &lights) {
  return std::ranges::any_of(lights, [](const PhLightRenderData &light) {
    return light.kind != PhLightKind::Decal;
  });
}

// A scene with no light at all would render black, which is never what the
// author is looking at -- an unlit scene is one nobody has lit yet, not one
// deliberately lit to nothing. Every DCC viewport answers this the same way:
// light it from the camera until the scene says otherwise. Adding any light
// replaces this entirely.
// The camera's forward axis, taken from its node: the same +Z column the light
// gizmo and PhLightComponent3d::getRenderData use, so a headlight aims the way
// a light parented to the camera would. Recovering it from the view matrix
// would have to undo the z-flip getGpuViewMatrix applies, and a sign error
// there points the default light backwards and renders black.
PhVector3f cameraForwardAxis(const PhCameraComponent3d &camera) {
  auto *node = camera.node();
  if (!node)
    return PhVector3f(0.0f, 0.0f, 1.0f);
  const PhMatrix4f world = node->worldMatrix();
  PhVector3f forward(world(0, 2), world(1, 2), world(2, 2));
  if (forward.squaredNorm() < 1e-12f)
    return PhVector3f(0.0f, 0.0f, 1.0f);
  return forward.normalized();
}

PhLightRenderData defaultHeadlight(const PhVector3f &cameraPosition,
                                   const PhVector3f &cameraForward) {
  PhLightRenderData light;
  light.kind = PhLightKind::Directional;
  // Tilted off the view axis so curved surfaces still show a terminator; a
  // light exactly along the view flattens everything it hits.
  light.direction =
      (cameraForward + PhVector3f(0.25f, -0.4f, 0.0f)).normalized();
  light.position = cameraPosition;
  light.color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  light.intensity = 2.5f;
  return light;
}

// How long the edges of a mesh are to be in a picture, in pixels, for them to
// be told apart.
constexpr float kEdgesApart = 6.0f;

// What lights a view that does not show the scene's own light: a lamp over the
// shoulder of whoever looks, and a weak one from the other side, so that sides
// turned away differ too. With the light from all round they come to about 1,
// for the colours to be those chosen.
const PhColor kStudioAmbient(0.26f, 0.27f, 0.29f, 1.0f);
std::array<PhLightRenderData, 2> studioLights(const PhVector3f &forward,
                                              const PhVector3f &right,
                                              const PhVector3f &up) {
  PhLightRenderData key;
  key.kind = PhLightKind::Directional;
  key.direction = (forward + right * 0.45f - up * 0.6f).normalized();
  key.intensity = 0.75f;
  PhLightRenderData fill = key;
  fill.direction = (forward * 0.4f - right + up * 0.5f).normalized();
  fill.intensity = 0.2f;
  return {key, fill};
}

// One turned down to nothing is there still: a scene fades to black.
bool hasLamp(const std::vector<PhLightSource3d *> &sources) {
  return std::ranges::any_of(sources, [](const PhLightSource3d *source) {
    return dynamic_cast<const PhLightComponent3d *>(source) != nullptr;
  });
}

// What `sources` light it with: every one of the scene, lamps and projectors
// alike, in document order. One list, so the index a source has there is the
// index its light has in the frame's lighting and the tile it was given in the
// atlas. Whether there is a lamp among them.
bool collectLights(const std::vector<PhLightSource3d *> &sources,
                   const PhVector3f &cameraPosition,
                   const PhVector3f &cameraForward,
                   std::vector<PhLightRenderData> &out) {
  for (auto *source : sources) {
    if (out.size() >= PhFrameLighting::MaxLights)
      break;
    PhLightRenderData data;
    if (source->getLightData(data)) {
      data.affects = source->affects();
      out.push_back(data);
    }
  }

  const bool lamp = hasLamp(sources);
  if (!hasLight(out) && !lamp)
    out.push_back(defaultHeadlight(cameraPosition, cameraForward));
  return lamp;
}

// Attach the maps prepareLightMaps rendered to the sources they belong to. Both
// walk the one list of light sources in the same order, so the index is the
// link -- a source's place among the frame's lights is what identifies it.
void applyLightMaps(const std::vector<PhScene3dShadowAssignment> &shadows,
                    const std::vector<PhScene3dCookieAssignment> &cookies,
                    std::vector<PhLightRenderData> &lights) {
  for (const auto &assignment : shadows) {
    if (assignment.lightIndex >= lights.size())
      continue;
    PhLightRenderData &light = lights[assignment.lightIndex];
    light.castsShadows = true;
    light.shadowViewProjection = assignment.viewProjection;
    light.shadowTile =
        PhVector3f(assignment.tileU, assignment.tileV, assignment.tileExtent);
    light.smoke = assignment.smoke;
    light.particles = assignment.particles;
  }
  for (const auto &assignment : cookies) {
    if (assignment.lightIndex >= lights.size())
      continue;
    PhLightRenderData &light = lights[assignment.lightIndex];
    light.hasCookie = assignment.isThere;
    light.cookieTile = assignment.tile;
    light.cookieLinear = assignment.linear;
    light.decal.normalTile = assignment.details[0];
    light.decal.surfaceTile = assignment.details[1];
  }
}

// What a scene has one of, or null: its environment, its fog. First one in
// document order wins: each is the whole surroundings, so a second would have
// to mean something the renderer has no way to express.
template <typename T>
T *findFirst(const PhScene3d &scene, const PhSceneWalks3d::Roster &roster,
             PhScene3dRenderMode mode) {
  for (T *each : *roster.all<T>(scene))
    if (PhSceneWalks3d::isIn(*each, mode == PhScene3dRenderMode::Editor))
      return each;
  return nullptr;
}

// What light with a unit is multiplied by for whoever has no exposure of its
// own: a panorama, a probe, or whoever edits the scene, who is to see it as its
// camera does.
float exposureOf(const PhScene3d &scene, const PhSceneWalks3d::Roster &roster) {
  const PhCameraComponent3d *camera = scene.runtimeCamera();
  if (!camera)
    camera = findFirst<PhCameraComponent3d>(scene, roster,
                                            PhScene3dRenderMode::Runtime);
  return camera ? camera->exposureScale() : 1.0f;
}

// What the settings come to for one camera, by the thin lens: a point at `d`
// metres is spread by f / (2 N) * f / (D - f) * (1 - D / d) on the sensor.
std::optional<PhFocus> focusOf(const PhDepthOfFieldSettings &settings,
                               const PhCameraComponent3d &camera,
                               const PhMatrix4f &viewProjection,
                               const PhVector3f &eye, const PhVector3f &ahead,
                               float viewHeight) {
  const PhMatrix4f projection = camera.projectionMatrix();
  // Every line of a view without perspective goes the same way: no lens.
  if (projection(3, 3) != 0.0f)
    return std::nullopt;
  float metres = settings.distance;
  float aperture = settings.aperture;
  if (settings.useLens && camera.focusDistance() > 0.0f)
    metres = camera.focusDistance();
  if (settings.useLens && camera.aperture() > 0.0f)
    aperture = camera.aperture();
  if (settings.point)
    metres = (*settings.point - eye).dot(ahead);

  const float halfPicture = 1.0f / std::abs(projection(1, 1));
  const float focal = settings.sensorHeight * 0.0005f / halfPicture;
  // Nothing nearer than the focal length can be sharp.
  metres = std::max(metres, focal * 1.01f);

  // The view may show more than the camera sees, or less (a lens that bends, a
  // target of another shape), so a pixel's size is its own: what one step up
  // adds, without the lens shift, which is along the way ahead.
  const Eigen::Vector3f up =
      viewProjection.toEigen().row(1).head<3>().transpose();
  const Eigen::Vector3f forward = ahead.toEigen();
  const float pixels =
      (up - forward * up.dot(forward)).norm() * viewHeight * 0.5f;

  PhFocus focus;
  focus.metres = metres;
  focus.farRadius =
      focal / (2.0f * std::max(aperture, 0.01f) * (metres - focal)) * pixels;
  focus.maxRadius = settings.maxBlur * 2.0f * halfPicture * pixels;
  focus.aspect = settings.bokehAspect;
  return focus;
}

// A camera that turned further than this between two pictures did not turn: it
// is another shot.
constexpr float kCutCosine = 0.7f;
// Nor did one that was not looked through for so long, in seconds.
constexpr double kLongestStep = 0.5;
// How many pictures it takes until what goes by the ones before has settled,
// and the seconds from one to the next.
constexpr int kSettling = 16;
constexpr double kSettlingStep = 1.0 / 120.0;

// The way what sees by `matrix` looks.
Eigen::Vector3f aheadOf(const PhMatrix4f &matrix) {
  const Eigen::Vector3f along = matrix.toEigen().row(3).head<3>();
  return along.squaredNorm() > 1e-12f
             ? Eigen::Vector3f(along.normalized())
             : Eigen::Vector3f(
                   matrix.toEigen().row(2).head<3>().transpose().normalized());
}

// Whether `effects` make a picture up from the ones before it too.
bool goByPictures(const PhPostEffects &effects) {
  return effects.reflections || effects.bounces ||
         (effects.temporal && !PhPictureSample::current());
}

// What a picture that stands alone, and those drawn for it, are known by.
constexpr const char *kAlone = "alone";

// Whether `camera` has no pictures to go on from at `time`, and `effects` go by
// them.
bool beginsAnew(
    const PhPostEffects &effects,
    const std::unordered_map<std::string, PhScene3dCameraTrack> &tracks,
    const PhCameraComponent3d &camera, double time) {
  if (!goByPictures(effects))
    return false;
  // With two eyes it has a track for each.
  for (const auto &[name, track] : tracks)
    if (name.starts_with(camera.id()) && time >= track.time &&
        time - track.time <= kLongestStep &&
        aheadOf(camera.viewProjectionMatrix())
                .dot(aheadOf(track.viewProjection)) >= kCutCosine)
      return false;
  return true;
}

// How what sees by `now`, known by `name`, moved up to `time`, for a view of it
// drawn with `viewProjection`. ⚠️ A step is drawn several times, for its views
// and its outputs: each sees the movement since the step before, not since the
// last drawing.
PhViewMotion
motionOf(const PhMotionBlurSettings *blur,
         std::unordered_map<std::string, PhScene3dCameraTrack> &tracks,
         const std::string &name, const PhMatrix4f &now, double time,
         double frameSeconds, const PhMatrix4f &viewProjection,
         const PhVector3f &eye, float viewHeight) {
  std::erase_if(tracks, [&](const auto &entry) {
    return std::abs(time - entry.second.time) > kLongestStep;
  });
  const auto [entry, added] = tracks.try_emplace(name);
  PhScene3dCameraTrack &track = entry->second;
  if (added || time < track.time) {
    track = {};
  } else if (time > track.time) {
    track.previous = track.viewProjection;
    track.previousTime = track.time;
    track.moving = true;
    ++track.steps;
  }
  track.time = time;
  track.viewProjection = now;
  PhViewMotion unknown;
  unknown.isKnown = false;
  if (!track.moving)
    return unknown;

  if (aheadOf(now).dot(aheadOf(track.previous)) < kCutCosine)
    return unknown;

  // This view is the camera's own picture cropped or widened, by the same now
  // as then.
  const Eigen::Matrix4d shown = viewProjection.toEigen().cast<double>() *
                                now.toEigen().cast<double>().inverse();
  if (!shown.allFinite())
    return unknown;
  PhViewMotion motion;
  motion.viewProjection = viewProjection;
  motion.eye = eye;
  motion.isCameras = now.toEigen() != track.previous.toEigen();
  motion.previousTime = track.previousTime;
  motion.previous = PhMatrix4f(Eigen::Matrix4f(
      (shown * track.previous.toEigen().cast<double>()).cast<float>()));
  if (!blur)
    return motion;
  // A step that took longer than a frame moved further than one is open for.
  motion.share = static_cast<float>(blur->shutterAngle / 360.0 * frameSeconds /
                                    (time - track.previousTime));
  motion.maxRadius = blur->maxBlur * 0.5f * viewHeight;
  return motion;
}

} // namespace

// The scene's lamps, from the same traversal the frame's lighting is
// collected with: one walk honouring active nodes, enabled components and
// editor-only flags, rather than two that can come to differ.
std::vector<PhLightComponent3d *> PhScene3d::lights() const {
  // Lamps only: this is the scene's light list, and a projector is reported by
  // whatever asks about projectors.
  std::vector<PhLightComponent3d *> lights;
  for (auto *source :
       lightSourcesIn(*this, _impl->roster, PhScene3dRenderMode::Runtime))
    if (auto *light = dynamic_cast<PhLightComponent3d *>(source))
      lights.push_back(light);
  return lights;
}

namespace {

// The scene that `node` is the root of, or null.
const PhScene3d *sceneOf(const PhNode3d *root) {
  return root && !root->parent()
             ? dynamic_cast<const PhScene3d *>(root->scene())
             : nullptr;
}

// `visit(component)` for each component under `root` that is in one of
// `layers`.
template <typename Visit>
void eachToDraw(PhNode3d *root, bool editor, uint32_t layers,
                const std::optional<PhVector3f> &eye, const PhNode3d *without,
                const Visit &visit) {
  PhSceneWalks3d::eachShown(root, [&](PhNode3d &node, uint32_t in) {
    if (&node == without || (!editor && node.hasFlag(PhNodeFlag::EditorOnly)) ||
        (eye && !PhVisibleRangeComponent3d::shows(node, *eye)))
      return false;
    if (in & layers)
      PhSceneWalks3d::eachEnabledOn(node, [&](PhComponent3d &component) {
        if (editor || !component.hasFlag(PhComponentFlag::EditorOnly))
          visit(component);
      });
    return true;
  });
}

// What `context`'s pass draws, in its order; `without` a node and what is under
// it, and, with `sides`, what is past those or hidden by the context's
// occluders. All of a scene from the `list` of it.
std::vector<PhDrawList3d::Shown> drawnComponents(
    PhDrawList3d &list, PhNode3d *node, const PhRender3dContext &context,
    const PhNode3d *without = nullptr, const PhViewSides *sides = nullptr) {
  const bool editor = context.mode == PhRender3dMode::Editor;
  const bool blends = context.pass == PhRender3dPass::Transparent;
  const PhViewOccluders *const occluders = sides ? context.occluders : nullptr;
  const auto isDrawn = [&](PhDrawList3d::Shown &each) {
    const PhComponent3d &component = *each.component;
    if (!component.drawsInPass(context.pass) ||
        (context.onlyScattering && !component.scattersLight()))
      return false;
    if (sides)
      if (const PhAABB bounds = component.drawnBounds();
          !sides->mayShow(bounds) || (occluders && occluders->hides(bounds)))
        return false;
    if (blends) {
      each.transparentOrder = component.transparentOrder();
      each.replacesWhatIsBehind = component.replacesWhatIsBehind();
      each.readsSceneDepth = component.readsSceneDepth();
      each.readsSceneColor = component.readsSceneColor();
    }
    return true;
  };
  std::vector<PhDrawList3d::Shown> drawn;
  if (const PhScene3d *scene = without ? nullptr : sceneOf(node)) {
    drawn = list.inPass(*scene, context.pass,
                        {editor, context.layers, sides, occluders,
                         context.eye ? &*context.eye : nullptr,
                         context.pass == PhRender3dPass::Opaque && sides},
                        context.onlyScattering);
    std::erase_if(drawn, [&](PhDrawList3d::Shown &each) {
      return each.isAsked && !isDrawn(each);
    });
  } else {
    eachToDraw(node, editor, context.layers, context.eye, without,
               [&](PhComponent3d &component) {
                 PhDrawList3d::Shown each;
                 each.component = &component;
                 each.isAsked = true;
                 if (isDrawn(each))
                   drawn.push_back(each);
               });
  }
  if (blends)
    std::ranges::stable_sort(drawn, {}, [](const PhDrawList3d::Shown &each) {
      return std::pair(each.transparentOrder, !each.replacesWhatIsBehind);
    });
  return drawn;
}

// What hides others in `context`'s picture, of the walls and the like in it, as
// they are drawn; null where that is nothing.
std::unique_ptr<const PhViewOccluders>
occludersIn(PhDrawList3d &list, const PhScene3d &scene,
            const PhRender3dContext &context, const PhViewSides &sides) {
  // Of the picture, and of triangles in all: with less or more, it is quicker
  // to draw what is behind. The finer one is, the more it has to cover: the
  // most a mesh may have is for a fifth of the picture.
  constexpr float kLeastShare = 0.02f;
  constexpr float kTrianglesToAll = 5.0f * PhMesh3dResource::kMostOccluding;
  constexpr uint32_t kMostTriangles = 2 * PhMesh3dResource::kMostOccluding;
  auto made = std::make_unique<PhViewOccluders>(
      context.viewProjection, context.viewportWidth, context.viewportHeight);
  uint32_t triangles = 0;
  const auto solid =
      list.solid(scene,
                 {context.mode == PhRender3dMode::Editor, context.layers,
                  &sides, nullptr, context.eye ? &*context.eye : nullptr},
                 context.viewProjection, kLeastShare);
  for (const PhDrawList3d::Shown &each : solid) {
    const PhPlacedMesh3d &placed = each.mesh;
    const PhMatrix4f transform = context.viewProjection * placed.world;
    const PhMesh3dResource::View view =
        placed.mesh->viewSeen(transform, context.viewportWidth,
                              context.viewportHeight, context.meshError);
    const PhMesh3d &mesh = view.mesh();
    const uint32_t own = mesh.indexCount() / 3;
    if (own > PhMesh3dResource::kMostOccluding ||
        static_cast<float>(own) > each.share * kTrianglesToAll ||
        triangles + own > kMostTriangles || view.isGpuWritten() ||
        mesh.topology() != PhMesh3d::Topology::Triangles ||
        mesh.vertexData().empty() || mesh.indexData().empty())
      continue;
    std::span<const uint32_t> indices(
        reinterpret_cast<const uint32_t *>(mesh.indexData().data()),
        mesh.indexCount());
    // One of several parts has several materials, or slots without any.
    if (!mesh.subMeshes().empty()) {
      const auto &part = mesh.subMeshes().front();
      if (mesh.subMeshes().size() > 1 || part.materialSlotIndex != 0 ||
          part.vertexOffset != 0 || part.firstIndex > indices.size())
        continue;
      indices = indices.subspan(part.firstIndex)
                    .first(std::min<size_t>(part.indexCount,
                                            indices.size() - part.firstIndex));
    }
    using Faces = PhViewOccluders::Faces;
    made->add(mesh.vertices(), indices, placed.world,
              placed.material->doubleSided()      ? Faces::Both
              : placed.world.determinant() < 0.0f ? Faces::Back
                                                  : Faces::Front);
    triangles += own;
  }
  if (triangles == 0)
    return nullptr;
  made->draw();
  return made->isEmpty() ? nullptr : std::move(made);
}

} // namespace

namespace {

// How near and how far a Reflection Probe sees, in metres.
constexpr float kProbeNear = 0.05f;
constexpr float kProbeFar = 1000.0f;

// Where the middle of what a component draws is.
PhVector3f middleOf(const PhComponent3d &component) {
  const PhNode3d &node = *component.node();
  const PhMatrix4f world = node.worldMatrix();
  PhAABB box;
  if (const auto *mesh = node.getComponent<PhMeshComponent3d>();
      mesh && mesh->isEnabled())
    if (const auto *shown = mesh->renderMesh())
      box = shown->localBounds().transformed(world);
  if (!box.isValid())
    box = component.worldBounds();
  if (!box.isValid())
    return {world(0, 3), world(1, 3), world(2, 3)};
  return PhVector3f((box.min + box.max) * 0.5f);
}

// Of `probes`, a scene's, the one that `component`, in `layers`, reflects; null
// for none.
template <typename Probe>
const Probe *probeFor(const std::vector<Probe> &probes,
                      const PhComponent3d &component, uint32_t layers) {
  if (probes.empty())
    return nullptr;
  for (const PhNode3d *on = component.node(); on; on = on->parent())
    for (const Probe &each : probes)
      if (each.probe->node() == on && (each.probe->affects() & layers))
        return &each;
  const PhVector3f middle = middleOf(component);
  const Probe *nearest = nullptr;
  float smallest = std::numeric_limits<float>::max();
  for (const Probe &each : probes)
    if ((each.probe->affects() & layers) && each.probe->volume() < smallest &&
        each.probe->contains(middle)) {
      smallest = each.probe->volume();
      nearest = &each;
    }
  return nearest;
}

} // namespace

PhAABB PhScene3d::computeWorldBounds() const {
  std::vector<const PhMeshComponent3d *> meshes;
  std::vector<const PhComponent3d *> asked;
  PhAABB bounds = _impl->drawList.meshBounds(*this, meshes, asked);
  const auto take = [&](const PhAABB &box) {
    if (!box.isValid())
      return;
    bounds.expand(box.min);
    bounds.expand(box.max);
  };
  for (const PhMeshComponent3d *each : meshes)
    if (const auto *shown = each->renderMesh())
      take(shown->localBounds().transformed(each->node()->worldMatrix()));
  for (const PhComponent3d *each : asked)
    take(each->worldBounds());
  return bounds;
}

// How the baker draws this scene into a depth tile. Short-lived: it holds the
// scene only for the one bake call it is passed to.
class PhScene3d::DepthGeometry : public PhDepthDrawSink {
public:
  DepthGeometry(PhScene3d &scene, PhScene3dRenderMode mode)
      : _scene(scene), _mode(mode) {}

  void collectCasters(const PhMatrix4f &viewProjection, uint32_t layers,
                      std::vector<PhDepthCaster> &out) override {
    // Once for all of the maps.
    if (!_isGathered)
      gather();
    const PhViewSides sides(viewProjection);
    for (size_t i = 0; i < _casters.size(); ++i)
      if ((_casters[i].layers & layers) && sides.mayShow(_casters[i].bounds))
        out.push_back({_casters[i].serial, _casters[i].signature,
                       _casters[i].triangles, static_cast<uint32_t>(i)});
  }

  void drawDepth(PhGpuCommandBuffer &commandBuffer,
                 const PhMatrix4f &viewProjection, int size,
                 std::span<const PhDepthCaster> casters) override {
    const PhRender3dMode depthMode = _mode == PhScene3dRenderMode::Editor
                                         ? PhRender3dMode::Editor
                                         : PhRender3dMode::Runtime;
    PhDepthRender3dContext ctx{commandBuffer, viewProjection, depthMode,
                               _scene.contentTime()};
    ctx.width = ctx.height = static_cast<float>(size);
    // What is off by more than that may put itself in the shade.
    ctx.meshError = std::min(meshErrorSet(), 0.5f);
    ctx.cutsMeshes = true;
    PhMeshDepthBatch3d batch;
    for (const PhDepthCaster &each : casters) {
      const PhDrawList3d::Caster &caster = _casters[each.index];
      PhStepProfile::Work work(*caster.component, PhStepWork::Drawing);
      if (!batch.add(caster.mesh, ctx))
        caster.component->renderDepth3d(ctx);
    }
    batch.flush(ctx);
  }

private:
  void gather() {
    _isGathered = true;
    std::vector<PhVector3f> eyes;
    for (const Impl::Eye &each : _scene._impl->eyes)
      eyes.push_back(each.at);
    _casters = _scene._impl->drawList.casters(
        _scene, _mode == PhScene3dRenderMode::Editor, eyes);
    for (PhDrawList3d::Caster &each : _casters)
      if (each.isAsked) {
        const PhComponent3d &component = *each.component;
        each.signature = component.depthSignature();
        if (!each.signature)
          continue;
        each.serial = component.serial();
        each.triangles = static_cast<uint32_t>(component.depthTriangles());
        each.bounds = component.drawnBounds();
      }
    std::erase_if(_casters, [](const PhDrawList3d::Caster &each) {
      return each.isAsked && !each.signature;
    });
  }

  PhScene3d &_scene;
  PhScene3dRenderMode _mode;
  std::vector<PhDrawList3d::Caster> _casters;
  bool _isGathered = false;
};

void PhScene3d::Impl::noteEye(const std::string &camera, const PhVector3f &at) {
  // One made for a single picture has another id each time.
  const auto known = std::ranges::find_if(eyes, [&](const Eye &each) {
    return each.camera == camera || each.at.toEigen() == at.toEigen();
  });
  if (known != eyes.end())
    *known = {camera, at, lightMapRound};
  else
    eyes.push_back({camera, at, lightMapRound});
}

void PhScene3d::prepareLightMaps(PhGpuCommandBuffer &commandBuffer,
                                 PhScene3dRenderMode mode) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);
  // First of all, in command buffers of their own: the maps baked for them are
  // then there for this one, which is submitted later.
  lookAboutLocked(mode);
  prepareLightMapsLocked(commandBuffer, mode);
}

void PhScene3d::prepareLightMapsLocked(PhGpuCommandBuffer &commandBuffer,
                                       PhScene3dRenderMode mode) {
  _impl->frameShadows.clear();
  _impl->frameCookies.clear();
  _impl->frameProjectorTiles.clear();
  _impl->framePanoramicTiles.clear();
  // Some draw less often than others; but one that is gone sees nothing more.
  constexpr uint64_t kRoundsUnseen = 120;
  ++_impl->lightMapRound;
  std::erase_if(_impl->eyes, [&](const Impl::Eye &each) {
    return _impl->lightMapRound - each.round > kRoundsUnseen;
  });

  // One traversal for every source that lights the scene. A lamp and a
  // projector want the same two things -- a depth map of the scene from where
  // they stand, and somewhere to put the image they project -- so they are
  // collected together and served together.
  const std::vector<PhLightSource3d *> sources =
      lightSourcesIn(*this, _impl->roster, mode);

  // Once there is one that needs a map: it goes through all of the scene.
  std::optional<PhAABB> bounds;

  // Which sources light the scene, decided before anything is allocated so the
  // two passes below agree. A source that does not light still occludes -- a
  // projector shading as a decal is the case -- but its image is its own to
  // sample, so it must not take a tile of the cookie atlas away from a light
  // that has nowhere else to read one from.
  std::vector<bool> lights(sources.size(), false);
  std::vector<size_t> lightIndices(sources.size(), 0);
  std::vector<PhLightMapSource> requests(sources.size());
  std::vector<float> distances(sources.size(), 0.0f);
  {
    size_t next = 0;
    for (size_t i = 0; i < sources.size(); ++i) {
      PhLightRenderData data;
      lights[i] =
          next < PhFrameLighting::MaxLights && sources[i]->getLightData(data);
      requests[i].isSurface = lights[i] && phIsAreaLight(data.kind);
      requests[i].isRound = data.kind == PhLightKind::Disk;
      requests[i].isDecal = lights[i] && data.kind == PhLightKind::Decal;
      lightIndices[i] = lights[i] ? next++ : 0;
      if (lights[i] && !requests[i].isDecal)
        requests[i].throughSmoke = {data.position, data.direction.normalized(),
                                    data.kind == PhLightKind::Directional,
                                    data.range + phLightRim(data)};
    }
  }

  for (size_t i = 0; i < sources.size(); ++i) {
    PhLightSource3d *source = sources[i];
    requests[i].layers = source->affects();
    if (source->wantsDepthMap()) {
      if (!bounds)
        bounds = computeWorldBounds();
      // A source that shines in every direction wants six maps, everything
      // else one. A view it declines to describe ends the run: the baker
      // allocates the ones it is given back to back, so a gap in the middle
      // would misplace every face after it.
      const uint32_t maps = std::max(source->depthMapCount(), 1u);
      for (uint32_t face = 0; face < maps; ++face) {
        PhMatrix4f viewProjection;
        if (!source->getDepthMapMatrix(*bounds, face, viewProjection))
          break;
        requests[i].depthViews.push_back(viewProjection);
      }
      requests[i].depthSize = source->depthMapSize();
      requests[i].cascades = source->depthMapCascades(distances[i]);
    }
    if (lights[i]) {
      requests[i].cookie = source->cookieTexture();
      requests[i].details = source->detailTextures();
    }
  }

  const std::vector<PhSmokeCaster> smokes = smokeIn(*this, _impl->roster, mode);
  std::vector<PhParticleCaster> particles;
  for (auto *each :
       componentsIn<PhParticleComponent3d>(*this, _impl->roster, mode))
    if (auto caster = each->shadowCaster())
      particles.push_back(std::move(*caster));

  std::vector<PhLightMapPlacement> placements;
  DepthGeometry geometry(*this, mode);
  _impl->lightMaps.bake(commandBuffer, requests, geometry, placements, smokes,
                        particles);

  // What the tiles mean is the scene's to say: a lamp reads its map through the
  // frame's lighting, a projector shades in a pass of its own and reads the
  // same atlas from there.
  for (size_t i = 0; i < sources.size(); ++i) {
    PhLightSource3d *source = sources[i];
    const PhLightMapPlacement &placement = placements[i];

    if (placement.hasDepth) {
      if (lights[i]) {
        PhScene3dShadowAssignment assignment;
        assignment.lightIndex = lightIndices[i];
        // How the shading looks a surface up, for a source with one map. A
        // source with six derives each from its own position and reads only
        // the rectangle.
        assignment.viewProjection = placement.depthView;
        assignment.tileU = placement.depthTile.x();
        assignment.tileV = placement.depthTile.y();
        assignment.tileExtent = placement.depthTile.z();
        assignment.cascades = requests[i].cascades;
        assignment.distance = distances[i];
        assignment.size = placement.depthSize;
        assignment.source = i;
        assignment.smoke = placement.smoke;
        assignment.particles = placement.particles;
        _impl->frameShadows.push_back(assignment);
      } else if (auto *panoramic =
                     dynamic_cast<PhPanoramicProjectorComponent3d *>(source)) {
        _impl->framePanoramicTiles[panoramic] = placement.depthTile;
      } else if (auto *projector =
                     dynamic_cast<PhProjectorComponent3d *>(source)) {
        _impl->frameProjectorTiles[projector] = placement.depthTile;
      }
    }

    if (placement.hasCookie || requests[i].isDecal) {
      PhScene3dCookieAssignment assignment;
      assignment.lightIndex = lightIndices[i];
      assignment.isThere = placement.hasCookie;
      assignment.tile = placement.cookieTile;
      assignment.details = placement.detailTiles;
      assignment.linear = placement.cookieLinear;
      _impl->frameCookies.push_back(assignment);
    }
  }
}

bool PhScene3d::hasDecals(PhScene3dRenderMode mode) const {
  return std::ranges::any_of(
      componentsIn<PhLightSource3d>(*this, _impl->roster, mode),
      &PhLightSource3d::isDecal);
}

const PhEnvironmentRenderData *PhScene3d::frameEnvironment() const {
  return _impl->hasFrameEnvironment ? &_impl->frameEnvironment : nullptr;
}

void PhScene3d::gradeView(PhPostProcessChain &chain,
                          const PhPanoramicCameraComponent3d *panorama) const {
  if (_impl->hasFrameEnvironment) {
    chain.setToneMapping(_impl->frameEnvironment.toneMapping);
    chain.setExposure(_impl->frameEnvironment.exposure);
  }
  PhPostEffects effects = _impl->frameEffects;
  if (panorama && effects.lens) {
    effects.lens->vignette = 0.0f;
    effects.lens->chromaticAberration = 0.0f;
  }
  if (panorama && effects.bloom) {
    effects.bloom->flare = 0.0f;
    effects.bloom->streaks = 0.0f;
    effects.bloom->dirt.reset();
  }
  chain.setEffects(std::move(effects));
  chain.setWraps(panorama &&
                 panorama->layout() == PhEnvironmentLayout::Equirectangular);
}

const PhRender3dRequests &PhScene3d::frameRequests() const {
  return _impl->frameRequests;
}

void PhScene3d::prepareEnvironment(PhGpuCommandBuffer &commandBuffer,
                                   PhScene3dRenderMode mode) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);
  prepareEnvironmentLocked(mode);
}

void PhScene3d::prepareEnvironmentLocked(PhScene3dRenderMode mode) {
  _impl->hasFrameEnvironment = false;
  _impl->frameEnvironment = PhEnvironmentRenderData{};
  _impl->frameEffects = {};
  for (const auto *effect :
       componentsIn<PhPostEffect3d>(*this, _impl->roster, mode))
    effect->addTo(_impl->frameEffects);

  _impl->frameFog.reset();
  if (const auto *fog = findFirst<PhFogComponent3d>(*this, _impl->roster, mode);
      fog && fog->density() > 0.0f) {
    _impl->frameFog = fog->settings();
    _impl->frameFogLayers = fog->node()->shownLayers();
  }

  auto *environment =
      findFirst<PhEnvironmentComponent3d>(*this, _impl->roster, mode);
  if (!environment)
    return;

  PhEnvironmentRenderData data;
  if (!environment->getRenderData(data))
    return;

  // A live source -- a camera, a video, a webcam -- is a different image every
  // frame, so its convolutions have to be redone. A still one is convolved
  // once and then costs nothing.
  // A source that produces its pixels on the GPU -- a camera's render target --
  // rewrites the same texture with no version bump and no upload to notice, so
  // the only honest answer is to redo the convolution every frame it could have
  // changed. Everything else is caught by the content version. Once a step,
  // however many views there are of it.
  auto texture = environment->texture();
  if (texture && texture->isLive() &&
      (_impl->renderEpoch == 0 ||
       _impl->environmentEpoch != _impl->renderEpoch)) {
    environment->map().markDirty();
    _impl->environmentEpoch = _impl->renderEpoch;
  }

  if (texture)
    environment->map().update(*texture.get(), data.layout);

  // Re-read: update() is what makes the maps valid.
  if (!environment->getRenderData(data))
    return;
  _impl->frameEnvironment = data;
  _impl->frameSkyLayers = environment->node()->shownLayers();
  _impl->hasFrameEnvironment = true;

  if (_impl->frameFog && _impl->frameFog->environment > 0.0f) {
    const PhLightAround &around =
        environment->map().lightAround(environment->hasLiveContent());
    const float tints[3] = {data.tint.r, data.tint.g, data.tint.b};
    // The other way round: what is looked at there is as the picture has it.
    const float turned = std::cos(data.rotation),
                aside = std::sin(data.rotation);
    for (int channel = 0; channel < 3; ++channel) {
      const PhVector4f &from = around.channels[channel];
      const float bright = tints[channel] * data.intensity;
      _impl->frameFog->around.channels[channel] = PhVector4f(
          (turned * from.x() - aside * from.z()) * bright, from.y() * bright,
          (aside * from.x() + turned * from.z()) * bright, from.w() * bright);
    }
  }
}

void PhScene3d::lookAboutLocked(PhScene3dRenderMode mode) {
  const auto all =
      componentsIn<PhReflectionProbeComponent3d>(*this, _impl->roster, mode);
  const auto tell = [&] {
    _impl->frameProbes.clear();
    for (auto *probe : all) {
      Impl::FrameProbe seen{probe, {}};
      if (probe->getRenderData(seen.data))
        _impl->frameProbes.push_back(seen);
    }
  };
  tell();
  // Once a step, as for any offscreen camera.
  if (_impl->renderEpoch != 0 &&
      std::exchange(_impl->probeEpoch, _impl->renderEpoch) ==
          _impl->renderEpoch)
    return;
  std::vector<PhReflectionProbeComponent3d *> probes;
  std::ranges::copy_if(all, std::back_inserter(probes),
                       [](const auto *probe) { return probe->wantsLook(); });
  if (probes.empty())
    return;

  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  auto commands = server && server->device()
                      ? server->device()->acquireCommandBuffer()
                      : nullptr;
  if (!commands || !commands->isValid())
    return;
  prepareLightMapsLocked(*commands, mode);
  prepareEnvironmentLocked(mode);
  // All look before any of it is made light of: one is in the other's picture
  // as it was.
  const PhColor &authored = _impl->clearColor;
  const PhColor background = inScene(authored);
  std::vector<PhPanoramaRenderer *> faces;
  std::erase_if(probes, [&](auto *probe) {
    auto *drawn = probe->beginLook(background);
    if (drawn)
      faces.push_back(drawn);
    return !drawn;
  });
  // One of another size has let go of the maps it had.
  tell();
  size_t next = 0;
  std::erase_if(probes, [&](auto *probe) {
    PhPanoramaRenderer &into = *faces[next++];
    const PhMatrix4f world = probe->node()->worldMatrix();
    SceneView view;
    view.cameraPosition = PhVector3f(world(0, 3), world(1, 3), world(2, 3));
    // Without a light there is one at the eye, which is to come from the same
    // way for all six.
    view.cameraForward = PhVector3f(0.0f, 0.0f, 1.0f);
    view.without = probe->hidesNode() ? probe->node() : nullptr;
    view.layers = probe->cullingMask();
    renderFacesLocked(*commands, view, into, background, kProbeNear, kProbeFar);
    return !probe->foldLook(*commands, authored, view.cameraPosition);
  });
  if (!commands->submit(/*waitForIdle=*/false))
    return;
  for (auto *probe : probes)
    probe->finishLook();
  tell();
}

bool PhScene3d::renderScene(PhGpuCommandBuffer &commandBuffer,
                            PhCameraComponent3d &camera,
                            PhScene3dRenderMode mode,
                            const PhScene3dTarget &target,
                            PhShadingMode shadingMode,
                            const PhMatrix4f *overscan, bool standsAlone) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);

  const PhMatrix4f viewInv = camera.viewMatrix().inverse();
  SceneView view;
  view.viewProjection = camera.viewProjectionMatrix();
  if (overscan)
    view.viewProjection = *overscan * view.viewProjection;
  view.cameraPosition = PhVector3f(viewInv(0, 3), viewInv(1, 3), viewInv(2, 3));
  view.cameraForward = cameraForwardAxis(camera);
  view.cameraRight = PhVector3f(viewInv(0, 0), viewInv(1, 0), viewInv(2, 0));
  view.cameraUp = PhVector3f(viewInv(0, 1), viewInv(1, 1), viewInv(2, 1));
  view.mode = mode;
  view.shadingMode = shadingMode;
  view.layers = camera.cullingMask();
  if (!camera.hasFlag(PhComponentFlag::EditorOnly))
    view.exposure = camera.exposureScale();
  view.requests = &_impl->frameRequests;
  _impl->noteEye(camera.id(), view.cameraPosition);
  if (mode != PhScene3dRenderMode::Runtime ||
      shadingMode != PhShadingMode::Full || !target.color)
    return renderSceneViewLocked(commandBuffer, view, target);
  const auto draw = [&] {
    SceneView through = view;
    lookThroughLocked(through, camera, target.color->width(),
                      target.color->height());
    return renderSceneViewLocked(commandBuffer, through, target);
  };
  return standsAlone ? drawAloneLocked(draw) : draw();
}

bool PhScene3d::drawSettledLocked(const std::function<bool()> &draw) {
  for (int i = kSettling; i > 0; --i) {
    _impl->pictureLag = i * kSettlingStep;
    draw();
  }
  _impl->pictureLag = 0.0;
  return draw();
}

bool PhScene3d::drawAloneLocked(const std::function<bool()> &draw) {
  if (!goByPictures(_impl->frameEffects))
    return draw();
  // Those of whoever looks through the same camera stay as they are, and of the
  // picture that stood alone before nothing is left.
  std::erase_if(_impl->cameraTracks, [](const auto &entry) {
    return entry.first.starts_with(kAlone);
  });
  _impl->standsAlone = true;
  const bool isDrawn = drawSettledLocked(draw);
  _impl->standsAlone = false;
  return isDrawn;
}

// What `view` has of being taken by a real camera, for a picture so large.
void PhScene3d::lookThroughLocked(SceneView &view,
                                  const PhCameraComponent3d &camera,
                                  uint32_t width, uint32_t height,
                                  const SceneEye *eye) {
  const std::string name = (_impl->standsAlone ? kAlone : camera.id()) +
                           std::string(eye ? eye->name : "");
  PhMatrix4f own = camera.viewProjectionMatrix();
  if (eye)
    own = own * eye->eye.aside;
  const PhPostEffects &effects = _impl->frameEffects;
  const float pixels = static_cast<float>(height);
  if (effects.depthOfField)
    view.focus = focusOf(*effects.depthOfField, camera, view.viewProjection,
                         view.cameraPosition, view.cameraForward, pixels);
  // One of several that a frame is the mean of is drawn as it is.
  const std::optional<PhPictureSample> sample = PhPictureSample::current();
  // Nothing is known of how what stands alone moved.
  const bool blurs =
      effects.motionBlur && !(sample && sample->moves) && !_impl->standsAlone;
  const bool steadies = effects.temporal && !sample;
  if (blurs || steadies || effects.reflections || effects.bounces ||
      view.passes)
    view.motion = motionOf(
        blurs ? &*effects.motionBlur : nullptr, _impl->cameraTracks, name, own,
        contentTime() - _impl->pictureLag, 1.0 / std::max(resolvedFps(), 1.0f),
        view.viewProjection, view.cameraPosition, pixels);
  // Through a lens more is drawn than the camera's own picture has.
  const bool isWider = view.viewProjection.toEigen() != own.toEigen();
  view.name =
      std::format("{}{} {}x{}", name, isWider ? "+" : "", width, height);
  view.reflections = effects.reflections;
  view.bounces = effects.bounces;
  const auto moveAside = [&](const PhVector2f &offset) {
    Eigen::Matrix4f aside = Eigen::Matrix4f::Identity();
    aside(0, 3) = 2.0f * offset.x() / static_cast<float>(width);
    aside(1, 3) = 2.0f * offset.y() / static_cast<float>(height);
    const auto move = [&](PhMatrix4f &each) {
      each = PhMatrix4f(Eigen::Matrix4f(aside * each.toEigen()));
    };
    move(view.viewProjection);
    // The one before too, so that what stands still is where it was.
    if (view.motion) {
      move(view.motion->viewProjection);
      move(view.motion->previous);
    }
  };
  if (sample)
    moveAside(sample->offset);
  if (!steadies)
    return;
  SceneView::Steadied steadied;
  steadied.straight = view.viewProjection;
  view.steadied = std::move(steadied);
  // The first picture stands alone, so it is where it should be.
  if (!view.motion->isKnown)
    return;
  view.steadied->step = _impl->cameraTracks.at(name).steps;
  const PhVector2f offset = PhTemporalAntialias::offset(view.steadied->step);
  view.steadied->offset = offset;
  moveAside(offset);
}

// The one way a view is drawn, whoever looks: the viewport, a camera's texture
// through its lens or not, a face of a panorama.
bool PhScene3d::renderSceneViewLocked(PhGpuCommandBuffer &commandBuffer,
                                      const SceneView &view,
                                      const PhScene3dTarget &target) {
  if (!target.color || !target.depth)
    return false;
  // Else nothing of its light is there, and what was prepared of it may be of
  // another moment.
  const bool isSceneLit = view.shadingMode == PhShadingMode::Full;
  std::vector<PhLightSource3d *> sources;
  if (isSceneLit || view.shadingMode == PhShadingMode::Simple)
    sources = lightSourcesIn(*this, _impl->roster, view.mode);
  std::vector<PhProjectorRenderData> projectors;
  if (isSceneLit && view.withProjectors)
    collectProjectors(sources, _impl->frameProjectorTiles,
                      _impl->framePanoramicTiles, projectors);
  std::vector<PhLightRenderData> lights;
  const bool lamp =
      collectLights(sources, view.cameraPosition, view.cameraForward, lights);
  applyLightMaps(_impl->frameShadows, _impl->frameCookies, lights);
  if (!isSceneLit) {
    // After the maps, which go by a light's place in the list.
    std::erase_if(lights, [](const PhLightRenderData &light) {
      return light.kind != PhLightKind::Decal;
    });
    const auto studio =
        studioLights(view.cameraForward, view.cameraRight, view.cameraUp);
    lights.insert(lights.begin(), studio.begin(), studio.end());
    if (lights.size() > PhFrameLighting::MaxLights)
      lights.resize(PhFrameLighting::MaxLights);
  }
  // Before anything is drawn, not after: the sun in lux is more than the
  // picture has numbers for.
  const float exposure =
      view.exposure ? *view.exposure : exposureOf(*this, _impl->roster);
  for (PhLightRenderData &light : lights)
    if (light.isInUnits)
      light.intensity *= exposure;
  PhEnvironmentRenderData environment = _impl->frameEnvironment;
  std::optional<PhFogSettings> frameFog = _impl->frameFog;
  if (environment.isInUnits) {
    environment.intensity *= exposure;
    if (frameFog)
      for (PhVector4f &channel : frameFog->around.channels)
        channel = channel * exposure;
  }
  // The maps that are of what this view shows, in place of those of the view
  // before.
  std::optional<DepthGeometry> geometry;
  for (const PhScene3dShadowAssignment &each : _impl->frameShadows) {
    if (!isSceneLit)
      break;
    if (each.cascades <= 0 || each.lightIndex >= lights.size())
      continue;
    if (!geometry)
      geometry.emplace(*this, view.mode);
    // Not of where the picture is moved to by a part of a pixel.
    const PhMatrix4f seen =
        view.laidOut
            ? PhMatrix4f(Eigen::Matrix4f::Zero())
            : (view.steadied ? view.steadied->straight : view.viewProjection);
    std::vector<PhMatrix4f> views;
    PhLightRenderData &light = lights[each.lightIndex];
    light.cascades = phShadowCascades(each.viewProjection, seen, each.cascades,
                                      each.distance, each.size, views);
    if (!_impl->lightMaps.bakeCascades(commandBuffer, each.source, views,
                                       *geometry))
      light.castsShadows = false;
  }
  PhFrameLighting lighting;
  lighting.ambient = isSceneLit ? _impl->ambientLight : kStudioAmbient;
  if (const auto &occlusion = _impl->frameEffects.ambientOcclusion)
    lighting.occludesByMaterial = occlusion->byMaterial;
  if (const auto &highlights = _impl->frameEffects.highlights)
    lighting.steadiesHighlights = highlights->strength;
  // Bound whenever the atlas holds anything, not only when a light casts: the
  // projectors read their occlusion out of the same texture.
  _impl->lightMaps.applyTo(lighting);
  // After the maps, which go by a light's place in the list.
  if (isSceneLit && !view.withProjectors) {
    std::erase_if(lights, [](const PhLightRenderData &light) {
      return light.kind == PhLightKind::Projector;
    });
    if (!hasLight(lights) && !lamp)
      lights.push_back(
          defaultHeadlight(view.cameraPosition, view.cameraForward));
  }
  lighting.lights = lights;
  std::vector<PhSmokeCaster> smokes;
  if (isSceneLit)
    smokes = smokeIn(*this, _impl->roster, view.mode);
  lighting.smokes = &smokes;
  // Laid out, neighbours in the picture are not in the room: no part of it is
  // lit by some of the lights only.
  _impl->lightBuffer.fill(lighting,
                          view.laidOut ? nullptr : &view.viewProjection);
  lighting.isLaidOut = view.laidOut != nullptr;
  if (isSceneLit && _impl->hasFrameEnvironment)
    lighting.environment = &environment;

  const bool msaa = target.msaaColor && target.msaaDepth;
  PhGpuViewport viewport;
  viewport.w = static_cast<float>(target.color->width());
  viewport.h = static_cast<float>(target.color->height());
  if (target.tile) {
    viewport.x = static_cast<float>(target.tile->x);
    viewport.y = static_cast<float>(target.tile->y);
    viewport.w = static_cast<float>(target.tile->w);
    viewport.h = static_cast<float>(target.tile->h);
  }
  PhRender3dContext context{commandBuffer,
                            view.viewProjection,
                            view.cameraPosition,
                            view.mode == PhScene3dRenderMode::Editor
                                ? PhRender3dMode::Editor
                                : PhRender3dMode::Runtime,
                            viewport.w,
                            viewport.h,
                            &projectors,
                            &lighting,
                            view.shadingMode};
  context.sampleCount =
      msaa ? target.msaaColor->sampleCount() : PhGpuSampleCount::Count1;
  context.time = contentTime() - _impl->pictureLag;
  context.layers = view.layers;
  // Laid out, it is seen from nowhere.
  if (!view.laidOut)
    context.eye = view.between.value_or(view.cameraPosition);
  context.viewportX = viewport.x;
  context.viewportY = viewport.y;
  context.pixelRatio = target.resolution;
  // Laid out, it is drawn elsewhere than it is.
  if (!view.laidOut)
    context.meshError =
        meshErrorSet() * target.coarseness *
        (view.shadingMode == PhShadingMode::Wireframe ? kEdgesApart : 1.0f);
  if (view.requests)
    *view.requests = {};

  const auto begin = [&](PhGpuTexture *color, PhGpuTexture *resolve,
                         PhGpuTexture *depth, bool clear, bool keepsDepth) {
    PhGpuColorTargetInfo colorInfo;
    colorInfo.texture = color;
    colorInfo.resolveTexture = resolve;
    colorInfo.clearColor = target.clearColor;
    colorInfo.clear = clear;
    PhGpuDepthStencilTargetInfo depthInfo;
    depthInfo.texture = depth;
    depthInfo.clearDepthEnabled = clear;
    depthInfo.storeDepth = keepsDepth;
    if (!commandBuffer.beginRenderPass(&colorInfo, 1, &depthInfo))
      return false;
    if (target.tile) {
      commandBuffer.setViewport(viewport);
      commandBuffer.setScissor(*target.tile);
    }
    return true;
  };
  // By what each thing is lit: the same but for what is round it, where a
  // Reflection Probe says, for the lights that do not reach it, and for how
  // dark shadows on it are. Those lit alike have the same one, for they are
  // drawn together.
  std::map<std::tuple<const Impl::FrameProbe *, PhLightMask, float>,
           PhFrameLighting>
      lit;
  std::map<uint32_t, PhLightMask> reachingLayers;
  const bool reachesAll =
      std::ranges::all_of(lighting.lights, [](const PhLightRenderData &light) {
        return light.affects == 0xffffffffu;
      });
  const auto lightingIn = [&](uint32_t layers, const Impl::FrameProbe *probe,
                              float shadowStrength =
                                  1.0f) -> const PhFrameLighting * {
    if (reachesAll && !probe && shadowStrength == 1.0f)
      return &lighting;
    const auto [reaching, isFirst] = reachingLayers.try_emplace(layers);
    if (isFirst)
      for (size_t i = 0; i < lights.size(); ++i)
        if (lights[i].affects & layers)
          reaching->second[i / 32] |= 1u << (i % 32);
    const auto [found, isNew] =
        lit.try_emplace({probe, reaching->second, shadowStrength});
    if (isNew) {
      PhFrameLighting &own = found->second;
      own = lighting;
      own.reaching = reaching->second;
      own.shadowStrength = shadowStrength;
      if (probe)
        own.environment = &probe->data;
    }
    return &found->second;
  };
  const auto lightingOf =
      [&](const PhDrawList3d::Shown &each) -> const PhFrameLighting * {
    if (!isSceneLit && reachesAll)
      return &lighting;
    const PhComponent3d &component = *each.component;
    float shadowStrength = each.mesh.shadowStrength;
    if (!each.mesh.mesh)
      if (const auto *renderer =
              dynamic_cast<const PhMeshRendererComponent3d *>(&component))
        shadowStrength = renderer->shadowStrengthTaken();
    if (reachesAll && _impl->frameProbes.empty() && shadowStrength == 1.0f)
      return &lighting;
    if (!component.node())
      return &lighting;
    const uint32_t layers =
        each.mesh.mesh ? each.mesh.layers : component.node()->shownLayers();
    if (!isSceneLit)
      return lightingIn(layers, nullptr);
    return lightingIn(layers, probeFor(_impl->frameProbes, component, layers),
                      shadowStrength);
  };
  const PhViewSides sides(view.viewProjection);
  context.cutsMeshes = !view.laidOut;
  std::unique_ptr<const PhViewOccluders> occluders;
  if (!view.laidOut && !view.without &&
      view.shadingMode != PhShadingMode::Wireframe && cullsHidden())
    occluders = occludersIn(_impl->drawList, *this, context, sides);
  context.occluders = occluders.get();
  const auto shown = [&](const PhRender3dContext &pass) {
    if (!view.laidOut)
      return drawnComponents(_impl->drawList, rootNode(), pass, view.without,
                             &sides);
    auto meshes = drawnComponents(_impl->drawList, view.laidOut, pass);
    std::erase_if(meshes, [](const PhDrawList3d::Shown &each) {
      return !dynamic_cast<PhMeshRendererComponent3d *>(each.component);
    });
    return meshes;
  };
  const auto drawOpaque = [&](PhRender3dContext opaque) {
    PhMeshRenderBatch3d batch;
    opaque.pass = PhRender3dPass::Opaque;
    opaque.meshBatch = &batch;
    for (const PhDrawList3d::Shown &each : shown(opaque)) {
      PhStepProfile::Work work(*each.component, PhStepWork::Drawing);
      opaque.lighting = lightingOf(each);
      const bool isKnown = each.mesh.mesh;
      if (isKnown && batch.add(each.mesh, opaque))
        continue;
      opaque.meshBatch = isKnown ? nullptr : &batch;
      each.component->render3d(opaque);
    }
    batch.flush(opaque);
  };
  const auto takeDepth = [&] {
    if (_impl->sceneDepth.take(commandBuffer, *target.depth,
                               view.viewProjection, view.cameraPosition,
                               target.tile ? &*target.tile : nullptr))
      context.sceneDepth = _impl->sceneDepth.texture();
  };
  const auto takeColor = [&] {
    if (_impl->sceneColor.take(commandBuffer, *target.color,
                               target.tile ? &*target.tile : nullptr))
      context.sceneColor = _impl->sceneColor.texture();
  };
  const auto drawBackdrop = [&](PhGpuSampleCount samples) {
    if (isSceneLit && !view.laidOut && _impl->hasFrameEnvironment &&
        environment.showBackground && (_impl->frameSkyLayers & view.layers))
      _impl->skyboxRenderer.render(commandBuffer, environment,
                                   view.viewProjection, view.cameraPosition,
                                   samples);
  };
  // Over the opaque part; what blends over that fogs itself.
  const PhFogSettings *const fog =
      frameFog && !view.laidOut && view.shadingMode == PhShadingMode::Full &&
              (_impl->frameFogLayers & view.layers)
          ? &*frameFog
          : nullptr;
  PhFogUniform air;
  PhFogRenderer::View fogView;
  const auto prepareFog = [&] {
    if (!fog)
      return;
    air = phPackFog(*fog, view.viewProjection, view.cameraPosition);
    fogView.viewProjection = view.viewProjection;
    fogView.eye = view.cameraPosition;
    fogView.x = static_cast<int>(viewport.x);
    fogView.y = static_cast<int>(viewport.y);
    fogView.width = static_cast<int>(viewport.w);
    fogView.height = static_cast<int>(viewport.h);
    fogView.sampleCount = context.sampleCount;
    fogView.sceneDepth = context.sceneDepth;
    fogView.lighting = lightingIn(_impl->frameFogLayers, nullptr);
    _impl->fog.prepare(commandBuffer, *fog, fogView);
  };

  context.pass = PhRender3dPass::Transparent;
  const std::vector<PhDrawList3d::Shown> transparent = shown(context);
  for (const PhDrawList3d::Shown &each : transparent) {
    if (each.mesh.mesh)
      continue; // it has nothing to prepare
    PhStepProfile::Work work(*each.component, PhStepWork::Drawing);
    context.lighting = lightingOf(each);
    each.component->prepareView3d(context);
  }
  context.lighting = &lighting;
  // The view's lighting is only all there after this.
  lit.clear();
  // Laid out, nothing is behind anything.
  const bool depthRead =
      fog ||
      (!view.laidOut && std::ranges::any_of(transparent, [](const auto &each) {
        return each.readsSceneDepth;
      }));
  const bool colorRead =
      !view.laidOut && std::ranges::any_of(transparent, [](const auto &each) {
        return each.readsSceneColor;
      });
  std::vector<PhComponent3d *> moved;
  // Where each thing was is for the views that go on, not for one that stands
  // alone.
  if (view.motion && !_impl->standsAlone) {
    // What is seen through has no distance to tell it by.
    PhRender3dContext solid = context;
    solid.pass = PhRender3dPass::Opaque;
    for (const PhDrawList3d::Shown &each :
         drawnComponents(_impl->drawList, rootNode(), solid, view.without))
      if (each.component->takeMotion3d(commandBuffer, context.time,
                                       view.motion->previousTime) &&
          view.motion->isKnown && sides.mayShow(each.component->drawnBounds()))
        moved.push_back(each.component);
  }
  const bool moves = view.motion && view.motion->isKnown &&
                     view.motion->share > 0.0f &&
                     (view.motion->isCameras || !moved.empty());
  const bool mirrors = (view.reflections || view.bounces) && view.motion &&
                       view.shadingMode == PhShadingMode::Full && !target.tile;
  // What is done to the finished picture, or by its depth.
  const bool isWorkedOn =
      view.focus || moves || view.steadied || mirrors || view.passes;

  // Not a face of a panorama: each would end at its own edges.
  const auto &occlusion = _impl->frameEffects.ambientOcclusion;
  std::optional<PhAmbientOcclusion::Contact> contact;
  for (size_t i = 0; i < lights.size() && !contact; ++i)
    if (lights[i].kind == PhLightKind::Directional && lights[i].contact > 0.0f)
      contact = {-lights[i].direction.normalized(), lights[i].contact,
                 static_cast<int>(i)};
  if ((occlusion || contact) && !view.laidOut &&
      view.shadingMode == PhShadingMode::Full && !target.tile) {
    if (!_impl->ambientOcclusion)
      _impl->ambientOcclusion = std::make_unique<PhAmbientOcclusion>();
    _impl->ambientOcclusion->render(
        commandBuffer, occlusion, contact, view.viewProjection,
        view.cameraPosition, static_cast<int>(viewport.w),
        static_cast<int>(viewport.h), [&] {
          PhDepthRender3dContext depth{commandBuffer, view.viewProjection,
                                       context.mode, context.time};
          depth.forView = true;
          depth.layers = view.layers;
          depth.width = viewport.w;
          depth.height = viewport.h;
          depth.meshError = context.meshError;
          depth.cutsMeshes = true;
          depth.occluders = context.occluders;
          depth.eye = context.eye;
          renderDepthNode(rootNode(), depth);
        });
    lighting.occlusion = _impl->ambientOcclusion->data();
  }
  // What light goes into is drawn alone before, with what it gets: nothing
  // before it there hides what comes out beside.
  if (view.shadingMode == PhShadingMode::Full && !view.laidOut) {
    PhRender3dContext scattering = context;
    scattering.pass = PhRender3dPass::Opaque;
    scattering.projectors = nullptr;
    scattering.sampleCount = PhGpuSampleCount::Count1;
    scattering.onlyScattering = true;
    // It comes out beside what hides it.
    scattering.occluders = nullptr;
    scattering.viewportX = scattering.viewportY = 0.0f;
    const std::vector<PhDrawList3d::Shown> scatter = drawnComponents(
        _impl->drawList, rootNode(), scattering, view.without, &sides);
    const auto width = static_cast<uint32_t>(viewport.w);
    const auto height = static_cast<uint32_t>(viewport.h);
    if (!scatter.empty() &&
        PhScreenPasses::ensure(_impl->given, PhPostProcessChain::HdrFormat,
                               width, height) &&
        PhScreenPasses::ensure(_impl->givenDepth, PhGpuTextureFormat::D32F,
                               width, height)) {
      PhGpuColorTargetInfo light;
      light.texture = _impl->given.get();
      light.clear = true;
      light.clearColor = PhColor(0.0f, 0.0f, 0.0f, 0.0f);
      PhGpuDepthStencilTargetInfo depth;
      depth.texture = _impl->givenDepth.get();
      depth.clearDepthEnabled = true;
      if (commandBuffer.beginRenderPass(&light, 1, &depth)) {
        PhGpuViewport whole;
        whole.w = viewport.w;
        whole.h = viewport.h;
        commandBuffer.setViewport(whole);
        commandBuffer.setScissor(
            {0, 0, static_cast<int32_t>(width), static_cast<int32_t>(height)});
        lighting.drawsGiven = true;
        lit.clear();
        for (const PhDrawList3d::Shown &each : scatter) {
          PhStepProfile::Work work(*each.component, PhStepWork::Drawing);
          scattering.lighting = lightingOf(each);
          each.component->render3d(scattering);
        }
        lighting.drawsGiven = false;
        lit.clear();
        commandBuffer.endRenderPass();
        context.given = _impl->given.get();
      }
    }
  }
  if (mirrors) {
    if (!_impl->reflections)
      _impl->reflections = std::make_unique<PhScreenReflections>();
    const PhOcclusionRenderData *const occlusion = lighting.occlusion;
    const auto *const found = _impl->reflections->render(
        commandBuffer, view.name, context.time,
        view.steadied ? view.steadied->step : 0, view.reflections, view.bounces,
        view.viewProjection, view.cameraPosition, static_cast<int>(viewport.w),
        static_cast<int>(viewport.h), *view.motion, occlusion, [&] {
          lighting.occlusion = nullptr;
          lighting.drawsSeen = true;
          PhRender3dContext seen = context;
          seen.projectors = nullptr;
          seen.sampleCount = PhGpuSampleCount::Count1;
          drawOpaque(seen);
          lighting.drawsSeen = false;
          lit.clear();
        });
    lighting.occlusion = found ? found : occlusion;
  }

  // SDL samples no multisampled texture, so the depth comes from the opaque
  // things drawn once more, by one sample: into the target the real pass
  // resolves over. What they look like, likewise.
  if ((depthRead || colorRead || isWorkedOn) && msaa) {
    if (!begin(target.color, nullptr, target.depth, target.clear, true))
      return false;
    PhRender3dContext single = context;
    single.sampleCount = PhGpuSampleCount::Count1;
    if (colorRead)
      drawBackdrop(single.sampleCount);
    drawOpaque(single);
    commandBuffer.endRenderPass();
    takeDepth();
    prepareFog();
    if (colorRead && fog) {
      if (!begin(target.color, nullptr, target.depth, false, true))
        return false;
      PhFogRenderer::View singleFog = fogView;
      singleFog.sampleCount = single.sampleCount;
      _impl->fog.draw(commandBuffer, *fog, singleFog);
      commandBuffer.endRenderPass();
    }
    if (colorRead)
      takeColor();
  }

  const bool broken = (depthRead || colorRead) && !msaa;
  PhGpuTexture *const color = msaa ? target.msaaColor : target.color;
  PhGpuTexture *const depth = msaa ? target.msaaDepth : target.depth;
  if (!begin(color, msaa ? target.color : nullptr, depth, target.clear,
             broken || ((target.keepsDepth || isWorkedOn) && !msaa)))
    return false;
  // The backdrop goes down first, with depth off, so the geometry covers it.
  drawBackdrop(context.sampleCount);
  context.requests = view.requests;
  drawOpaque(context);
  if (broken) {
    commandBuffer.endRenderPass();
    if (depthRead)
      takeDepth();
    prepareFog();
    // The air is in the picture that is taken, so it is drawn before.
    if (colorRead && fog) {
      if (!begin(color, nullptr, depth, false, true))
        return false;
      _impl->fog.draw(commandBuffer, *fog, fogView);
      commandBuffer.endRenderPass();
    }
    if (colorRead)
      takeColor();
    if (!begin(color, nullptr, depth, false, target.keepsDepth || isWorkedOn))
      return false;
  }
  if (fog && !(broken && colorRead))
    _impl->fog.draw(commandBuffer, *fog, fogView);
  if (fog)
    context.fog = &air;
  // What is mirrored was found for what is behind these.
  PhOcclusionRenderData unmirrored;
  if (lighting.occlusion && lighting.occlusion->mirrors) {
    unmirrored = *lighting.occlusion;
    unmirrored.mirrors = false;
    lighting.occlusion = &unmirrored;
    lit.clear();
  }
  PhMeshRenderBatch3d blended;
  for (const PhDrawList3d::Shown &each : transparent) {
    PhStepProfile::Work work(*each.component, PhStepWork::Drawing);
    context.lighting = lightingOf(each);
    if (!each.mesh.mesh || !blended.drawNow(each.mesh, context)) {
      blended.forget();
      each.component->render3d(context);
    }
  }
  context.lighting = &lighting;

  if (isWorkedOn) {
    commandBuffer.endRenderPass();
    if (!depthRead && !msaa)
      takeDepth();
    PhGpuTexture *movedPicture = nullptr;
    const auto lines =
        moved.empty() ? std::nullopt
                      : phViewLines(view.viewProjection, view.cameraPosition);
    if (lines && (moves || view.steadied || view.passes)) {
      if (!_impl->motionPicture)
        _impl->motionPicture = std::make_unique<PhMotionPicture>();
      PhMotionView seen;
      seen.viewProjection = view.motion->viewProjection;
      seen.previous = view.motion->previous;
      seen.eye = view.motion->eye;
      seen.ahead = PhVector3f(Eigen::Vector3f(lines->ahead.cast<float>()));
      seen.width = viewport.w;
      seen.height = viewport.h;
      seen.meshError = context.meshError;
      movedPicture = _impl->motionPicture->render(
          commandBuffer, static_cast<int>(target.color->width()),
          static_cast<int>(target.color->height()), [&] {
            for (auto *component : moved)
              component->renderMotion3d(commandBuffer, seen);
          });
    }
    if (view.passes) {
      const PhOcclusionRenderData *const occlusion = lighting.occlusion;
      lighting.occlusion = nullptr;
      lighting.drawsSeen = true;
      lit.clear();
      PhRender3dContext seen = context;
      seen.projectors = nullptr;
      seen.sampleCount = PhGpuSampleCount::Count1;
      seen.requests = nullptr;
      view.passes->render(commandBuffer, view.viewProjection,
                          view.cameraPosition, static_cast<int>(viewport.w),
                          static_cast<int>(viewport.h), *view.motion,
                          context.time - view.motion->previousTime,
                          movedPicture, [&] { drawOpaque(seen); });
      lighting.drawsSeen = false;
      lighting.occlusion = occlusion;
      lit.clear();

      seen.pass = PhRender3dPass::Opaque;
      auto things =
          drawnComponents(_impl->drawList, rootNode(), seen, view.without);
      seen.pass = PhRender3dPass::Transparent;
      std::ranges::copy_if(
          drawnComponents(_impl->drawList, rootNode(), seen, view.without),
          std::back_inserter(things), [](const PhDrawList3d::Shown &each) {
            return each.component->isMarkedSeenThrough() &&
                   !each.component->drawsInPass(PhRender3dPass::Opaque);
          });
      std::vector<std::string> names;
      for (const PhDrawList3d::Shown &each : things) {
        const auto *node = each.component->node();
        names.push_back(node ? node->name() : "");
      }
      PhDepthRender3dContext alone{commandBuffer, view.viewProjection,
                                   context.mode, context.time};
      alone.forView = true;
      alone.layers = view.layers;
      alone.width = viewport.w;
      alone.height = viewport.h;
      alone.meshError = context.meshError;
      alone.cutsMeshes = true;
      alone.cameraPosition = view.cameraPosition;
      alone.fog = context.fog;
      alone.sceneDepth = context.sceneDepth;
      view.passes->mark(
          commandBuffer, view.viewProjection, view.cameraPosition,
          static_cast<int>(viewport.w), static_cast<int>(viewport.h), names,
          [&](size_t thing, uint32_t picture) {
            alone.mark = PhMark{picture, static_cast<uint32_t>(thing)};
            things[thing].component->renderDepth3d(alone);
          });
    }
    if (context.sceneDepth && view.steadied) {
      if (!_impl->temporal)
        _impl->temporal = std::make_unique<PhTemporalAntialias>();
      _impl->temporal->render(commandBuffer, view.name, context.time,
                              *_impl->frameEffects.temporal, *target.color,
                              *context.sceneDepth, movedPicture, *view.motion,
                              view.steadied->offset);
    }
    if (context.sceneDepth && mirrors)
      _impl->reflections->keep(commandBuffer, view.name, context.time,
                               view.steadied ? view.steadied->straight
                                             : view.viewProjection,
                               *target.color, *context.sceneDepth);
    if (context.sceneDepth && view.focus) {
      if (!_impl->depthOfField)
        _impl->depthOfField = std::make_unique<PhDepthOfField>();
      _impl->depthOfField->render(commandBuffer, *target.color,
                                  *context.sceneDepth, *view.focus);
    }
    if (context.sceneDepth && moves) {
      if (!_impl->motionBlur)
        _impl->motionBlur = std::make_unique<PhMotionBlur>();
      PhViewMotion motion = *view.motion;
      motion.multisampled = msaa;
      _impl->motionBlur->render(commandBuffer, *target.color,
                                *context.sceneDepth, motion, movedPicture);
    }
    if (!view.withOverlay)
      return true;
    // Over the finished picture, which has one sample.
    if (!begin(target.color, nullptr, target.depth, false, target.keepsDepth))
      return false;
    context.sampleCount = PhGpuSampleCount::Count1;
  }

  if (view.withOverlay) {
    context.pass = PhRender3dPass::Overlay;
    if (view.steadied)
      context.viewProjection = view.steadied->straight;
    context.projectors = nullptr;
    context.sceneDepth = nullptr;
    context.sceneColor = nullptr;
    context.fog = nullptr;
    context.overlayFormat = PhPostProcessChain::HdrFormat;
    renderNode(rootNode(), context);
  }
  commandBuffer.endRenderPass();
  return true;
}

void PhScene3d::renderOverlay(PhGpuCommandBuffer &commandBuffer,
                              PhCameraComponent3d &camera,
                              PhScene3dRenderMode mode, float viewportWidth,
                              float viewportHeight, float pixelRatio,
                              std::span<PhNode3d *const> selectedNodes) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);

  PhMatrix4f viewProjection = camera.viewProjectionMatrix();
  PhMatrix4f viewInv = camera.viewMatrix().inverse();
  PhVector3f cameraPos(viewInv(0, 3), viewInv(1, 3), viewInv(2, 3));

  PhRender3dContext context{commandBuffer,
                            viewProjection,
                            cameraPos,
                            mode == PhScene3dRenderMode::Editor
                                ? PhRender3dMode::Editor
                                : PhRender3dMode::Runtime,
                            viewportWidth,
                            viewportHeight,
                            nullptr,
                            nullptr,
                            PhShadingMode::Full,
                            PhRender3dPass::Overlay,
                            nullptr};
  context.pixelRatio = pixelRatio;
  context.time = contentTime();
  context.layers = camera.cullingMask();
  context.eye = cameraPos;
  renderNode(rootNode(), context);

  if (mode == PhScene3dRenderMode::Editor)
    renderEditorItems(commandBuffer, camera, viewProjection, cameraPos,
                      viewportWidth, viewportHeight, selectedNodes);
}

void PhScene3d::renderEditorItems(PhGpuCommandBuffer &commandBuffer,
                                  PhCameraComponent3d &camera,
                                  const PhMatrix4f &viewProjection,
                                  const PhVector3f &cameraPosition,
                                  float viewportWidth, float viewportHeight,
                                  std::span<PhNode3d *const> selectedNodes) {
  if (const auto gizmos = _impl->roster.all<PhTransformGizmoComponent3d>(*this);
      !gizmos->empty())
    gizmos->front()->render(commandBuffer, viewProjection, cameraPosition,
                            viewportWidth, viewportHeight);

  _impl->overlayRenderer.render(
      commandBuffer, viewProjection, cameraPosition, viewportWidth,
      viewportHeight,
      _impl->drawList.gizmos(*this, &cameraPosition, selectedNodes), &camera,
      selectedNodes);
}

std::vector<PhCameraComponent3d *> PhScene3d::targetCameras() const {
  auto cameras = componentsIn<PhCameraComponent3d>(
      *this, _impl->roster, PhScene3dRenderMode::Runtime);
  std::erase_if(cameras,
                [](const auto *camera) { return !camera->targetTexture(); });
  return cameras;
}

namespace {

// The cameras of a kind that have a texture to draw into.
template <typename Camera>
std::vector<Camera *> camerasWithTarget(const PhScene3d &scene,
                                        const PhSceneWalks3d::Roster &roster) {
  auto cameras =
      componentsIn<Camera>(scene, roster, PhScene3dRenderMode::Editor);
  std::erase_if(cameras, [](const auto *camera) {
    return !camera->targetTexture().get();
  });
  return cameras;
}

} // namespace

bool PhScene3d::renderPanoramicView(PhGpuCommandBuffer &commandBuffer,
                                    PhPanoramicCameraComponent3d &camera,
                                    PhGpuTexture &target) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);
  return renderPanoramicViewLocked(commandBuffer, camera, target);
}

bool PhScene3d::renderPanoramicViewLocked(PhGpuCommandBuffer &commandBuffer,
                                          PhPanoramicCameraComponent3d &camera,
                                          PhGpuTexture &target) {
  auto *node = camera.node();
  if (!node || !target.isValid())
    return false;
  const PhColor background = inScene(camera.backgroundColor());
  if (!_impl->panorama.ensureCreated(camera.faceSize(), background))
    return false;

  const PhMatrix4f world = node->worldMatrix();
  const PhVector3f position(world(0, 3), world(1, 3), world(2, 3));

  SceneView view;
  view.cameraPosition = position;
  view.cameraForward = PhVector3f::Zero(); // each face its own
  view.layers = camera.cullingMask();
  _impl->noteEye(camera.id(), position);
  renderFacesLocked(commandBuffer, view, _impl->panorama, background,
                    camera.nearPlane(), camera.farPlane());

  return _impl->panorama.composite(commandBuffer, target, camera.layout(),
                                   camera.backgroundColor());
}

bool PhScene3d::renderPanoramicStereo(PhGpuCommandBuffer &commandBuffer,
                                      PhPanoramicCameraComponent3d &camera,
                                      PhStereoPicture &eyes,
                                      const PhPostProcessChain &chain,
                                      PhGpuTexture &target) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);
  return renderPanoramicStereoLocked(commandBuffer, camera, eyes, chain,
                                     target);
}

bool PhScene3d::renderPanoramicStereoLocked(
    PhGpuCommandBuffer &commandBuffer, PhPanoramicCameraComponent3d &camera,
    PhStereoPicture &eyes, const PhPostProcessChain &chain,
    PhGpuTexture &target) {
  auto *node = camera.node();
  if (!node || !target.isValid())
    return false;
  const PhMatrix4f world = node->worldMatrix();
  PhStereoPanorama::Setting setting;
  setting.position = {world(0, 3), world(1, 3), world(2, 3)};
  setting.eyeDistance = camera.eyeDistance();
  setting.convergenceDistance = camera.convergenceDistance();
  setting.views = camera.stereoViews();
  setting.faceSize = camera.faceSize();
  setting.nearPlane = camera.nearPlane();
  setting.farPlane = camera.farPlane();
  const PhColor background = inScene(camera.backgroundColor());
  PhStereoPanorama &around = _impl->stereoPanorama;
  if (!around.prepare(setting, background) ||
      !eyes.prepare(camera.stereoLayout(), camera.isSqueezed(), target,
                    camera.backgroundColor(), chain))
    return false;
  _impl->noteEye(camera.id(), setting.position);
  for (const bool right : {false, true}) {
    if (!eyes.draws(right))
      continue;
    PhScene3dTarget into;
    into.color = around.texture();
    into.depth = around.depth();
    into.clearColor = background;
    into.keepsDepth = true;
    for (const PhStereoPanorama::View &each : around.views(right)) {
      SceneView view;
      view.cameraPosition = each.position;
      view.between = setting.position;
      view.cameraForward = each.forward;
      view.viewProjection = each.viewProjection;
      view.layers = camera.cullingMask();
      into.tile = each.tile;
      if (!renderSceneViewLocked(commandBuffer, view, into))
        return false;
      into.clear = false;
    }
    PhRenderTextureResource &eye = eyes.eye(right);
    eye.syncTargets();
    PhGpuTexture *scene = eye.sceneTarget();
    if (!scene || !scene->isValid() ||
        !around.composite(commandBuffer, *scene, camera.layout(),
                          camera.backgroundColor(), right))
      return false;
    gradeView(eye.postProcessChain(), &camera);
    eye.postProcessChain().setFxaaEnabled(chain.fxaaEnabled());
    if (!eye.postProcess(commandBuffer))
      return false;
  }
  return eyes.render(commandBuffer, target);
}

// Each is an ordinary scene pass, so everything a scene has -- lighting,
// shadows, projectors, the environment -- is in the picture without any of it
// knowing this is one.
void PhScene3d::renderFacesLocked(PhGpuCommandBuffer &commandBuffer,
                                  SceneView view, PhPanoramaRenderer &panorama,
                                  const PhColor &background, float nearPlane,
                                  float farPlane) {
  const PhVector3f position = view.cameraPosition;
  const bool isLookedAlong = view.cameraForward.squaredNorm() > 0.0f;
  for (uint32_t face = 0; face < PhCubeFace::Count; ++face) {
    int x = 0;
    int y = 0;
    int size = 0;
    panorama.faceViewport(face, x, y, size);

    PhScene3dTarget faces;
    faces.color = panorama.faceTexture();
    faces.depth = panorama.faceDepth();
    faces.clearColor = background;
    faces.tile = PhGpuScissor{x, y, size, size};
    // A clear covers the whole target, so a later one would wipe the faces
    // already drawn -- and the depth is kept from the first to the last.
    faces.clear = face == 0;
    faces.keepsDepth = true;

    PhVector3f tangent;
    PhVector3f bitangent;
    PhVector3f normal;
    PhCubeFace::basis(face, tangent, bitangent, normal);
    view.viewProjection =
        PhCubeFace::viewProjection(face, position, nearPlane, farPlane);
    if (!isLookedAlong)
      view.cameraForward = normal;
    renderSceneViewLocked(commandBuffer, view, faces);
  }
}

std::vector<PhCameraFeedSource>
PhScene3d::feedCameras(const PhSceneObjectDirectory &directory) const {
  const std::string &sceneName = name();
  std::vector<PhCameraFeedSource> cameras;
  for (PhComponent3d *object :
       *_impl->roster.anyOf<PhCameraComponent3d, PhProjectorComponent3d,
                            PhUvCameraComponent3d>(*this)) {
    const auto *said = directory.findObject(object->id());
    if (!said || (said->typeName != "CameraComponent3d" &&
                  said->typeName != "ProjectorComponent3d" &&
                  said->typeName != "UvCameraComponent3d"))
      continue;
    const PhSceneObjectDirectoryEntry &entry = *said;
    PhVector2i resolution(0, 0);
    // A finger on what a projector throws is one on the scene as well.
    bool pointable = true;
    if (auto *camera = dynamic_cast<PhCameraComponent3d *>(object)) {
      resolution = camera->resolution();
      pointable = camera->takesPointer();
    } else if (auto *projector = dynamic_cast<PhProjectorComponent3d *>(object))
      resolution = projector->resolution();
    else if (auto *flat = dynamic_cast<PhUvCameraComponent3d *>(object)) {
      resolution = flat->resolution();
      pointable = false; // a point of it is on no line into the scene
    } else
      continue;
    // A component is known by the node it is on.
    const auto *node = directory.findObject(entry.parentId);
    const std::string &name =
        node && !node->name.empty() ? node->name : entry.name;
    cameras.push_back({entry.id, id(),
                       sceneName.empty() ? name : sceneName + " / " + name,
                       entry.parentId, resolution.x(), resolution.y(),
                       pointable, object == _impl->runtimeCamera.get()});
  }
  return cameras;
}

void PhScene3d::beginRenderEpoch() { ++_impl->renderEpoch; }

bool PhScene3d::claimOffscreenFrame() {
  if (_impl->renderEpoch == 0)
    return true;
  if (_impl->offscreenEpoch == _impl->renderEpoch)
    return false;
  _impl->offscreenEpoch = _impl->renderEpoch;
  return true;
}

bool PhScene3d::hasOffscreenCameras() {
  return !PhCameraFeed::forScene(id()).empty() || !targetCameras().empty() ||
         !camerasWithTarget<PhPanoramicCameraComponent3d>(*this, _impl->roster)
              .empty() ||
         !camerasWithTarget<PhUvCameraComponent3d>(*this, _impl->roster)
              .empty();
}

bool PhScene3d::offscreenTargetsStale() {
  // A feed is never rebuilt -- another size is another feed -- so the only way
  // it is owed a frame is never having had one.
  for (const auto &feed : PhCameraFeed::forScene(id()))
    if (!feed->hasFrame())
      return true;

  std::vector<PhRenderTextureResource *> targets;
  for (auto *camera : targetCameras())
    targets.push_back(camera->targetTexture().get());
  for (auto *camera :
       camerasWithTarget<PhPanoramicCameraComponent3d>(*this, _impl->roster))
    targets.push_back(camera->targetTexture().get());
  for (auto *camera :
       camerasWithTarget<PhUvCameraComponent3d>(*this, _impl->roster))
    targets.push_back(camera->targetTexture().get());

  for (auto *rt : targets) {
    if (!rt)
      continue;
    // A size or format set since the last frame only rebuilds the target once
    // applied, so apply it before asking.
    rt->syncTargets();
    auto it = _impl->offscreenVersions.find(rt);
    if (it == _impl->offscreenVersions.end() || it->second != rt->version())
      return true;
  }
  return false;
}

void PhScene3d::renderOffscreenCameras(PhGpuCommandBuffer &commandBuffer) {
  // What the viewport's renderer does before it draws the target cameras, in
  // the runtime's mode: they are part of the show, not of the editor.
  prepareLightMaps(commandBuffer, PhScene3dRenderMode::Runtime);
  prepareEnvironment(commandBuffer, PhScene3dRenderMode::Runtime);
  renderUvCameras(commandBuffer);
  renderTargetTextures(commandBuffer);
  renderCameraFeeds(commandBuffer);
  renderPanoramicCameras(commandBuffer);
}

void PhScene3d::renderPanoramicCameras(PhGpuCommandBuffer &commandBuffer) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);

  for (auto *camera :
       camerasWithTarget<PhPanoramicCameraComponent3d>(*this, _impl->roster)) {
    auto *rt = camera->targetTexture().get();
    if (!rt)
      continue;
    // Settings changed since the last frame take effect here, before any
    // target is fetched (see syncTargets).
    rt->syncTargets();
    if (camera->stereoLayout() != PhStereoLayout::None) {
      if (PhGpuTexture *color = rt->colorTarget();
          color && renderPanoramicStereoLocked(
                       commandBuffer, *camera, rt->stereoPicture(),
                       rt->postProcessChain(), *color)) {
        rt->generateMipmaps(commandBuffer);
        _impl->offscreenVersions[rt] = rt->version();
      }
      continue;
    }
    rt->releaseStereoPicture();
    PhGpuTexture *scene = rt->sceneTarget();
    if (!scene)
      continue;
    gradeView(rt->postProcessChain(), camera);
    if (renderPanoramicViewLocked(commandBuffer, *camera, *scene) &&
        rt->postProcess(commandBuffer)) {
      rt->generateMipmaps(commandBuffer);
      _impl->offscreenVersions[rt] = rt->version();
    }
  }
}

void PhScene3d::renderTargetTextures(PhGpuCommandBuffer &commandBuffer) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);

  for (auto *cam : targetCameras())
    if (auto *rt = cam->targetTexture().get();
        rt && renderCameraIntoLocked(commandBuffer, *cam, *rt))
      _impl->offscreenVersions[rt] = rt->version();
}

void PhScene3d::renderCameraFeeds(PhGpuCommandBuffer &commandBuffer) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);

  for (const auto &feed : PhCameraFeed::forScene(id())) {
    PhObject *source = findObjectById(feed->cameraId());
    if (feed->picture().background)
      feed->texture().setClearColor(clearColor());
    // What a projector should be sent: the scene from where it stands, through
    // its lens. It is drawn by a camera outside the scene, and without the
    // light any projector throws, which here is only a preview of the real
    // one: lit by itself, its picture would have the preview in it.
    if (auto *projector = dynamic_cast<PhProjectorComponent3d *>(source)) {
      PhNode3d *on = projector->node();
      if (!projector->isEnabled() || !on || !on->isActiveInHierarchy())
        continue;
      PhNode3d rig("ProjectorEye");
      auto eye = std::make_shared<PhCameraComponent3d>();
      rig.addComponent(eye);
      projector->aimEye(rig, *eye);
      if (renderCameraIntoLocked(commandBuffer, *eye, feed->texture(),
                                 /*withProjectors=*/false))
        feed->markFrame();
      continue;
    }
    if (auto *flat = dynamic_cast<PhUvCameraComponent3d *>(source)) {
      if (flat->isEnabled() && flat->node() &&
          flat->node()->isActiveInHierarchy() &&
          renderUvCameraIntoLocked(commandBuffer, *flat, feed->texture()))
        feed->markFrame();
      continue;
    }
    auto *camera = dynamic_cast<PhCameraComponent3d *>(source);
    PhNode3d *node = camera ? camera->node() : nullptr;
    if (!camera || !camera->isEnabled() || !node ||
        !node->isActiveInHierarchy())
      continue;
    // Not cleared to the scene's colour unless asked: a feed is a layer, and
    // where the camera sees nothing the layers beneath show through -- as they
    // do through a render texture, which is transparent unless told otherwise.
    const auto draw = [&] {
      return renderCameraIntoLocked(commandBuffer, *camera, feed->texture(),
                                    /*withProjectors=*/true, feed->passes());
    };
    // Live, the first pictures are gone before anyone looks at them. A movie
    // is looked at one by one, so it has none that are still settling: they are
    // drawn before, and nothing in the scene moves for that.
    const bool settles = PhShowClock::isDriven() &&
                         beginsAnew(_impl->frameEffects, _impl->cameraTracks,
                                    *camera, contentTime());
    if (settles ? drawSettledLocked(draw) : draw())
      feed->markFrame();
  }
}

// The picture in `target` is whole, overlays and all.
bool PhScene3d::finishTextureLocked(PhGpuCommandBuffer &commandBuffer,
                                    PhRenderTextureResource &target) {
  target.generateMipmaps(commandBuffer);

  // This scene's picture of this step, for whoever passes it on to say where it
  // came from (output statistics).
  PhFrameStamp stamp = PhFrameStamp::drawn(id(), PhSceneBoard::stepCount(id()));
  if (_impl->plateFrame) {
    stamp.plate = _impl->plateFrame;
    stamp.plateSequence = _impl->plateFrame->sequence;
    stamp.plateTimeNs = _impl->plateFrame->captureTimeNs;
  }
  target.colorTarget()->setContentStamp(stamp);
  return true;
}

void PhScene3d::renderUvCameras(PhGpuCommandBuffer &commandBuffer) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);

  for (auto *camera :
       camerasWithTarget<PhUvCameraComponent3d>(*this, _impl->roster))
    if (auto *rt = camera->targetTexture().get();
        rt && renderUvCameraIntoLocked(commandBuffer, *camera, *rt))
      _impl->offscreenVersions[rt] = rt->version();
}

bool PhScene3d::renderUvCameraIntoLocked(PhGpuCommandBuffer &commandBuffer,
                                         const PhUvCameraComponent3d &camera,
                                         PhRenderTextureResource &target) {
  target.syncTargets();
  PhGpuTexture *color = target.colorTarget();
  return color && color->isValid() &&
         renderUvPictureLocked(commandBuffer, camera, target.uvPicture(),
                               target.postProcessChain(), target.clearColor(),
                               *color) &&
         finishTextureLocked(commandBuffer, target);
}

bool PhScene3d::renderUvPicture(PhGpuCommandBuffer &commandBuffer,
                                const PhUvCameraComponent3d &camera,
                                PhUvPicture &picture,
                                const PhPostProcessChain &chain,
                                const PhColor &background,
                                PhGpuTexture &target) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);
  return renderUvPictureLocked(commandBuffer, camera, picture, chain,
                               background, target);
}

bool PhScene3d::renderUvPictureLocked(PhGpuCommandBuffer &commandBuffer,
                                      const PhUvCameraComponent3d &camera,
                                      PhUvPicture &picture,
                                      const PhPostProcessChain &chain,
                                      const PhColor &background,
                                      PhGpuTexture &target) {
  if (!camera.node() || !picture.prepare(target, chain))
    return false;
  PhRenderTextureResource &flat = picture.picture();
  flat.syncTargets();
  PhGpuTexture *color = flat.colorTarget();
  PhGpuTexture *scene = flat.sceneTarget();
  PhGpuTexture *depth = flat.depthTarget();
  if (!color || !color->isValid() || !scene || !scene->isValid() || !depth ||
      !depth->isValid())
    return false;

  PhNode3d nothing("Nothing");
  PhNode3d *const subject = camera.subject().get();
  const PhMatrix4f place = camera.node()->worldMatrix();
  SceneView view;
  view.laidOut = subject && subject->isActiveInHierarchy() ? subject : &nothing;
  view.cameraPosition = PhVector3f(place(0, 3), place(1, 3), place(2, 3));
  view.cameraForward =
      PhVector3f(place(0, 2), place(1, 2), place(2, 2)).normalized();
  // To no place in the picture: see laid_out.hlsli.
  Eigen::Matrix4f aside = Eigen::Matrix4f::Zero();
  if (const auto sample = PhPictureSample::current()) {
    aside(0, 3) =
        2.0f * sample->offset.x() / static_cast<float>(color->width());
    aside(1, 3) =
        2.0f * sample->offset.y() / static_cast<float>(color->height());
  }
  view.viewProjection = PhMatrix4f(aside);

  PhScene3dTarget into;
  into.color = scene;
  into.depth = depth;
  into.clearColor = flat.sceneClearColor();
  if (!renderSceneViewLocked(commandBuffer, view, into))
    return false;

  // What a lens does, and light that spills over in a picture, is none of a
  // texture's. Nor would FXAA know its edges from the seams.
  gradeView(flat.postProcessChain());
  PhPostEffects effects = flat.postProcessChain().effects();
  effects.bloom.reset();
  effects.lens.reset();
  flat.postProcessChain().setEffects(std::move(effects));
  flat.postProcessChain().setFxaaEnabled(false);
  if (!flat.postProcess(commandBuffer))
    return false;

  PhUvPicture::Finish finish;
  finish.border = camera.border();
  finish.flipsX = camera.flipsX();
  finish.flipsY = camera.flipsY();
  finish.background = background;
  return picture.render(commandBuffer, finish, target);
}

bool PhScene3d::renderCameraIntoLocked(PhGpuCommandBuffer &commandBuffer,
                                       PhCameraComponent3d &camera,
                                       PhRenderTextureResource &target,
                                       bool withProjectors,
                                       PhViewPasses *passes,
                                       const SceneEye *eye) {
  auto *cam = &camera;
  auto *rt = &target;
  if (!eye && cam->stereoLayout() != PhStereoLayout::None) {
    rt->syncTargets();
    PhGpuTexture *color = rt->colorTarget();
    return color && color->isValid() &&
           renderStereoLocked(commandBuffer, camera, rt->stereoPicture(),
                              rt->postProcessChain(), rt->clearColor(), *color,
                              withProjectors, passes) &&
           finishTextureLocked(commandBuffer, target);
  }
  rt->releaseStereoPicture();
  {
    // Settings changed since the last frame take effect here, before any
    // target is fetched; the targets then stay as they are for the rest of the
    // frame (see syncTargets). The sample count is the camera's: a target is
    // only ever drawn by the camera rendering into it this pass.
    rt->setSampleCount(cam->sampleCount());
    rt->syncTargets();
    PhGpuTexture *color = rt->colorTarget();
    PhGpuTexture *scene = rt->sceneTarget();
    PhGpuTexture *depth = rt->depthTarget();
    if (!color || !color->isValid() || !scene || !scene->isValid() || !depth ||
        !depth->isValid())
      return false;
    // Built with the scene target, so fetched after it. Null when
    // single-sampled, or when the device has no multisampling to give.
    PhGpuTexture *msaaScene = rt->msaaSceneTarget();
    PhGpuTexture *msaaDepth = rt->msaaDepthTarget();
    const bool msaa = msaaScene && msaaDepth;
    const PhGpuSampleCount sampleCount =
        msaa ? msaaScene->sampleCount() : PhGpuSampleCount::Count1;

    // The size in effect, not width()/height(): the editor may already
    // have asked for another one that the next sync will build.
    const float targetWidth = static_cast<float>(color->width());
    const float targetHeight = static_cast<float>(color->height());
    const float aspect =
        targetHeight > 0.0f ? targetWidth / targetHeight : 1.0f;

    // Through a lens that bends, the scene goes into a wider target of the
    // warp's, which then draws the scene target; the rest is the same.
    PhLensWarp *warp = nullptr;
    if (cam->bendsPicture()) {
      warp = &rt->lensWarp();
      if (!warp->prepare(
              commandBuffer,
              cam->intrinsics().filling(static_cast<int>(color->width()),
                                        static_cast<int>(color->height())),
              sampleCount))
        warp = nullptr;
    } else {
      rt->releaseLensWarp();
    }

    // Multisampled, only the colour is resolved: tone mapping and everything
    // after it are the same either way.
    PhScene3dTarget into;
    into.color = warp ? warp->sceneTarget() : scene;
    into.depth = warp ? warp->depthTarget() : depth;
    if (msaa) {
      into.msaaColor = warp ? warp->msaaSceneTarget() : msaaScene;
      into.msaaDepth = warp ? warp->msaaDepthTarget() : msaaDepth;
    }
    into.clearColor = rt->sceneClearColor();
    // Kept for the overlay pass, which draws after tone mapping and still has
    // to be occluded by the geometry in front of it. A multisampled one cannot
    // be resolved for it, so there is nothing to keep.
    into.keepsDepth = !msaa && !warp;

    const PhMatrix4f viewInv = cam->viewMatrix().inverse();
    const PhVector3f stands(viewInv(0, 3), viewInv(1, 3), viewInv(2, 3));
    SceneView view;
    // The camera's frame, cropped to the target's shape when it has another.
    view.viewProjection = cam->getViewProjectionMatrix(aspect);
    if (eye)
      view.viewProjection = view.viewProjection * eye->eye.aside;
    if (warp)
      view.viewProjection = warp->overscan() * view.viewProjection;
    view.cameraPosition = eye ? eye->eye.position : stands;
    view.between = stands;
    _impl->noteEye(cam->id(), stands);
    view.cameraForward = cameraForwardAxis(*cam);
    view.withProjectors = withProjectors;
    view.layers = cam->cullingMask();
    view.exposure = cam->exposureScale();
    // A lens bends what is on top too, and the depth it would be tested against
    // is only straight in this target. So it is drawn here, and graded with the
    // scene: a grid placed in a scene is meant to be seen as the camera sees
    // it.
    view.withOverlay = warp != nullptr;
    // Bent, the picture is not where these would say.
    if (withProjectors && !warp)
      view.passes = passes;
    // A projector throws its picture through a lens of its own.
    if (withProjectors)
      lookThroughLocked(view, *cam, into.color->width(), into.color->height(),
                        eye);
    if (!renderSceneViewLocked(commandBuffer, view, into))
      return false;

    if (warp && !warp->render(commandBuffer, *scene))
      return false;

    // Exposure / tone mapping / FXAA from the HDR scene target into the colour
    // target other materials sample, FXAA as the camera asks.
    gradeView(rt->postProcessChain());
    rt->postProcessChain().setFxaaEnabled(cam->usesFxaa());
    if (!rt->postProcess(commandBuffer))
      return false;

    // Overlay-pass components draw onto the finished image, against the depth
    // the scene left behind -- or, after a multisampled pass, which left none
    // behind, against an empty one: in front of everything. At runtime only a
    // grid somebody placed draws here; the editor's own is editor-only.
    PhGpuColorTargetInfo overlayColor;
    overlayColor.texture = color;
    overlayColor.clear = false;
    overlayColor.store = true;

    PhGpuDepthStencilTargetInfo overlayDepth;
    overlayDepth.texture = depth;
    overlayDepth.clearDepth = 1.0f;
    overlayDepth.clearDepthEnabled = msaa;
    overlayDepth.storeDepth = false;

    if (!warp &&
        commandBuffer.beginRenderPass(&overlayColor, 1, &overlayDepth)) {
      PhRender3dContext context{commandBuffer,       view.viewProjection,
                                view.cameraPosition, PhRender3dMode::Runtime,
                                targetWidth,         targetHeight};
      context.pass = PhRender3dPass::Overlay;
      context.overlayFormat = color->format();
      context.time = contentTime();
      context.layers = view.layers;
      context.eye = stands;
      renderNode(rootNode(), context);
      commandBuffer.endRenderPass();
    }
    return finishTextureLocked(commandBuffer, target);
  }
}

bool PhScene3d::renderStereo(PhGpuCommandBuffer &commandBuffer,
                             PhCameraComponent3d &camera, PhStereoPicture &eyes,
                             const PhPostProcessChain &chain,
                             const PhColor &background, PhGpuTexture &target,
                             bool standsAlone) {
  std::lock_guard<std::mutex> lock(_impl->renderMutex);
  const auto draw = [&] {
    return renderStereoLocked(commandBuffer, camera, eyes, chain, background,
                              target, /*withProjectors=*/true,
                              /*passes=*/nullptr);
  };
  return standsAlone ? drawAloneLocked(draw) : draw();
}

bool PhScene3d::renderStereoLocked(PhGpuCommandBuffer &commandBuffer,
                                   PhCameraComponent3d &camera,
                                   PhStereoPicture &eyes,
                                   const PhPostProcessChain &chain,
                                   const PhColor &background,
                                   PhGpuTexture &target, bool withProjectors,
                                   PhViewPasses *passes) {
  if (!eyes.prepare(camera.stereoLayout(), camera.isSqueezed(), target,
                    background, chain))
    return false;
  // Two depths in one picture are neither's.
  if (eyes.draws(false) && eyes.draws(true))
    passes = nullptr;
  for (const bool right : {false, true}) {
    if (!eyes.draws(right))
      continue;
    const SceneEye eye{camera.eye(right), right ? " right" : " left"};
    if (!renderCameraIntoLocked(commandBuffer, camera, eyes.eye(right),
                                withProjectors, passes, &eye))
      return false;
  }
  return eyes.render(commandBuffer, target);
}

void PhScene3d::renderNode(PhNode3d *node, const PhRender3dContext &context) {
  for (const PhDrawList3d::Shown &each :
       drawnComponents(_impl->drawList, node, context)) {
    PhComponent3d *const c = each.component;
    PhStepProfile::Work work(*c, PhStepWork::Drawing);
    c->render3d(context);
  }
}

void PhScene3d::renderDepthNode(PhNode3d *node,
                                const PhDepthRender3dContext &context) {
  const PhViewSides sides(context.viewProjection);
  const bool editor = context.mode == PhRender3dMode::Editor;
  const auto draw = [&](PhComponent3d &component) {
    PhStepProfile::Work work(component, PhStepWork::Drawing);
    component.renderDepth3d(context);
  };
  const auto ask = [&](PhComponent3d &component) {
    if (const PhAABB bounds = component.drawnBounds();
        sides.mayShow(bounds) &&
        !(context.occluders && context.occluders->hides(bounds)))
      draw(component);
  };
  if (const PhScene3d *scene = sceneOf(node)) {
    PhMeshDepthBatch3d batch;
    for (const PhDrawList3d::Shown &each : _impl->drawList.inDepth(
             *scene, {editor, context.layers, &sides, context.occluders,
                      context.eye ? &*context.eye : nullptr}))
      if (each.isAsked)
        ask(*each.component);
      else if (!batch.add(each.mesh, context))
        draw(*each.component);
    batch.flush(context);
  } else {
    eachToDraw(node, editor, context.layers, context.eye, nullptr, ask);
  }
}
