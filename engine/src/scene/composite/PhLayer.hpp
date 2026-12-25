#pragma once

#include "core/PhVectorPath.hpp" // PhVectorTransform
#include "math/PhMatrix.hpp"
#include "math/PhRect.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhSceneNode.hpp"
#include "scene/composite/PhLayerFrame.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class PhLayerComponent;

// Where a layout (PhLayoutLayerComponent) has a layer, and what it makes of its
// size: a side it does not say is the layer's own.
struct PH_API PhLayerPlacement {
  PhVector2f position{0.0f, 0.0f};
  std::optional<float> width;
  std::optional<float> height;
  bool operator==(const PhLayerPlacement &) const = default;
};

/**
 * @brief A layer of a composite scene
 *
 * A node of the compositor: a surface with a size, a pivot and an opacity on
 * top of the tree and components every node has (PhSceneNode).
 */
class PH_API PhLayer : public PhSceneNodeOf<PhLayer, PhLayerComponent> {
private:
  // Ask the components what size this node should be, and take the first
  // answer -- but only while nobody has chosen one. Run when a component is
  // added and again when the node is parented, because a preference that
  // depends on the parent cannot be answered before there is one.
  void applyPreferredSize();

  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  bool acceptsComponent(const PhComponent &component) const override;
  bool acceptsChild(const PhSceneNode &child) const override;
  std::unique_ptr<PhSceneNode> makeNode(const std::string &name) const override;

protected:
  std::shared_ptr<PhComponent>
  makeComponent(const std::string &typeName) const override;
  bool coversTransformProperty(std::string_view name) const override {
    return isTransformProperty(name);
  }
  void onParentChanged() override;
  void onComponentAdded(PhComponent &component) override;

public:
  // The layer's own position and size, not the layout's.
  void writeSavedState(PhArchive &node,
                       const PhArchiveRefResolver &refs) const override;
  // What a layout decides is not for an editor to change either.
  bool isPropertyLocked(std::string_view name) const override;

  // Placed by its parent's layout: position() and size() are then the layout's.
  // What is set meanwhile is the layer's own, which is what is saved and what
  // it goes back to once nothing places it (nullopt).
  void setPlacement(const std::optional<PhLayerPlacement> &placement);
  const std::optional<PhLayerPlacement> &placement() const;
  bool isPlaced() const { return placement().has_value(); }
  // What that decides, by the names an edit has: "position", "size.x".
  std::vector<std::string> placedProperties() const;
  const PhVector2f &ownPosition() const;
  const PhVector2f &ownSize() const;

  PhLayer();
  explicit PhLayer(const std::string &name);
  ~PhLayer() override;

  // Transform
  const PhVector2f &position() const;
  void setPosition(const PhVector2f &pos);
  float rotation() const; // degrees
  void setRotation(float deg);
  const PhVector2f &scale() const;
  void setScale(const PhVector2f &scale);
  const PhVector2f &size() const; // bounding box in canvas pixels
  void setSize(const PhVector2f &size);
  // Whether anyone has *chosen* this node's size -- an author, a drag, or a
  // restored scene. setSize is choosing; setSizeIfUnauthored is not.
  bool hasAuthoredSize() const;
  // Fill in a size while nobody has chosen one, without that counting as a
  // choice. A filled-in size stays fillable, so a layer sized to its parent can
  // still take the size of the content that arrives afterwards, and a new
  // source can resize it again.
  //
  // ⚠️ This distinction is the whole of it. Doing this through setSize made the
  // first fit look like a decision, which meant a *restored* scene -- whose
  // size very much was a decision -- was overwritten the moment its media
  // loaded.
  void setSizeIfUnauthored(const PhVector2f &size);
  const PhVector2f &pivot() const; // normalized (0-1), default {0.5, 0.5}
  void setPivot(const PhVector2f &pivot);
  float opacity() const; // 0-1
  void setOpacity(float opacity);
  // Whether it is one picture with all in it, by a component of it: a group, a
  // blur (PhLayerComponent::drawsAsOne).
  bool isDrawnAsOne() const;
  // What its components draw themselves with: the opacity, or 1 where that
  // fades the one picture they are in.
  float drawnOpacity() const;

  // World frame (parent chain * local TRS), excluding this node's size/pivot.
  // This is the coordinate frame children attach to.
  PhMatrix4f worldMatrix() const;
  // Full matrix for drawing this node's quad: world frame * size * -pivot.
  PhMatrix4f renderMatrix() const;
  // Local-space rect (size/pivot), in this node's own frame: origin at
  // -pivot*size, extent = size.
  PhRectf localBounds() const;
  // Axis-aligned canvas-space rect enclosing the local bounds after the world
  // frame transform.
  PhRectf worldBounds() const;
  // True when the canvas-space point lies inside this node's bounds
  // (the size/pivot rect placed by the world frame).
  bool containsPoint(const PhVector2f &canvasPos) const;
  // Where it is seen, which may be beside those bounds
  // (PhLayerComponent::shownParts): each takes (0, 0)-(1, 1) to the canvas.
  // The bounds where no component says otherwise.
  std::vector<PhVectorTransform> shownParts() const;
  // True when the canvas-space point lies in one of them.
  bool isShownAt(const PhVector2f &canvasPos) const;
  // Axis-aligned canvas-space rect enclosing them.
  PhRectf shownBounds() const;
  // What an editor has its handles on where a component says so, in the places
  // of localBounds(), which it is otherwise.
  std::optional<PhLayerFrame> shownFrame() const;
  // The one or the other.
  PhRectf frameRect() const;
  // Axis-aligned canvas-space rect enclosing that.
  PhRectf worldFrame() const;

  PhLayer *createChild(const std::string &name = "Layer");

  // Every component of this subtree starts over (PhLayerComponent::onRewind).
  void rewind();
  // The properties the transform lock covers.
  static bool isTransformProperty(std::string_view name);
};
