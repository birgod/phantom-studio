#pragma once

#include "core/PhColor.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhAABB.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhTransform.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhLighting3d.hpp"
#include "render/PhMark.hpp"
#include "render/PhShadingMode.hpp"
#include "scene/3d/PhPointerEvent3d.hpp"
#include "scene/PhComponent.hpp"

#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <type_traits>
#include <vector>

class PhNode3d;
class PhGpuCommandBuffer;
class PhPrimitiveBatch;
class PhGpuSampler;
class PhGpuTexture;
class PhMeshRenderBatch3d;
class PhViewOccluders;
struct PhFogUniform;
struct PhMotionView;

// Which pass render3d is being driven from. Lets components branch on context
// (e.g. draw editor-only helpers) without the scene needing per-type knowledge.
enum class PhRender3dMode { Runtime, Editor };

struct PhProjectorRenderData {
  PhMatrix4f viewProjection;
  PhVector3f position = PhVector3f(0.0f, 0.0f, 0.0f);
  PhColor color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  float intensity = 1.0f;
  // PhLightSource3d::affects.
  uint32_t affects = 0xffffffffu;
  float opacity = 1.0f;
  float angleFadeStart = 0.05f;
  float angleFadeEnd = 0.25f;
  float occlusionBias = 0.001f;
  // PhProjectorComponent3d::BlendMode, as an int so this header need not know
  // the component. A batch is drawn with one blend state, so consecutive
  // projectors sharing a mode batch together and a change of mode starts a new
  // one -- which keeps the order they composite in.
  int blendMode = 0;
  PhGpuTexture *texture = nullptr;
  PhGpuSampler *sampler = nullptr;
  // Where this projector's occlusion map sits in the shared shadow atlas:
  // xy = tile origin in uv, z = extent. The atlas itself travels on
  // PhFrameLighting, since the lights read the same texture.
  PhVector3f occlusionTile = PhVector3f(0.0f, 0.0f, 1.0f);

  // A projector that covers every direction rather than a frustum. Its
  // viewProjection is then world -> its own frame (rotation and translation),
  // since what decides where a point falls in its image is which way the point
  // lies, not where it landed in a rectangle.
  bool panoramic = false;
  // PhEnvironmentLayout, when panoramic.
  int layout = 0;
  // How far it carries, and the atlas width -- its occlusion map is the six
  // tiles starting at occlusionTile.
  float range = 20.0f;
  float atlasTilesPerSide = 1.0f;

  // A frustum projector's lens, when it bends: viewProjection is then the
  // wider frame's.
  PhProjectorLensBend lensBend;
};

struct PhDepthRender3dContext {
  PhGpuCommandBuffer &commandBuffer;
  PhMatrix4f viewProjection;
  PhRender3dMode mode = PhRender3dMode::Runtime;
  // The moment drawn (PhScene::contentTime).
  double time = 0.0;
  // For a view's own depth, not a light's: what casts no shadow is in it, what
  // is seen through is not.
  bool forView = false;
  // Only what is in one of them (PhNode3d::shownLayers).
  uint32_t layers = 0xffffffffu;
  // How big what it is drawn into is, in pixels.
  float width = 0.0f;
  float height = 0.0f;
  // PhRender3dContext::meshError
  float meshError = 0.0f;
  // As of PhRender3dContext.
  bool cutsMeshes = false;
  const PhViewOccluders *occluders = nullptr;
  // To tell the things of a view apart (PhViewPasses::mark): what stops no
  // light is in it as well, and what is seen through if it says so
  // (PhComponent3d::isMarkedSeenThrough), as shader/mark_share.hlsli has it.
  std::optional<PhMark> mark;
  // Of the view then, as PhRender3dContext has them.
  PhVector3f cameraPosition = PhVector3f::Zero();
  const PhFogUniform *fog = nullptr;
  PhGpuTexture *sceneDepth = nullptr;
  // As of PhRender3dContext.
  std::optional<PhVector3f> eye;
};

