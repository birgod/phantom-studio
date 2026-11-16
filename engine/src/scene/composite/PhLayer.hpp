#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhRect.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhSceneNode.hpp"

#include <memory>
#include <string>
#include <string_view>

class PhLayerComponent;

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
  bool acceptsComponent(const PhNodeComponent &component) const override;
  bool acceptsChild(const PhSceneNode &child) const override;
  std::unique_ptr<PhSceneNode> makeNode(const std::string &name) const override;

protected:
  std::shared_ptr<PhNodeComponent>
  makeComponent(const std::string &typeName) const override;
  bool coversTransformProperty(std::string_view name) const override {
    return isTransformProperty(name);
  }
  void onParentChanged() override;
  void onComponentAdded(PhNodeComponent &component) override;

public:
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

  // World frame (parent chain * local TRS), excluding this node's size/pivot.
  // This is the coordinate frame children attach to.
  PhMatrix4f getWorldMatrix() const;
  // Full matrix for drawing this node's quad: world frame * size * -pivot.
  PhMatrix4f getRenderMatrix() const;
  // Local-space rect (size/pivot), in this node's own frame: origin at
  // -pivot*size, extent = size.
  PhRectf localBounds() const;
  // Axis-aligned canvas-space rect enclosing the local bounds after the world
  // frame transform.
  PhRectf worldBounds() const;
  // True when the canvas-space point lies inside this node's bounds
  // (the size/pivot rect placed by the world frame).
  bool containsPoint(const PhVector2f &canvasPos) const;

  PhLayer *createChild(const std::string &name = "Layer");

  // Every component of this subtree starts over (PhLayerComponent::onRewind).
  void rewind();
  // The properties the transform lock covers.
  static bool isTransformProperty(std::string_view name);
};
