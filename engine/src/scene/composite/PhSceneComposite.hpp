#pragma once

#include "core/PhColor.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhRect.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/PhScene.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhLayer;
class PhLayerComponent;
class PhGpuCommandBuffer;
class PhGpuTexture;
class PhGpuSampler;

class PH_API PhSceneComposite : public PhScene {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

protected:
  // For scene types that are a 2D scene with a different job (the output
  // layout). They share the whole 2D toolchain -- renderer, canvas, warp,
  // gizmos, undo, serialization -- and differ only in what the scene means,
  // which is exactly what the type says.
  explicit PhSceneComposite(SceneType type);

public:
  PhSceneComposite();
  ~PhSceneComposite() override;

  PhSceneComposite(const PhSceneComposite &) = delete;
  PhSceneComposite &operator=(const PhSceneComposite &) = delete;
  PhSceneComposite(PhSceneComposite &&) = delete;
  PhSceneComposite &operator=(PhSceneComposite &&) = delete;

  // Scene "void" background, shown behind all canvases in the viewport.
  void setClearColor(const PhColor &color);
  PhColor clearColor() const;

  PhLayer *rootLayer();
  const PhLayer *rootLayer() const;
  PhSceneNode *rootSceneNode() const override;
  void placeNewNode(PhSceneNode &parent, PhSceneNode &node) const override;
  PhLayer *createLayer(const std::string &name = "Layer");
  PhLayer *createLayerWithComponent(const std::string &componentTypeName,
                                    const std::string &name = "");
  PhLayer *createLayerWithComponentProperties(
      const std::string &componentTypeName,
      const std::map<std::string, PhVariant> &properties,
      const std::string &name = "");
  std::vector<std::string> componentTypeNames() const;
  std::vector<PhVariant> componentTypeCatalog() const;
  std::map<std::string, PhVariant>
  describeComponentType(const std::string &typeName) const;

  // Top-level canvas nodes (root children carrying a PhCanvasLayerComponent),
  // in hierarchy order.
  std::vector<PhLayer *> canvases() const;
  // The canvas with this name, or null; with two of one name, the first wins.
  PhLayer *findCanvas(const std::string &name) const;
  // The canvas whose node has this id, or null. What a layer showing a canvas
  // (PhCanvasSourceLayerComponent) refers to it by.
  PhLayer *findCanvasById(const std::string &id) const;
  // Where what is put at a place of the world belongs: the canvas in front
  // there (the last one drawn), else the first, so that it is seen. Null
  // without any canvas.
  PhLayer *canvasFor(const PhVector2f &world) const;
  // The canvas `node` is drawn into: itself or its nearest ancestor carrying a
  // PhCanvasLayerComponent. Null outside any canvas.
  static PhLayer *enclosingCanvas(PhLayer *node);
  // Whether `canvas` shows `other` through a layer, directly or through the
  // canvases it shows.
  bool canvasShows(const PhLayer *canvas, const PhLayer *other) const;
  // The canvases in the order they have to render: each after the ones it
  // shows, otherwise hierarchy order.
  std::vector<PhLayer *> canvasRenderOrder() const;
  // World-space AABB enclosing all canvas rects. Empty when there are no
  // canvases.
  std::optional<PhRectf> canvasesBounds() const;

  void updateContent() override;
  bool hasLiveContent() const override;
  bool saveToFile(const std::string &path) const override;
  PhArchive saveArchive() const override;
  bool loadFromFile(const std::string &path) override;

  // Render epoch: bumped once per runtime step. Canvases render their master
  // texture at most once per epoch so multiple consumers in a step (editor
  // compositor + window output) share one render instead of re-rendering it.
  void beginRenderEpoch() override;

  // Each canvas's layers that show a camera a pointer is taken to (a 2D
  // camera's) or take it for themselves (a control), the topmost first
  // (PhPointerRoutes). Not through a warp: a warped layer is taken as its
  // rectangle. And how the controls look, of a canvas that is watched
  // (PhPanelFeed).
  void publishPointerRoutes() override;
  // To the layer that takes it, while the scene plays.
  void pointer(const PhScenePointer &event) override;
  uint64_t renderEpoch() const;

  // Draw every canvas into its master in canvasRenderOrder() -- otherwise a
  // canvas shows the previous step of the ones it shows, a frame of lag that
  // only appears once something moves. Everything that consumes a canvas calls
  // this first: an output does not need a viewport open, and headless its
  // request is the only one. The epoch guard makes a repeat within one step
  // free.
  void renderCanvases(PhGpuCommandBuffer &cb);