// Context for PhComponent3d::render3d. Bundles the command buffer and the
// frame/view data so the signature stays stable as more is added. (The gizmo's
// PhEditorDrawContext carries a batch instead of the raw command buffer, since
// gizmos are batched and flushed once.)
// Draw order split: opaque geometry first (writes depth), then transparent
// geometry over it (blended, depth-tested but not depth-writing). The scene
// traverses once per pass so alpha surfaces composite over what is behind them.
//
// Overlay comes after tone mapping, onto the display image. What draws there is
// what was authored in display colour and must arrive unchanged -- the grid,
// gizmos, the selection outline. Tone mapping exists to fit a scene's light
// into the display range; running it over a gizmo would only dim the colour
// somebody picked. Overlay still tests depth against the scene, so a grid line
// behind a wall stays hidden.
enum class PhRender3dPass { Opaque, Transparent, Overlay };

// What the things drawn ask of the passes after the scene's, raised as they
// draw and read by the renderer once the pass is done.
struct PhRender3dRequests {
  // Eye-dome lighting (PhPostProcessChain::setEyeDome): the strongest any
  // drawn thing asked for, over the whole picture. 0 is none.
  float eyeDome = 0.0f;
  float eyeDomeRadius = 0.0f;
};

struct PhRender3dContext {
  PhGpuCommandBuffer &commandBuffer;
  PhMatrix4f viewProjection;
  PhVector3f cameraPosition;
  PhRender3dMode mode = PhRender3dMode::Runtime;
  float viewportWidth = 0.0f;
  float viewportHeight = 0.0f;
  const std::vector<PhProjectorRenderData> *projectors = nullptr;
  // Scene lighting for this view, collected once before the traversal. Null
  // only for callers that draw nothing lit (e.g. a depth pass).
  const PhFrameLighting *lighting = nullptr;
  PhShadingMode shadingMode = PhShadingMode::Full;
  PhRender3dPass pass = PhRender3dPass::Opaque;
  PhMeshRenderBatch3d *meshBatch = nullptr;
  // Colour target format of the Overlay pass, which is whatever the display
  // image is -- a render texture can pick its own. Opaque and Transparent
  // always draw into PhPostProcessChain::HdrFormat.
  PhGpuTextureFormat overlayFormat = PhGpuTextureFormat::RGBA8;
  // In the Overlay pass the viewport is counted in the view's pixels, which
  // widths and sizes there are in; this many of the picture's make one.
  float pixelRatio = 1.0f;
  // Samples per pixel of the pass being drawn, which every pipeline drawing
  // in it has to be built for: above Count1 for a camera with MSAA in the
  // Opaque and Transparent passes; the Overlay pass is always single-sampled.
  PhGpuSampleCount sampleCount = PhGpuSampleCount::Count1;
  // Null where nothing after the pass reads them (a depth pass, a render
  // texture).
  PhRender3dRequests *requests = nullptr;
  // The moment drawn (PhScene::contentTime).
  double time = 0.0;
  // Only what is in one of them is drawn (PhNode3d::shownLayers).
  uint32_t layers = 0xffffffffu;
  // How far the opaque things behind are, in the Transparent pass, when
  // something in it reads that (readsSceneDepth); see PhSceneDepth.
  PhGpuTexture *sceneDepth = nullptr;
  // And what they look like, likewise (readsSceneColor); see PhSceneColor.
  PhGpuTexture *sceneColor = nullptr;
  // The light that what scatters it gets (scattersLight); null in the pass that
  // draws that, for which `onlyScattering` says that the rest is left out.
  PhGpuTexture *given = nullptr;
  bool onlyScattering = false;
  // The air between, in the Transparent pass: what is drawn there fogs itself
  // (shader/fog.hlsli), as the opaque things have been. Null for none.
  const PhFogUniform *fog = nullptr;
  // Where in its target the view begins, in pixels: a face of a panorama is one
  // of several.
  float viewportX = 0.0f;
  float viewportY = 0.0f;

  // How many pixels a mesh may be off by, for one with fewer triangles to be
  // drawn in its place (PhMesh3dResource::viewSeen); 0 draws each as it is. The
  // same in all that is drawn of a view, or the depths would not agree.
  float meshError = 0.0f;

  // Of a large mesh only the parts that may be in the picture are drawn
  // (PhMesh3dResource::View::seen).
  bool cutsMeshes = false;
  // What hides others in it, for them to be left out; null where nothing does.
  const PhViewOccluders *occluders = nullptr;

  // Where it is seen from, for what shows at some distances only
  // (PhVisibleRangeComponent3d): the same for both eyes of a camera. Without,
  // all of that shows.
  std::optional<PhVector3f> eye;

  // PhMaterialRenderContext::viewport.
  PhVector4f viewport() const {
    return {viewportX, viewportY, viewportWidth, viewportHeight};
  }
};

