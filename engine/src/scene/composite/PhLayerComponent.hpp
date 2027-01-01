#pragma once

#include "core/PhVectorPath.hpp" // PhVectorTransform
#include "math/PhMatrix.hpp"
#include "math/PhRect.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhComponent.hpp"
#include "scene/composite/PhLayerFrame.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhLayer;
class PhGpuCommandBuffer;
class PhGpuUploads;
class PhTextSession;
class PhVectorCanvas2d;
struct PhLayerPointer;
struct PhTextInput;
enum class PhGpuTextureFormat : uint8_t;

class PH_API PhLayerComponent : public PhComponent {
public:
  PhLayerComponent();
  ~PhLayerComponent() override;

  PhLayer *layer() const;

  // Drawable components (sprite, text, ...) override these. The scene drives
  // every component through this interface, so it needs no per-type knowledge.
  // `colorFormat` is the open pass's: a pipeline is built for its target, and a
  // float one takes linear light (an HDR scene's canvas, phHoldsLinearLight).
  virtual void render2d(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho,
                        PhGpuTextureFormat colorFormat) {}
  // Whether it draws in render2d at all: one that overrides that has to say so
  // here, or it is not asked.
  virtual bool draws2d() const { return false; }

  // What is made of paths takes them down on `canvas` instead, whose pixels
  // `toPixels` takes the scene's places to: all such layers that lie over one
  // another are drawn at once. False where render2d is to draw it, and then
  // `canvas` is as it was. Where there is no canvas (what only the editor's
  // view shows) render2d is asked all the same.
  virtual bool drawPaths2d(PhVectorCanvas2d & /*canvas*/,
                           const PhMatrix4f & /*toPixels*/) {
    return false;
  }

  // Whether render2d also draws in a pass with a stencil, which it leaves alone
  // (PhGpuCommandBuffer::depthStencilFormat): then it needs no pass of its own
  // between what is made of paths. PhShapeRenderer2d does.
  virtual bool drawsBesidePaths2d() const { return false; }
  // Whether render2d would rather have that stencil right now, which is of
  // nothing then and has to be so afterwards. For one that draws beside paths.
  virtual bool wantsStencil2d() { return false; }

  // Around all that render2d would draw now, in the places `toPixels` takes the
  // scene's to; empty where that is nothing. None: it does not say, and that is
  // anywhere. By this what is drawn as one gets a picture no larger than it has
  // to be, and what is outside of it is cut off.
  virtual std::optional<PhRectf>
  drawnWithin2d(const PhMatrix4f & /*toPixels*/) {
    return std::nullopt;
  }

  // Editor overlays (gizmo, warp handles, guides, ...) draw on top of the scene
  // after all canvases, with the scene world→clip projection. Never part of the
  // picture that leaves the machine -- that is render2d.
  virtual void renderOverlay(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) {}

  // Whether this overlay belongs to the scene rather than to whatever is
  // selected. The editors (gizmo, warp handles) are attached to the selected
  // node and register themselves as priority handlers, so they answer false;
  // an authored aid like a guide is part of the document and has to be drawn
  // whenever the scene is shown, whether or not anyone clicked it.
  virtual bool drawsSceneOverlay() const { return false; }

  // Where on its layer it shows something, where that is not the layer's
  // rectangle: letters along a path, copies beside the first. Each takes
  // (0, 0)-(1, 1), Y up, to a part of that rectangle, or to what is outside of
  // it, in the same places. None: the rectangle. By this a click finds the
  // layer (PhLayer::isShownAt).
  virtual std::vector<PhVectorTransform> shownParts() const { return {}; }
  // How far past them it may draw, in pixels of the layer: half of the line
  // around it.
  virtual float shownBeyond() const { return 0.0f; }
  // The frame around what it shows, in the same places, where the layer's
  // rectangle has nothing to do with where that is.
  virtual std::optional<PhLayerFrame> shownFrame() const {
    return std::nullopt;
  }

  // --- Children -------------------------------------------------------------

  // Whether this component draws its node's children itself right now, into a
  // pass of its own. Whatever draws the node then stops there rather than
  // descending (a canvas does the same for a canvas inside it).
  virtual bool drawsChildren() const { return false; }

  // Whether it makes one picture of its node and all in it, which is faded,
  // blended and worked on as a whole (PhLayer::isDrawnAsOne).
  virtual bool drawsAsOne() const { return false; }

  // Draw what has to exist before the pass that shows it. Called for the
  // components of every node about to be drawn, before that pass opens -- a
  // render pass cannot be opened inside another.
  virtual void renderOffscreen2d(PhGpuCommandBuffer & /*cb*/) {}

  // After that, for those that draw in render2d: what it is about to draw from
  // and the GPU does not have yet, to be sent with that of all others. What is
  // not sent here render2d sends by itself, which takes much longer.
  virtual void upload2d(PhGpuUploads & /*uploads*/) {}

  // --- Pointer --------------------------------------------------------------

  // Whether a pointer on the layer is for this component: a control on a panel
  // (PhControlLayerComponent). It is then not for what is under the layer.
  virtual bool takesPointer() const { return false; }
  // Whether it is open now, as a menu is: over everything else of its canvas,
  // and a pointer anywhere on that is for it.
  virtual bool isOpen() const { return false; }
  // While the scene plays, on its thread.
  virtual void onPointer(const PhLayerPointer & /*pointer*/) {}
  // Whether it is told of a pointer that moves over it without pressing it,
  // too, and with a Cancel that it has left.
  virtual bool takesHover() const { return false; }

  // For a script on a layer that takes the pointer, whichever component of it
  // does. Whoever pressed it is told of here until the release, wherever that
  // is.
  virtual void onPointerDown(const PhLayerPointer &pointer);
  virtual void onPointerUp(const PhLayerPointer &pointer);
  virtual void onPointerMove(const PhLayerPointer &pointer); // while pressed
  virtual void onPointerScroll(const PhLayerPointer &pointer);

  // --- Text -----------------------------------------------------------------

  // Whether what is typed goes into it once it is pressed.
  virtual bool takesText() const { return false; }
  // For one with several places to type in among other things: a row each of a
  // property panel. What is typed goes to the place of that name.
  struct TextPlace {
    std::string name;
    // In the layer's pixels, from its top-left; empty while it is out of sight.
    PhRectf rect;
    std::string text;
    bool operator==(const TextPlace &other) const = default;
  };
  virtual std::vector<TextPlace> textPlaces() const { return {}; }
  // At an output window it is typed into the component itself, from the press
  // that gives it the keyboard to where either has had enough (PhTextSession).
  virtual void beginTyping(std::shared_ptr<PhTextSession> /*session*/) {}
  virtual void onTextInput(const PhTextInput & /*input*/) {}
  // What was typed is kept.
  virtual void endTyping(const std::shared_ptr<PhTextSession> & /*session*/) {}

  // Start over: whatever this plays over time goes back to its beginning.
  // Asked by whoever shows it anew -- a switcher selecting a branch.
  virtual void onRewind() {}

  // The size this component wants its node to be, asked once when it is added
  // to a node nobody has sized yet. Zero means "no opinion", which is what
  // almost every component says.
  //
  // A suggestion, never a correction: a size that has been chosen -- by an
  // author, a drag, or a restored scene -- is never overwritten, so this can
  // be opinionated without being in the way.
  virtual PhVector2f preferredLayerSize() const { return {0.0f, 0.0f}; }

  // Whether the layer's size is what this component holds, always (a text's
  // is its letters'). A layout then places the layer and leaves its size.
  virtual bool keepsLayerSize() const { return false; }
};