  // Whether any canvas copies its frame into a render texture
  // (PhCanvasLayerComponent::targetTexture), or has somebody in another scene
  // showing it (PhCanvasFeed).
  bool hasCanvasTargets() const;
  // Keep those pictures current with nothing else asking for the canvases: a
  // 3D material sampling one does not need this scene open in a viewport. With
  // `redraw`, the canvases with a target -- and the ones they show -- render
  // as renderCanvases() would; without it nothing is drawn, and a target that
  // was rebuilt since (resized, reformatted) just gets the last frame again.
  void renderCanvasTargets(PhGpuCommandBuffer &cb, bool redraw);

  // Viewport ortho: maps scene world coords → NDC accounting for zoom/pan.
  PhMatrix4f computeOrtho() const;

  // Map a viewport pixel (top-left origin) to scene world coordinates.
  PhVector2f viewportToWorld(float x, float y) const;
  PhVector2f worldToViewport(const PhVector2f &world) const;

  // Render gizmo/tool overlays into the current render pass (world ortho).
  void renderOverlays(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho);

  // Synchronous dispatch: priority handlers first, then tree traversal.
  bool dispatchEvent(const PhEvent &event) override;
  void addPriorityEventHandler(PhLayerComponent *handler);
  void removePriorityEventHandler(PhLayerComponent *handler);

  // Picking: nodes seen at the canvas-space point (PhLayer::isShownAt),
  // topmost (draw stacking order) first. Nodes carrying any excludeFlags bit
  // are skipped; hidden/inactive and locked nodes never hit -- a lock is a
  // person putting a finished thing out of the way, so the pick carries on to
  // whatever is behind it.
  PhLayer *pickLayer(const PhVector2f &canvasPos,
                     uint32_t excludeFlags = 0) const;
  std::vector<PhLayer *> pickAllLayers(const PhVector2f &canvasPos,
                                       uint32_t excludeFlags = 0) const;
  // Nodes a marquee between two canvas-space corners takes, topmost first.
  // Touching is enough, except for a canvas, which has to be inside: a canvas
  // is where content lives, so a marquee dragged across one is after what is
  // in it.
  std::vector<PhLayer *> pickLayersInRect(const PhVector2f &corner0,
                                          const PhVector2f &corner1,
                                          uint32_t excludeFlags = 0) const;

  // Hover-highlighted node (maintained by the editor view; rendered as a
  // viewport overlay outline). Cleared automatically when the node goes away.
  void setHoverLayer(PhLayer *node);
  PhLayer *hoverLayer() const;

  // Fit all canvases into the viewport at the given coverage (e.g. 0.9 =
  // canvases span 90% of the viewport), centered. They stay so when the
  // viewport becomes another size (PhViewportResizeEvent), until the view is
  // moved or zoomed.
  void fitView(float coverage = 0.9f);
  bool isViewFitted() const;
  // What the viewport just holds while it is; (0, 0) otherwise.
  PhVector2f fittedSize() const;

  // Whether drags in this scene are pulled onto the lines worth landing on
  // (phCollectLayerSnapLines). Editor state like the view transform, not
  // authored content: it is never serialized, and headless nothing drags.
  void setSnapEnabled(bool enabled);
  bool isSnapEnabled() const;

  // Viewport transform state (maintained by PhCanvasControllerLayerComponent).
  void setViewZoom(float zoom);
  float viewZoom() const;
  void setViewOffset(float x, float y);
  float viewOffsetX() const;
  float viewOffsetY() const;
  void setViewportSize(int w, int h);
  int viewportWidth() const;
  int viewportHeight() const;

  void removeLayerSafe(PhLayer *node);
  void flushPendingDeletions() override;
  std::vector<PhObject *> collectObjects() const override;

protected:
  void onSceneLoad() override;
  void onSceneUnload() override;
  void onSceneStart() override;
  void onSceneStop() override;
  void onSceneUpdate(double deltaTime) override;
  void onSceneEvent(const PhEvent &event) override;

private:
  // Flatten the subtree into back-to-front draw order: each node is emitted
  // before its children (children render on top), and siblings draw in
  // hierarchy order (the last in front).
  void collectRenderLayers(PhLayer *parent, std::vector<PhLayer *> &out) const;
};