// Context for PhComponent3d::renderGizmo. Editor-only visualizations append
// primitives to `batch`; the scene flushes it once after the whole tree is
// traversed, so every gizmo shares a single draw.
struct PhEditorDrawContext {
  PhPrimitiveBatch &batch;
  PhMatrix4f viewProjection;
  PhVector3f cameraPosition; // for distance-based gizmo scaling
  float viewportWidth = 0.0f;
  float viewportHeight = 0.0f;
  bool selected = false; // is this component's node currently selected

  // The camera's own axes, for gizmos that face the viewer -- a ring that reads
  // as a ring from anywhere, rather than one lying in some world plane.
  PhVector3f cameraRight = PhVector3f(1.0f, 0.0f, 0.0f);
  PhVector3f cameraUp = PhVector3f(0.0f, 1.0f, 0.0f);
  // The projection's vertical scale and whether it is orthographic, which is
  // what turns a pixel size into a world size (see worldPerPixel).
  float projectionYScale = 1.0f;
  bool orthographic = false;

  // World size of one viewport pixel at `worldPos`. A gizmo that must stay the
  // same size on screen multiplies its pixel dimensions by this.
  //
  // Carried on the context rather than recomputed by each gizmo because it
  // needs the projection, and renderGizmo is handed no camera.
  float worldPerPixel(const PhVector3f &worldPos) const {
    if (viewportHeight <= 0.0f || projectionYScale <= 1e-6f)
      return 0.0f;
    // Orthographic has no foreshortening, so distance does not enter into it.
    const float depth =
        orthographic ? 1.0f : (worldPos - cameraPosition).norm();
    return 2.0f * depth / (projectionYScale * viewportHeight);
  }
};

// Context for PhComponent3d::pick. Carries both a world-space ray (for solid
// geometry) and the screen projection (for thin screen-space gizmos that pick
// within a fixed pixel radius).
struct PH_API PhPickContext {
  PhVector2f cursor;       // screen-space cursor, pixels (origin top-left)
  PhVector3f rayOrigin;    // world-space ray origin
  PhVector3f rayDirection; // world-space ray direction, normalized
  PhMatrix4f viewProjection;
  float viewportWidth = 0.0f;
  float viewportHeight = 0.0f;
  // Something was hit there: what is further need not be found.
  float farthest = std::numeric_limits<float>::infinity();

  // How far along the ray a marker drawn around `point` is, when the cursor is
  // within `radiusPx` of it; negative when it is not. A marker keeps its size
  // on screen, so it is hit at that size too: a world-space test would shrink
  // with distance where the marker does not.
  float hitMarker(const PhVector3f &point, float radiusPx) const;
};

// Context for PhComponent3d::pickRect: a rectangle dragged out on screen (a
// marquee). A shape is in it when the part of it in front of the camera
// overlaps the rectangle on screen; touching is enough.
struct PH_API PhRectPickContext {
  PhVector2f min; // screen-space corners, pixels (origin top-left)
  PhVector2f max;
  // Projects the points the queries are given. A component testing its local
  // geometry hands them over in local space through withModel().
  PhMatrix4f viewProjection;
  float viewportWidth = 0.0f;
  float viewportHeight = 0.0f;

  PhRectPickContext withModel(const PhMatrix4f &model) const;
  bool containsPoint(const PhVector3f &point) const;
  // A convex polygon (three points for a triangle, two for a segment).
  bool overlaps(std::span<const PhVector3f> polygon) const;
  // Conservative: false only when the box certainly misses the rectangle.
  bool mayOverlap(const PhAABB &box) const;
};

class PH_API PhComponent3d : public PhComponent {
protected:
  void onOwnerChanged() override;

public:
  PhComponent3d();
  ~PhComponent3d() override;

  PhComponent3d(const PhComponent3d &) = delete;
  PhComponent3d &operator=(const PhComponent3d &) = delete;
  PhComponent3d(PhComponent3d &&) = delete;
  PhComponent3d &operator=(PhComponent3d &&) = delete;

  PhNode3d *node() const;
  // Its scene's (PhScene::contentTime); 0 in none.
  double contentTime() const;

  PhTransformf &transform();
  const PhTransformf &transform() const;

  // Drawable components (mesh, grid, text, ...) override this. The scene drives
  // every component through this interface, so it needs no per-type knowledge.
  virtual void render3d(const PhRender3dContext &context) {}

  // Which pass a component draws in. Most draw only in the opaque pass; a mesh
  // renderer with a transparent material also draws in the transparent one, so
  // the scene can defer its blended geometry until after the opaque depth is
  // laid down. Kept out of render3d so the traversal skips the whole component.
  virtual bool drawsInPass(PhRender3dPass pass) const {
    return pass == PhRender3dPass::Opaque;
  }
  // Where it draws in the transparent pass, which no depth sorts (a face's
  // iris, highlight and lashes, each its own mesh, lie on one another): lower
  // first, ties in the tree's order.
  virtual int transparentOrder() const { return 0; }
  // Some of what it draws there replaces what is behind it
  // (PhMaterial3dResource::replacesWhatIsBehind): before the others of its
  // order.
  virtual bool replacesWhatIsBehind() const { return false; }
  // For what draws in the transparent pass, before a view is drawn and outside
  // any render pass: the GPU's work that depends on where it is seen from, an
  // order from the back. `context` is that pass's, without its depth.
  virtual void prepareView3d(const PhRender3dContext &context) {}
  // It wants PhRender3dContext::sceneDepth. ⚠️ It costs the view a break in its
  // pass, and a multisampled one its opaque geometry once more.
  virtual bool readsSceneDepth() const { return false; }
  // Likewise PhRender3dContext::sceneColor. ⚠️ And a copy of the whole picture.
  virtual bool readsSceneColor() const { return false; }
  // What it draws in the transparent pass is a thing of its own in a view's
  // masks, too: renderDepth3d() draws it for PhDepthRender3dContext::mark.
  virtual bool isMarkedSeenThrough() const { return false; }
  // Some of what it draws scatters light (PhMaterial3dResource::scattersLight):
  // it is drawn once more before, with PhRender3dContext::onlyScattering.
  virtual bool scattersLight() const { return false; }

  // After every component's content update of the step, and before anything
  // is drawn: the pose is final -- animation (update), then IK and
  // retargeting (content) have moved the nodes. What reads that pose goes
  // here: a skin bends its mesh to it, a recorder takes it down. Not called
  // for a disabled component or under an inactive node.
  virtual void lateUpdateContent() {}
  // Before any component's content update of the step, in the reverse order
  // of it: what a layer over the pose laid last step (PhPoseOverride3d) comes
  // off, the top one first, so that each reads the pose under it fresh --
  // the one under it may have moved, or an animation.
  virtual void peelPose() {}
  template <typename T> static void noteKind(PhTypeInfo &type) {
    PhComponent::noteKind<T>(type);
    if constexpr (requires { &T::peelPose; })
      if constexpr (std::is_same_v<decltype(&T::peelPose),
                                   decltype(&PhComponent3d::peelPose)>)
        noteLeftAsIs(type, Pass::PeelPose);
    if constexpr (requires { &T::lateUpdateContent; })
      if constexpr (std::is_same_v<decltype(&T::lateUpdateContent),
                                   decltype(&PhComponent3d::lateUpdateContent)>)
        noteLeftAsIs(type, Pass::LateContent);
    if constexpr (requires { &T::renderGizmo; })
      if constexpr (std::is_same_v<decltype(&T::renderGizmo),
                                   decltype(&PhComponent3d::renderGizmo)>)
        noteLeftAsIs(type, Pass::Gizmo);
    // Any one of them is enough for it to be asked for all.
    if constexpr (requires {
                    &T::render3d;
                    &T::prepareView3d;
                    &T::renderDepth3d;
                    &T::depthSignature;
                    &T::worldBounds;
                    &T::takeMotion3d;
                    &T::renderMotion3d;
                  })
      if constexpr (std::is_same_v<decltype(&T::render3d),
                                   decltype(&PhComponent3d::render3d)> &&
                    std::is_same_v<decltype(&T::prepareView3d),
                                   decltype(&PhComponent3d::prepareView3d)> &&
                    std::is_same_v<decltype(&T::renderDepth3d),
                                   decltype(&PhComponent3d::renderDepth3d)> &&
                    std::is_same_v<decltype(&T::depthSignature),
                                   decltype(&PhComponent3d::depthSignature)> &&
                    std::is_same_v<decltype(&T::worldBounds),
                                   decltype(&PhComponent3d::worldBounds)> &&
                    std::is_same_v<decltype(&T::takeMotion3d),
                                   decltype(&PhComponent3d::takeMotion3d)> &&
                    std::is_same_v<decltype(&T::renderMotion3d),
                                   decltype(&PhComponent3d::renderMotion3d)>)
        noteLeftAsIs(type, Pass::Draw);
  }

  virtual void renderDepth3d(const PhDepthRender3dContext &context) {}

  // For motion blur, once or more for each step that is drawn, outside of any
  // pass and after prepareView3d: whether what it
  // draws is elsewhere than at `previousTime`, the step drawn before. Then
  // renderMotion3d draws how far it came (phDrawMeshMotion). ⚠️ What moves and
  // does not say so is blurred as if it stood still.
  virtual bool takeMotion3d(PhGpuCommandBuffer &commandBuffer, double time,
                            double previousTime) {
    return false;
  }
  virtual void renderMotion3d(PhGpuCommandBuffer &commandBuffer,
                              const PhMotionView &view) {}

  // Hash of everything renderDepth3d would rasterize (geometry identity, its
  // data version, where it sits). Projector occlusion maps are re-rendered only
  // when this changes, so any component that draws in renderDepth3d must
  // override this too, or its edits will not reach those maps. Components that
  // draw nothing return 0.
  virtual uint64_t depthSignature() const { return 0; }
  // Whether the mesh of its node, or of those under it, may be drawn as another
  // than it is (a skin, a modifier): only then is it asked for that, by each
  // drawing of each mesh.
  virtual bool changesMesh() const { return false; }
  // Where in the world what it draws is, for a sun's shadows to reach all of
  // it. A PhMeshComponent3d is counted without; nothing (not valid) for what
  // casts none.
  virtual PhAABB worldBounds() const { return {}; }
  // Where in the world all of what render3d and renderDepth3d draw is: a view,
  // or a light's map, that has none of it goes without. Nothing (not valid)
  // where there is no telling, and it is drawn always.
  virtual PhAABB drawnBounds() const { return {}; }
  // Where in the world it is, whether seen or not, for what looks for things
  // near a place (PhScene3d::nodesNear): not valid while there is nothing of
  // it. Always nothing at all for what takes up no room -- a light, a script --
  // or is a PhMeshComponent3d, which is known without.
  virtual std::optional<PhAABB> extent() const { return std::nullopt; }
  // About how many triangles renderDepth3d draws.
  virtual size_t depthTriangles() const { return 0; }

  // Editor-only visualization (gizmos, camera frustums, light shapes). Called
  // only in the editor render mode, after geometry, so components can append to
  // the shared primitive batch in `context`. Default: nothing. Plugin
  // components override this to draw their own gizmos with no engine changes.
  virtual void renderGizmo(const PhEditorDrawContext &context) {}

  // Editor viewport pick. Return the nearest positive world-space ray
  // parameter (t along context.rayDirection from context.rayOrigin) at which
  // this component is hit, or a negative value for a miss. Default: miss.
  // Plugin components override this to become selectable.
  virtual float pick(const PhPickContext &context) const { return -1.0f; }
  // Editor marquee: whether what pick() would hit lies in the rectangle.
  // Default: no. Components that override pick() override this alongside.
  virtual bool pickRect(const PhRectPickContext &context) const {
    return false;
  }

  // Where a pointer on the show meets what this draws; a miss for what has no
  // surface to touch. Unlike pick(), nothing the editor alone draws counts,
  // and a mesh does whether a renderer shows it or not: one without is a place
  // to touch that is not seen.
  virtual PhTouch3d touch(const PhPictureRay3d & /*ray*/) const { return {}; }

  // A pointer on a picture of the scene while it plays (PhScene3d::pointer),
  // to every component of the nearest node under it and of the nodes that one
  // is in, innermost first -- a script on a model hears of a touch on any part
  // of it. Enter and Exit as it comes over and leaves, Down where it is
  // pressed, then Move and Up to what was pressed until it is released,
  // wherever the pointer is. Scroll goes to what is under it.
  virtual void onPointerDown(const PhPointerEvent3d &event);
  virtual void onPointerUp(const PhPointerEvent3d &event);
  virtual void onPointerEnter(const PhPointerEvent3d &event);
  virtual void onPointerExit(const PhPointerEvent3d &event);
  virtual void onPointerMove(const PhPointerEvent3d &event);
  virtual void onPointerScroll(const PhPointerEvent3d &event);
};
