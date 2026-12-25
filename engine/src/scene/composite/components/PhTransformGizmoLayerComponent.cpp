#include "scene/composite/components/PhTransformGizmoLayerComponent.hpp"

#include "PhEngine.hpp"
#include "command/PhCommandServer.hpp"
#include "command/property/PhSetPropertyCommand.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerSnapLines.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

static constexpr float kHandleHalfSize = 5.0f;      // viewport pixels
static constexpr float kRotHandleRadius = 6.0f;     // viewport pixels
static constexpr float kRotHandleOffset = 30.0f;    // viewport px above top
static constexpr float kHitRadius = 8.0f;           // viewport pixels
static constexpr float kOutlineThickness = 1.5f;    // viewport pixels
static constexpr float kSnapThresholdPx = 10.0f;    // resize, viewport px
static constexpr float kMoveSnapThresholdPx = 6.0f; // move, viewport px
static constexpr float kRotateSnapStepDeg = 15.0f;  // Shift: quantized step
static constexpr float kRotateSnapRangeDeg = 3.0f;  // default: pull-in range

static const PhColor kGizmoColor{1.0f, 0.0f, 0.0f, 1.0f};

// Out-of-canvas indicator: diagonal stripes over the parts of the selected
// node that fall outside the canvas (cut off in the output), OBS-style.
static constexpr float kStripeSpacingPx = 28.0f; // viewport px
static constexpr float kStripeWidthPx = 12.0f;   // viewport px
static const PhColor kStripeColor{0.85f, 0.85f, 0.85f, 0.35f};

static PhCursorShape resizeCursorForDirection(const PhVector2f &from,
                                              const PhVector2f &to,
                                              PhCursorShape fallback) {
  const float dx = to.x() - from.x();
  const float dy = to.y() - from.y();
  if (std::abs(dx) + std::abs(dy) < 1e-4f)
    return fallback;

  float angle = std::atan2(dy, dx);
  if (angle < 0.0f)
    angle += std::numbers::pi_v<float>;

  const int direction = static_cast<int>(std::round(
                            angle / (std::numbers::pi_v<float> * 0.25f))) %
                        4;
  switch (direction) {
  case 0:
    return PhCursorShape::ResizeH;
  case 1:
    return PhCursorShape::ResizeNWSE;
  case 2:
    return PhCursorShape::ResizeV;
  default:
    return PhCursorShape::ResizeNESW;
  }
}

static PhCursorShape resizeCursorForCorner(const PhVector2f &corner,
                                           const PhVector2f &edgeA,
                                           const PhVector2f &edgeB,
                                           PhCursorShape fallback) {
  PhVector2f a = corner - edgeA;
  PhVector2f b = corner - edgeB;
  const float aLength = a.norm();
  const float bLength = b.norm();
  if (aLength < 1e-4f || bLength < 1e-4f)
    return fallback;

  const PhVector2f direction = a / aLength + b / bLength;
  return resizeCursorForDirection({}, direction, fallback);
}

// ---------------------------------------------------------------------------
// Impl
// ---------------------------------------------------------------------------
enum class DragMode2d { None, Move, Rotate, Resize };

struct PhTransformGizmoLayerComponent::Impl {
  // A selected node other than the gizmo's own, as it was when the drag began.
  // Held by id: the drag spans many events, and the node may go between them.
  struct Follower {
    std::string id;
    PhVector2f position; // parent-local
    float rotation = 0.0f;
    PhVector2f canvasPosition;
    PhVector2f size;
    PhVector2f axis{1.0f, 0.0f}; // its local x, in canvas space
    bool isCarrier = false;      // not selected, but one that is goes by it
  };

  PhLayer *resolve(const PhLayer &leader, const std::string &id) const;
  // The layer that has to move for this one to be seen to
  // (PhLayerFrame::carrierId), if it is another.
  PhLayer *carrierOf(const PhLayer &layer) const;
  // Whether that is there but cannot be moved.
  bool isHeld(const PhLayer &layer) const;
  // Whether the canvas-space point is on the body of the leader or of anyone
  // selected with it -- whatever is drawn in front of it there.
  bool selectionContains(const PhLayer &leader, const PhVector2f &point) const;
  // `withLeader`: the gizmo's own node is one of them too (a group drag,
  // where everyone moves by the same rule about the selection's box). What a
  // selected one is carried by is always one.
  void gatherFollowers(PhLayer &leader, bool withLeader = false);
  // Move and turn the followers the way the leader has gone since the press:
  // by `canvasDelta`, then by `degrees` about `pivot` (canvas space).
  void moveFollowers(PhLayer &leader, const PhVector2f &canvasDelta,
                     float degrees, const PhVector2f &pivot);
  // Scale the followers about `fixed` (canvas space) by `factor` along the
  // canvas axes. A rotated one takes the scale along its own axes in
  // proportion to how they lie along the canvas's, so it never shears.
  void scaleFollowers(PhLayer &leader, const PhVector2f &fixed,
                      const PhVector2f &factor);
  void commitFollowers(PhLayer &leader, PhCommandServer *cs);
  // What snapping leaves out: everything that moves.
  std::vector<const PhLayer *> moving(const PhLayer &leader) const;
  // The canvas-space box around the whole selection, when it is more than the
  // gizmo's own node: the frame the handles stand on.
  std::optional<PhRectf> selectionBounds(const PhLayer &leader) const;
  // The box around what is moving now.
  PhRectf movingBounds(const PhLayer &leader) const;

  std::vector<std::string> selection;
  std::vector<Follower> followers;
  bool pressedBody = false;

  // Draw order: stripes (out-of-canvas) → outline → handles on top.
  PhPrimitiveBatch stripeBatch;
  PhPrimitiveBatch outlineBatch;
  PhPrimitiveBatch handleBatch;

  DragMode2d dragMode = DragMode2d::None;
  PhTransformGizmoLayerHandle resizeHandle = PhTransformGizmoLayerHandle::None;
  PhTransformGizmoLayerHandle highlightHandle =
      PhTransformGizmoLayerHandle::None;

  // Move
  PhVector2f moveDragStartLocal;
  PhVector2f moveDragStartPos;

  // Rotate
  float rotateDragStartAngle = 0.0f;
  float rotateDragStartNodeRot = 0.0f;
  PhVector2f rotatePivotLocal;

  // Group: the drag moves the whole selection about its box (canvas space).
  bool group = false;
  PhVector2f groupStartMouse;
  PhVector2f groupPivot;  // rotate: the box's centre
  PhVector2f groupFixed;  // resize: the handle opposite the dragged one
  PhVector2f groupHandle; // resize: where the dragged handle started
  float groupStartAngle = 0.0f;

  // Resize
  PhVector2f resizeDragFixedLocal;
  PhVector2f resizeDragStartExtent; // from one side of the frame to the other
  PhVector2f resizeDragStartSize;
  PhVector2f resizeDragStartPos;
  float resizeDragStartRot = 0.0f;
};

PhTransformGizmoLayerComponent::PhTransformGizmoLayerComponent()
    : _impl(std::make_unique<Impl>()) {
  setFlag(PhComponentFlag::EditorOnly);
}
PhTransformGizmoLayerComponent::~PhTransformGizmoLayerComponent() = default;

bool PhTransformGizmoLayerComponent::pressedBody() const {
  return _impl->pressedBody;
}

bool PhTransformGizmoLayerComponent::isDragging() const {
  return _impl->dragMode != DragMode2d::None;
}
PhTransformGizmoLayerHandle
PhTransformGizmoLayerComponent::highlightHandle() const {
  return _impl->highlightHandle;
}

PhCursorShape PhTransformGizmoLayerComponent::desiredCursor() const {
  const auto handles = computeHandlesViewport();
  switch (_impl->highlightHandle) {
  case PhTransformGizmoLayerHandle::RotateHandle:
    return PhCursorShape::Rotate;
  case PhTransformGizmoLayerHandle::TL:
    return resizeCursorForCorner(handles.tl, handles.tc, handles.ml,
                                 PhCursorShape::ResizeNESW);
  case PhTransformGizmoLayerHandle::BR:
    return resizeCursorForCorner(handles.br, handles.bc, handles.mr,
                                 PhCursorShape::ResizeNESW);
  case PhTransformGizmoLayerHandle::TR:
    return resizeCursorForCorner(handles.tr, handles.tc, handles.mr,
                                 PhCursorShape::ResizeNWSE);
  case PhTransformGizmoLayerHandle::BL:
    return resizeCursorForCorner(handles.bl, handles.bc, handles.ml,
                                 PhCursorShape::ResizeNWSE);
  case PhTransformGizmoLayerHandle::TC:
  case PhTransformGizmoLayerHandle::BC:
    return resizeCursorForDirection(handles.tc, handles.bc,
                                    PhCursorShape::ResizeV);
  case PhTransformGizmoLayerHandle::ML:
  case PhTransformGizmoLayerHandle::MR:
    return resizeCursorForDirection(handles.ml, handles.mr,
                                    PhCursorShape::ResizeH);
  case PhTransformGizmoLayerHandle::Body:
    return PhCursorShape::Move;
  default:
    return PhCursorShape::Default;
  }
}

void PhTransformGizmoLayerComponent::onStart() {}
void PhTransformGizmoLayerComponent::onStop() { invalidateGpu(); }

// ---------------------------------------------------------------------------
// Coordinate helpers
// ---------------------------------------------------------------------------
// "Canvas space" here is the scene world frame (== the parent frame of a node
// parented to the scene root).
PhVector2f PhTransformGizmoLayerComponent::viewportToCanvas(float vpX,
                                                            float vpY) const {
  auto *s = static_cast<PhSceneComposite *>(layer()->scene());
  if (!s)
    return {};
  return s->viewportToWorld(vpX, vpY);
}

PhVector2f PhTransformGizmoLayerComponent::canvasToViewport(float cx,
                                                            float cy) const {
  auto *s = static_cast<PhSceneComposite *>(layer()->scene());
  if (!s)
    return {};
  float vpCx = s->viewportWidth() * 0.5f;
  float vpCy = s->viewportHeight() * 0.5f;
  float z = s->viewZoom();
  float ox = s->viewOffsetX(), oy = s->viewOffsetY();
  float vx = cx * z + vpCx + ox;
  float vy = -cy * z + vpCy + oy;
  return {vx, vy};
}

PhVector2f PhTransformGizmoLayerComponent::rotateLocal(float lx, float ly,
                                                       float deg) const {
  float rad = deg * std::numbers::pi_v<float> / 180.0f;
  float c = std::cos(rad), s = std::sin(rad);
  return {lx * c - ly * s, lx * s + ly * c};
}

// ---------------------------------------------------------------------------
// Parent-local conversions
// The gizmo operates in the node's parent frame: a node with no parent (or
// parented to the scene root) keeps the identity frame == canvas space.
// ---------------------------------------------------------------------------
static PhVector2f transformPoint2d(const PhMatrix4f &m, const PhVector2f &p) {
  return {m(0, 0) * p.x() + m(0, 1) * p.y() + m(0, 3),
          m(1, 0) * p.x() + m(1, 1) * p.y() + m(1, 3)};
}

std::optional<PhRectf>
PhTransformGizmoLayerComponent::containingCanvasBounds() const {
  for (auto *n = layer() ? layer()->parent() : nullptr; n; n = n->parent()) {
    if (n->getComponent<PhCanvasLayerComponent>())
      return n->worldBounds();
  }
  return std::nullopt;
}

namespace {

PhMatrix4f parentWorldOf(const PhLayer &node) {
  return node.parent() ? node.parent()->worldMatrix() : PhMatrix4f::Identity();
}

// The sides of the frame of a layer from its position, before it is turned.
struct Sides {
  float l, r, t, b;
};
Sides sidesOf(const PhLayer &layer) {
  const PhRectf frame = layer.frameRect();
  const PhVector2f &scale = layer.scale();
  return {frame.min().x() * scale.x(), frame.max().x() * scale.x(),
          frame.min().y() * scale.y(), frame.max().y() * scale.y()};
}

// A locked layer, one whose transform is locked, or one that a layout places is
// not moved here.
bool holdsStill(const PhLayer &layer) {
  return layer.isTransformLockedInHierarchy() || layer.isPlaced();
}

} // namespace

PhLayer *
PhTransformGizmoLayerComponent::Impl::resolve(const PhLayer &leader,
                                              const std::string &id) const {
  auto *scene = leader.scene();
  return scene ? dynamic_cast<PhLayer *>(scene->findObjectById(id)) : nullptr;
}

PhLayer *
PhTransformGizmoLayerComponent::Impl::carrierOf(const PhLayer &layer) const {
  const auto frame = layer.shownFrame();
  return frame && !frame->carrierId.empty() ? resolve(layer, frame->carrierId)
                                            : nullptr;
}

bool PhTransformGizmoLayerComponent::Impl::isHeld(const PhLayer &layer) const {
  const PhLayer *carrier = carrierOf(layer);
  return carrier && holdsStill(*carrier);
}

bool PhTransformGizmoLayerComponent::Impl::selectionContains(
    const PhLayer &leader, const PhVector2f &point) const {
  // In the frame the handles are on, or where it is seen.
  const auto isOn = [&](const PhLayer &node) {
    return node.frameRect().contains(
               transformPoint2d(node.worldMatrix().inverse(), point)) ||
           node.isShownAt(point);
  };
  if (isOn(leader))
    return true;
  for (const auto &id : selection)
    if (auto *node = resolve(leader, id); node && node != &leader &&
                                          node->isShown() &&
                                          !holdsStill(*node) && isOn(*node))
      return true;
  return false;
}

void PhTransformGizmoLayerComponent::Impl::gatherFollowers(PhLayer &leader,
                                                           bool withLeader) {
  followers.clear();
  std::vector<PhLayer *> nodes;
  for (const auto &id : selection)
    if (auto *node = resolve(leader, id); node && node != &leader)
      nodes.push_back(node);
  std::vector<PhLayer *> carriers;
  for (size_t i = 0, count = nodes.size(); i <= count; ++i)
    if (auto *carrier = carrierOf(i < count ? *nodes[i] : leader);
        carrier && carrier != &leader &&
        std::ranges::find(carriers, carrier) == carriers.end())
      carriers.push_back(carrier);
  const auto isOneOf = [](const std::vector<PhLayer *> &all,
                          const PhLayer *node) {
    return std::ranges::find(all, node) != all.end();
  };
  const std::vector<PhLayer *> selected = nodes;
  for (PhLayer *carrier : carriers)
    if (!isOneOf(nodes, carrier))
      nodes.push_back(carrier);
  const auto follow = [&](PhLayer &node) {
    const PhMatrix4f parent = parentWorldOf(node);
    const float radians = node.rotation() * std::numbers::pi_v<float> / 180.0f;
    PhVector2f axis(
        parent(0, 0) * std::cos(radians) + parent(0, 1) * std::sin(radians),
        parent(1, 0) * std::cos(radians) + parent(1, 1) * std::sin(radians));
    const float length = axis.norm();
    followers.push_back(
        {node.id(), node.position(), node.rotation(),
         transformPoint2d(parent, node.position()), node.size(),
         length > 1e-6f ? PhVector2f(axis / length) : PhVector2f(1.0f, 0.0f),
         &node != &leader && !isOneOf(selected, &node)});
  };

  auto isAncestor = [](const PhLayer *ancestor, const PhLayer *node) {
    for (auto *p = node->parent(); p; p = p->parent())
      if (p == ancestor)
        return true;
    return false;
  };
  // One that carries the gizmo's own and is above it takes it along.
  const bool isTaken = std::ranges::any_of(carriers, [&](PhLayer *carrier) {
    return isAncestor(carrier, &leader) && !holdsStill(*carrier);
  });
  if (withLeader && !isTaken)
    follow(leader);
  for (auto *node : nodes) {
    // A node under another that moves is carried by it; one above the gizmo's
    // own would carry that one along a second time.
    if (isAncestor(&leader, node) ||
        (isAncestor(node, &leader) && !isOneOf(carriers, node)) ||
        holdsStill(*node) ||
        std::ranges::any_of(nodes, [&](const PhLayer *other) {
          return isAncestor(other, node);
        }))
      continue;
    follow(*node);
  }
}

void PhTransformGizmoLayerComponent::Impl::moveFollowers(
    PhLayer &leader, const PhVector2f &canvasDelta, float degrees,
    const PhVector2f &pivot) {
  const float radians = degrees * std::numbers::pi_v<float> / 180.0f;
  const float c = std::cos(radians);
  const float s = std::sin(radians);
  for (const auto &follower : followers) {
    auto *node = resolve(leader, follower.id);
    if (!node)
      continue;
    const PhVector2f offset = follower.canvasPosition - pivot;
    const PhVector2f canvas = pivot + canvasDelta +
                              PhVector2f(c * offset.x() - s * offset.y(),
                                         s * offset.x() + c * offset.y());
    node->setPosition(transformPoint2d(parentWorldOf(*node).inverse(), canvas));
    node->setRotation(follower.rotation + degrees);
  }
}

void PhTransformGizmoLayerComponent::Impl::scaleFollowers(
    PhLayer &leader, const PhVector2f &fixed, const PhVector2f &factor) {
  for (const auto &follower : followers) {
    auto *node = resolve(leader, follower.id);
    if (!node)
      continue;
    const PhVector2f offset = follower.canvasPosition - fixed;
    const PhVector2f canvas =
        fixed + PhVector2f(offset.x() * factor.x(), offset.y() * factor.y());
    node->setPosition(transformPoint2d(parentWorldOf(*node).inverse(), canvas));
    const float xx = follower.axis.x() * follower.axis.x();
    const float yy = follower.axis.y() * follower.axis.y();
    const PhVector2f along(xx * factor.x() + yy * factor.y(),
                           yy * factor.x() + xx * factor.y());
    node->setSize({std::max(1.0f, follower.size.x() * along.x()),
                   std::max(1.0f, follower.size.y() * along.y())});
  }
}

std::optional<PhRectf> PhTransformGizmoLayerComponent::Impl::selectionBounds(
    const PhLayer &leader) const {
  std::optional<PhRectf> bounds;
  int count = 0;
  const auto add = [&](const PhLayer &node) {
    const PhRectf b = node.worldFrame();
    bounds = bounds ? bounds->merged(b) : b;
    ++count;
  };
  add(leader);
  for (const auto &id : selection)
    if (auto *node = resolve(leader, id); node && node != &leader)
      add(*node);
  if (count < 2)
    return std::nullopt;
  return bounds;
}

PhRectf PhTransformGizmoLayerComponent::Impl::movingBounds(
    const PhLayer &leader) const {
  PhRectf bounds = leader.worldFrame();
  for (const auto &follower : followers)
    if (const auto *node = resolve(leader, follower.id);
        node && !follower.isCarrier)
      bounds = bounds.merged(node->worldFrame());
  return bounds;
}

void PhTransformGizmoLayerComponent::Impl::commitFollowers(
    PhLayer &leader, PhCommandServer *cs) {
  for (const auto &follower : followers) {
    auto *node = resolve(leader, follower.id);
    if (!node)
      continue;
    // Put it back where it was, so the commands are what move it.
    const PhVector2f position = node->position();
    const float rotation = node->rotation();
    const PhVector2f size = node->size();
    node->setPosition(follower.position);
    node->setRotation(follower.rotation);
    if (size != follower.size)
      node->setSize(follower.size);
    if (!cs)
      continue;
    if (size != follower.size)
      cs->execute(std::make_unique<PhSetPropertyCommand>(
          node, "size", PhVariant(std::make_shared<PhVector2f>(follower.size)),
          PhVariant(std::make_shared<PhVector2f>(size))));
    const PhVariant oldPosition(
        std::make_shared<PhVector2f>(follower.position));
    const PhVariant newPosition(std::make_shared<PhVector2f>(position));
    if (!PhReflectionArchive::valueEquals(oldPosition, newPosition))
      cs->execute(std::make_unique<PhSetPropertyCommand>(
          node, "position", oldPosition, newPosition));
    if (rotation != follower.rotation)
      cs->execute(std::make_unique<PhSetPropertyCommand>(
          node, "rotation", PhVariant(follower.rotation), PhVariant(rotation)));
  }
  followers.clear();
}

std::vector<const PhLayer *>
PhTransformGizmoLayerComponent::Impl::moving(const PhLayer &leader) const {
  std::vector<const PhLayer *> nodes{&leader};
  for (const auto &follower : followers)
    if (auto *node = resolve(leader, follower.id); node && node != &leader)
      nodes.push_back(node);
  return nodes;
}

void PhTransformGizmoLayerComponent::setSelection(
    std::vector<std::string> objectIds) {
  _impl->selection = std::move(objectIds);
}

PhMatrix4f PhTransformGizmoLayerComponent::parentWorldMatrix() const {
  auto *node = layer();
  auto *parent = node ? node->parent() : nullptr;
  return parent ? parent->worldMatrix() : PhMatrix4f::Identity();
}

PhVector2f
PhTransformGizmoLayerComponent::localToCanvas(const PhVector2f &p) const {
  return transformPoint2d(parentWorldMatrix(), p);
}

PhVector2f
PhTransformGizmoLayerComponent::canvasToLocal(const PhVector2f &p) const {
  return transformPoint2d(parentWorldMatrix().inverse(), p);
}

PhVector2f PhTransformGizmoLayerComponent::viewportToLocal(float vpX,
                                                           float vpY) const {
  return canvasToLocal(viewportToCanvas(vpX, vpY));
}

PhVector2f
PhTransformGizmoLayerComponent::localToViewport(const PhVector2f &p) const {
  auto c = localToCanvas(p);
  return canvasToViewport(c.x(), c.y());
}

// ---------------------------------------------------------------------------
// Handle positions
// ---------------------------------------------------------------------------
PhTransformGizmoLayerComponent::HandlePositions
PhTransformGizmoLayerComponent::computeHandlesLocal() const {
  HandlePositions h;
  auto *node = layer();
  if (!node)
    return h;

  // Several selected: the handles stand on the box around all of them, in
  // canvas space (brought into the node's parent frame like everything else).
  if (const auto box = _impl->selectionBounds(*node)) {
    const float l = box->min().x(), r = box->max().x();
    const float t = box->min().y(), b = box->max().y();
    const float mx = (l + r) * 0.5f, my = (t + b) * 0.5f;
    auto *scene = static_cast<PhSceneComposite *>(node->scene());
    const float zoom =
        scene && scene->viewZoom() > 0.0f ? scene->viewZoom() : 1.0f;
    h.tl = canvasToLocal({l, t});
    h.tc = canvasToLocal({mx, t});
    h.tr = canvasToLocal({r, t});
    h.ml = canvasToLocal({l, my});
    h.mr = canvasToLocal({r, my});
    h.bl = canvasToLocal({l, b});
    h.bc = canvasToLocal({mx, b});
    h.br = canvasToLocal({r, b});
    h.rot = canvasToLocal({mx, b + kRotHandleOffset / zoom});
    h.valid = true;
    return h;
  }

  const auto &pos = node->position();
  float rot = node->rotation();
  const auto [l, r, t, b] = sidesOf(*node);
  float mx = (l + r) * 0.5f, my = (t + b) * 0.5f;

  auto toLocal = [&](float lx, float ly) -> PhVector2f {
    auto rv = rotateLocal(lx, ly, rot);
    return {pos.x() + rv.x(), pos.y() + rv.y()};
  };

  h.tl = toLocal(l, t);
  h.tc = toLocal(mx, t);
  h.tr = toLocal(r, t);
  h.ml = toLocal(l, my);
  h.mr = toLocal(r, my);
  h.bl = toLocal(l, b);
  h.bc = toLocal(mx, b);
  h.br = toLocal(r, b);

  // Stem length to the rotate knob is constant in viewport px (OBS-style)
  auto *scene = static_cast<PhSceneComposite *>(node->scene());
  float zoom = scene ? scene->viewZoom() : 1.0f;
  if (zoom <= 0.0f)
    zoom = 1.0f;
  h.rot = toLocal(mx, b + kRotHandleOffset / zoom);
  h.turns = !_impl->isHeld(*node);

  h.valid = true;
  return h;
}

PhTransformGizmoLayerComponent::HandlePositions
PhTransformGizmoLayerComponent::computeHandlesViewport() const {
  auto hc = computeHandlesLocal();
  if (!hc.valid)
    return {};
  HandlePositions hv;
  auto cvt = [&](const PhVector2f &c) { return localToViewport(c); };
  hv.tl = cvt(hc.tl);
  hv.tc = cvt(hc.tc);
  hv.tr = cvt(hc.tr);
  hv.ml = cvt(hc.ml);
  hv.mr = cvt(hc.mr);
  hv.bl = cvt(hc.bl);
  hv.bc = cvt(hc.bc);
  hv.br = cvt(hc.br);
  hv.rot = cvt(hc.rot);
  hv.turns = hc.turns;
  hv.valid = true;
  return hv;
}

bool PhTransformGizmoLayerComponent::hitHandle(const PhVector2f &vp,
                                               const PhVector2f &h) const {
  float dx = vp.x() - h.x(), dy = vp.y() - h.y();
  return std::sqrt(dx * dx + dy * dy) <= kHitRadius;
}

PhTransformGizmoLayerHandle
PhTransformGizmoLayerComponent::hitTestGizmo(const PhVector2f &vpMouse) const {
  auto *node = layer();
  if (!node)
    return PhTransformGizmoLayerHandle::None;

  auto hv = computeHandlesViewport();
  if (!hv.valid)
    return PhTransformGizmoLayerHandle::None;

  if (hv.turns && hitHandle(vpMouse, hv.rot))
    return PhTransformGizmoLayerHandle::RotateHandle;
  if (hitHandle(vpMouse, hv.tl))
    return PhTransformGizmoLayerHandle::TL;
  if (hitHandle(vpMouse, hv.tr))
    return PhTransformGizmoLayerHandle::TR;
  if (hitHandle(vpMouse, hv.bl))
    return PhTransformGizmoLayerHandle::BL;
  if (hitHandle(vpMouse, hv.br))
    return PhTransformGizmoLayerHandle::BR;
  if (hitHandle(vpMouse, hv.tc))
    return PhTransformGizmoLayerHandle::TC;
  if (hitHandle(vpMouse, hv.bc))
    return PhTransformGizmoLayerHandle::BC;
  if (hitHandle(vpMouse, hv.ml))
    return PhTransformGizmoLayerHandle::ML;
  if (hitHandle(vpMouse, hv.mr))
    return PhTransformGizmoLayerHandle::MR;

  // The body is the whole selection's, front layers or not: a drag that starts
  // on it moves it rather than picking up whatever is drawn over it there (a
  // click without a drag still picks that, see PhSceneCompositeView).
  // One that would not be seen to move has none.
  if (!_impl->selectionBounds(*node) && _impl->isHeld(*node))
    return PhTransformGizmoLayerHandle::None;
  if (_impl->selectionContains(*node,
                               viewportToCanvas(vpMouse.x(), vpMouse.y())))
    return PhTransformGizmoLayerHandle::Body;

  return PhTransformGizmoLayerHandle::None;
}

// ---------------------------------------------------------------------------
// Event handling
// ---------------------------------------------------------------------------
bool PhTransformGizmoLayerComponent::onEvent(const PhEvent &event) {
  if (auto *node = layer(); node && holdsStill(*node))
    return false;
  if (auto *e = std::get_if<PhMouseButtonEvent>(&event))
    return onMouseButton(*e);
  if (auto *e = std::get_if<PhMouseMoveEvent>(&event))
    return onMouseMove(*e);
  return false;
}

bool PhTransformGizmoLayerComponent::onMouseButton(
    const PhMouseButtonEvent &e) {
  if (e.button != PhMouseButtonEvent::Button::Left)
    return false;
  auto *node = layer();
  if (!node)
    return false;

  if (e.action == PhMouseButtonEvent::Action::Press) {
    PhVector2f vp{e.x, e.y};
    PhTransformGizmoLayerHandle hit = hitTestGizmo(vp);
    if (hit == PhTransformGizmoLayerHandle::None)
      return false;
    // A body press with Shift pans the view (canvas controller); with Ctrl it
    // is the editor's, adding to or taking from the selection.
    if (hit == PhTransformGizmoLayerHandle::Body &&
        (e.modifiers & (PhModShift | PhModCtrl)))
      return false;

    _impl->pressedBody = hit == PhTransformGizmoLayerHandle::Body;
    // Several selected: everyone, this node too, moves by one rule about the
    // box around the selection.
    _impl->group = false;
    // So does one with what carries it, but for its size, about its own frame.
    auto box = _impl->selectionBounds(*node);
    if (!box && _impl->carrierOf(*node) &&
        (hit == PhTransformGizmoLayerHandle::Body ||
         hit == PhTransformGizmoLayerHandle::RotateHandle))
      box = PhRectf(
          transformPoint2d(node->worldMatrix(), node->frameRect().center()),
          {0.0f, 0.0f});
    if (box) {
      _impl->group = true;
      _impl->gatherFollowers(*node, true);
      const PhVector2f mouse = viewportToCanvas(e.x, e.y);
      _impl->groupStartMouse = mouse;
      if (hit == PhTransformGizmoLayerHandle::Body) {
        _impl->dragMode = DragMode2d::Move;
        return true;
      }
      if (hit == PhTransformGizmoLayerHandle::RotateHandle) {
        _impl->dragMode = DragMode2d::Rotate;
        _impl->groupPivot = box->center();
        _impl->groupStartAngle = std::atan2(mouse.y() - _impl->groupPivot.y(),
                                            mouse.x() - _impl->groupPivot.x()) *
                                 180.0f / std::numbers::pi_v<float>;
        return true;
      }
      const float l = box->min().x(), r = box->max().x();
      const float t = box->min().y(), b = box->max().y();
      const float mx = (l + r) * 0.5f, my = (t + b) * 0.5f;
      PhVector2f handle;
      PhVector2f fixed;
      switch (hit) {
      case PhTransformGizmoLayerHandle::TL:
        handle = {l, t}, fixed = {r, b};
        break;
      case PhTransformGizmoLayerHandle::TR:
        handle = {r, t}, fixed = {l, b};
        break;
      case PhTransformGizmoLayerHandle::BL:
        handle = {l, b}, fixed = {r, t};
        break;
      case PhTransformGizmoLayerHandle::BR:
        handle = {r, b}, fixed = {l, t};
        break;
      case PhTransformGizmoLayerHandle::TC:
        handle = {mx, t}, fixed = {mx, b};
        break;
      case PhTransformGizmoLayerHandle::BC:
        handle = {mx, b}, fixed = {mx, t};
        break;
      case PhTransformGizmoLayerHandle::ML:
        handle = {l, my}, fixed = {r, my};
        break;
      default:
        handle = {r, my}, fixed = {l, my};
        break;
      }
      _impl->dragMode = DragMode2d::Resize;
      _impl->resizeHandle = hit;
      _impl->groupHandle = handle;
      _impl->groupFixed = fixed;
      return true;
    }

    auto local = viewportToLocal(e.x, e.y);
    if (hit == PhTransformGizmoLayerHandle::RotateHandle ||
        hit == PhTransformGizmoLayerHandle::Body)
      _impl->gatherFollowers(*node);
    if (hit == PhTransformGizmoLayerHandle::RotateHandle) {
      _impl->dragMode = DragMode2d::Rotate;
      _impl->rotatePivotLocal = {node->position().x(), node->position().y()};
      float dx = local.x() - _impl->rotatePivotLocal.x();
      float dy = local.y() - _impl->rotatePivotLocal.y();
      _impl->rotateDragStartAngle =
          std::atan2(dy, dx) * 180.0f / std::numbers::pi_v<float>;
      _impl->rotateDragStartNodeRot = node->rotation();
      return true;
    }

    if (hit == PhTransformGizmoLayerHandle::Body) {
      _impl->dragMode = DragMode2d::Move;
      _impl->moveDragStartLocal = local;
      _impl->moveDragStartPos = node->position();
      return true;
    }

    // Resize handle
    _impl->dragMode = DragMode2d::Resize;
    _impl->resizeHandle = hit;
    _impl->resizeDragStartSize = node->size();
    _impl->resizeDragStartPos = node->position();
    _impl->resizeDragStartRot = node->rotation();

    const auto &pos = node->position();
    const auto [l, r, t, b] = sidesOf(*node);
    _impl->resizeDragStartExtent = {r - l, b - t};

    float fixLx = 0, fixLy = 0;
    switch (hit) {
    case PhTransformGizmoLayerHandle::TL:
      fixLx = r;
      fixLy = b;
      break;
    case PhTransformGizmoLayerHandle::TR:
      fixLx = l;
      fixLy = b;
      break;
    case PhTransformGizmoLayerHandle::BL:
      fixLx = r;
      fixLy = t;
      break;
    case PhTransformGizmoLayerHandle::BR:
      fixLx = l;
      fixLy = t;
      break;
    case PhTransformGizmoLayerHandle::TC:
      fixLx = 0;
      fixLy = b;
      break;
    case PhTransformGizmoLayerHandle::BC:
      fixLx = 0;
      fixLy = t;
      break;
    case PhTransformGizmoLayerHandle::ML:
      fixLx = r;
      fixLy = 0;
      break;
    case PhTransformGizmoLayerHandle::MR:
      fixLx = l;
      fixLy = 0;
      break;
    default:
      break;
    }
    auto rv = rotateLocal(fixLx, fixLy, node->rotation());
    _impl->resizeDragFixedLocal = {pos.x() + rv.x(), pos.y() + rv.y()};
    return true;
  }

  if (e.action == PhMouseButtonEvent::Action::Release &&
      _impl->dragMode != DragMode2d::None) {
    auto *cs = PhEngine::instance().findSubsystem<PhCommandServer>();
    // Only record a command when the value actually changed (a click without a
    // drag leaves it untouched).
    auto vec2 = [](const PhVector2f &v) {
      return PhVariant(std::make_shared<PhVector2f>(v));
    };
    auto commit = [&](const char *prop, PhVariant oldV, PhVariant newV) {
      if (cs && !PhReflectionArchive::valueEquals(oldV, newV))
        cs->execute(
            std::make_unique<PhSetPropertyCommand>(node, prop, oldV, newV));
    };

    const char *step = _impl->dragMode == DragMode2d::Rotate   ? "Rotate"
                       : _impl->dragMode == DragMode2d::Resize ? "Resize"
                                                               : "Move";
    if (_impl->group) {
      // Every one of them, this node too, is a follower.
      PhCommandGroupScope group(cs, _impl->followers.size() + 1, step);
      _impl->commitFollowers(*node, cs);
      _impl->dragMode = DragMode2d::None;
      _impl->resizeHandle = PhTransformGizmoLayerHandle::None;
      _impl->group = false;
      return true;
    }
    // The whole selection is one step to undo.
    PhCommandGroupScope group(cs, _impl->followers.size() + 1, step);
    _impl->commitFollowers(*node, cs);
    switch (_impl->dragMode) {
    case DragMode2d::Move: {
      PhVector2f finalPos = node->position();
      node->setPosition(_impl->moveDragStartPos);
      commit("position", vec2(_impl->moveDragStartPos), vec2(finalPos));
      break;
    }
    case DragMode2d::Rotate: {
      float finalRot = node->rotation();
      node->setRotation(_impl->rotateDragStartNodeRot);
      commit("rotation", PhVariant(_impl->rotateDragStartNodeRot),
             PhVariant(finalRot));
      break;
    }
    case DragMode2d::Resize: {
      PhVector2f finalSize = node->size();
      PhVector2f finalPos = node->position();
      node->setSize(_impl->resizeDragStartSize);
      node->setPosition(_impl->resizeDragStartPos);
      // Resize moves size and position together; group them into one step.
      const bool sizeChanged = !PhReflectionArchive::valueEquals(
          vec2(_impl->resizeDragStartSize), vec2(finalSize));
      const bool posChanged = !PhReflectionArchive::valueEquals(
          vec2(_impl->resizeDragStartPos), vec2(finalPos));
      if (cs && (sizeChanged || posChanged)) {
        cs->beginGroup("Resize");
        commit("size", vec2(_impl->resizeDragStartSize), vec2(finalSize));
        commit("position", vec2(_impl->resizeDragStartPos), vec2(finalPos));
        cs->endGroup();
      }
      break;
    }
    default:
      break;
    }
    _impl->dragMode = DragMode2d::None;
    _impl->resizeHandle = PhTransformGizmoLayerHandle::None;
    return true;
  }
  return false;
}

bool PhTransformGizmoLayerComponent::onMouseMove(const PhMouseMoveEvent &e) {
  if (_impl->dragMode == DragMode2d::None) {
    _impl->highlightHandle = hitTestGizmo({e.x, e.y});
    return false;
  }
  auto *node = layer();
  if (!node)
    return false;
  if (_impl->group) {
    dragGroup(viewportToCanvas(e.x, e.y), e.modifiers);
    return true;
  }

  auto local = viewportToLocal(e.x, e.y);

  switch (_impl->dragMode) {
  case DragMode2d::Move: {
    PhVector2f delta = local - _impl->moveDragStartLocal;
    node->setPosition(_impl->moveDragStartPos + delta);
    if (!(e.modifiers & PhModCtrl)) // Ctrl: no snapping
      snapMoveToLines();
    _impl->moveFollowers(*node,
                         localToCanvas(node->position()) -
                             localToCanvas(_impl->moveDragStartPos),
                         0.0f, {0.0f, 0.0f});
    break;
  }
  case DragMode2d::Rotate: {
    float dx = local.x() - _impl->rotatePivotLocal.x();
    float dy = local.y() - _impl->rotatePivotLocal.y();
    float angle = std::atan2(dy, dx) * 180.0f / std::numbers::pi_v<float>;
    float rot =
        _impl->rotateDragStartNodeRot + (angle - _impl->rotateDragStartAngle);
    // Default: free, but pulled onto the cardinal angles when close.
    // Shift: quantized steps. Ctrl: fully free.
    if (!(e.modifiers & PhModCtrl)) {
      if (e.modifiers & PhModShift) {
        rot = std::round(rot / kRotateSnapStepDeg) * kRotateSnapStepDeg;
      } else {
        float cardinal = std::round(rot / 90.0f) * 90.0f;
        if (std::abs(rot - cardinal) <= kRotateSnapRangeDeg)
          rot = cardinal;
      }
    }
    node->setRotation(rot);
    _impl->moveFollowers(*node, {0.0f, 0.0f},
                         rot - _impl->rotateDragStartNodeRot,
                         localToCanvas(_impl->rotatePivotLocal));
    break;
  }
  case DragMode2d::Resize: {
    // The corner being dragged lands on the same lines a move does. Sizing a
    // surface to a cell is the other half of laying a wall out, so it would be
    // strange for only one of them to snap.
    auto *s = static_cast<PhSceneComposite *>(node->scene());
    const bool snap = s && !(e.modifiers & PhModCtrl);
    if (snap) {
      std::vector<float> xs;
      std::vector<float> ys;
      const PhLayer *dragged[] = {node};
      phCollectLayerSnapLines(*s, dragged, xs, ys);
      const float z = std::max(s->viewZoom(), 1e-4f);
      const float threshold = kSnapThresholdPx / z;
      auto nearest = [&](const std::vector<float> &lines, float value) {
        float best = value;
        float bestGap = threshold;
        for (float line : lines)
          if (const float gap = std::abs(line - value); gap < bestGap) {
            bestGap = gap;
            best = line;
          }
        return best;
      };
      const PhVector2f canvas = localToCanvas(local);
      local = canvasToLocal({nearest(xs, canvas.x()), nearest(ys, canvas.y())});
    }
    // Corner handles keep the aspect ratio unless Shift is held
    applyResize(local.x(), local.y(), !(e.modifiers & PhModShift), snap);
    break;
  }
  default:
    break;
  }
  return true;
}

PhVector2f
PhTransformGizmoLayerComponent::moveSnapDelta(const PhRectf &bounds) const {
  auto *node = layer();
  auto *s = node ? static_cast<PhSceneComposite *>(node->scene()) : nullptr;
  if (!s)
    return {0.0f, 0.0f};

  std::vector<float> xs;
  std::vector<float> ys;
  phCollectLayerSnapLines(*s, _impl->moving(*node), xs, ys);
  if (xs.empty() && ys.empty())
    return {0.0f, 0.0f};

  const float z = std::max(s->viewZoom(), 1e-4f);
  const float threshold = kMoveSnapThresholdPx / z;

  // Three places on the box can land on a line: either edge, or its middle.
  // The middle is what centres a surface in a cell, which is most of what a
  // video wall is made of.
  const float px[3] = {bounds.min().x(), bounds.center().x(), bounds.max().x()};
  const float py[3] = {bounds.min().y(), bounds.center().y(), bounds.max().y()};

  // The smallest move that puts any of them on any line wins, so the box goes
  // to the nearest agreement rather than to whichever candidate came first.
  auto bestDelta = [&](const float (&points)[3],
                       const std::vector<float> &lines) {
    float best = 0.0f;
    float bestGap = threshold;
    for (float point : points)
      for (float line : lines)
        if (const float gap = std::abs(line - point); gap < bestGap) {
          bestGap = gap;
          best = line - point;
        }
    return best;
  };
  return {bestDelta(px, xs), bestDelta(py, ys)};
}

void PhTransformGizmoLayerComponent::snapMoveToLines() {
  auto *node = layer();
  if (!node)
    return;
  const PhVector2f d = moveSnapDelta(node->worldFrame());
  const float dx = d.x();
  const float dy = d.y();
  if (dx == 0.0f && dy == 0.0f)
    return;

  // Canvas-space delta back to the parent-local frame (linear part only)
  PhMatrix4f inv = parentWorldMatrix().inverse();
  node->setPosition({node->position().x() + inv(0, 0) * dx + inv(0, 1) * dy,
                     node->position().y() + inv(1, 0) * dx + inv(1, 1) * dy});
}

void PhTransformGizmoLayerComponent::dragGroup(const PhVector2f &mouse,
                                               uint32_t modifiers) {
  auto *node = layer();
  auto *s = node ? static_cast<PhSceneComposite *>(node->scene()) : nullptr;
  if (!s)
    return;
  const bool snap = !(modifiers & PhModCtrl); // Ctrl: no snapping
  switch (_impl->dragMode) {
  case DragMode2d::Move: {
    const PhVector2f delta = mouse - _impl->groupStartMouse;
    _impl->moveFollowers(*node, delta, 0.0f, {0.0f, 0.0f});
    if (!snap)
      break;
    if (const PhVector2f d = moveSnapDelta(_impl->movingBounds(*node));
        d.x() != 0.0f || d.y() != 0.0f)
      _impl->moveFollowers(*node, delta + d, 0.0f, {0.0f, 0.0f});
    break;
  }
  case DragMode2d::Rotate: {
    const PhVector2f &pivot = _impl->groupPivot;
    float degrees = std::atan2(mouse.y() - pivot.y(), mouse.x() - pivot.x()) *
                        180.0f / std::numbers::pi_v<float> -
                    _impl->groupStartAngle;
    // The turn snaps, as one node's angle does: Shift quantises, otherwise
    // it is pulled onto the quarter turns when close.
    if (snap) {
      if (modifiers & PhModShift) {
        degrees = std::round(degrees / kRotateSnapStepDeg) * kRotateSnapStepDeg;
      } else {
        const float quarter = std::round(degrees / 90.0f) * 90.0f;
        if (std::abs(degrees - quarter) <= kRotateSnapRangeDeg)
          degrees = quarter;
      }
    }
    _impl->moveFollowers(*node, {0.0f, 0.0f}, degrees, pivot);
    break;
  }
  case DragMode2d::Resize: {
    const PhVector2f &fixed = _impl->groupFixed;
    const PhVector2f &handle = _impl->groupHandle;
    const PhVector2f span = handle - fixed;
    const auto handleKind = _impl->resizeHandle;
    const bool movesX = handleKind != PhTransformGizmoLayerHandle::TC &&
                        handleKind != PhTransformGizmoLayerHandle::BC;
    const bool movesY = handleKind != PhTransformGizmoLayerHandle::ML &&
                        handleKind != PhTransformGizmoLayerHandle::MR;
    const bool corner = movesX && movesY;

    std::vector<float> xs;
    std::vector<float> ys;
    if (snap)
      phCollectLayerSnapLines(*s, _impl->moving(*node), xs, ys);
    const float z = std::max(s->viewZoom(), 1e-4f);
    const float threshold = kSnapThresholdPx / z;
    // How far along its span the handle is when it sits at `value`.
    const auto factorAt = [](float value, float from, float length) {
      return std::abs(length) > 1e-4f ? (value - from) / length : 1.0f;
    };
    // The factor that puts the handle on the nearest line within reach.
    const auto snapFactor = [&](float factor, const std::vector<float> &lines,
                                float from, float length) {
      float best = factor;
      float bestGap = threshold;
      for (float line : lines) {
        const float candidate = factorAt(line, from, length);
        if (const float gap = std::abs(candidate - factor) * std::abs(length);
            candidate > 0.0f && gap < bestGap) {
          bestGap = gap;
          best = candidate;
        }
      }
      return best;
    };

    float sx = movesX ? factorAt(mouse.x(), fixed.x(), span.x()) : 1.0f;
    float sy = movesY ? factorAt(mouse.y(), fixed.y(), span.y()) : 1.0f;
    // A corner keeps the box's proportions unless Shift is held.
    if (corner && !(modifiers & PhModShift)) {
      float factor = std::max(sx, sy);
      const float fx = snapFactor(factor, xs, fixed.x(), span.x());
      const float fy = snapFactor(factor, ys, fixed.y(), span.y());
      factor = std::abs(fx - factor) <= std::abs(fy - factor) ? fx : fy;
      sx = sy = factor;
    } else {
      if (movesX)
        sx = snapFactor(sx, xs, fixed.x(), span.x());
      if (movesY)
        sy = snapFactor(sy, ys, fixed.y(), span.y());
    }
    // Never through the fixed side: past it the box would turn inside out.
    constexpr float kMinFactor = 1e-3f;
    _impl->scaleFollowers(*node, fixed,
                          {std::max(sx, kMinFactor), std::max(sy, kMinFactor)});
    break;
  }
  default:
    break;
  }
}

void PhTransformGizmoLayerComponent::applyResize(float mx, float my,
                                                 bool keepAspect, bool snap) {
  auto *node = layer();
  if (!node)
    return;
  float rot = _impl->resizeDragStartRot;
  float rad = -rot * std::numbers::pi_v<float> / 180.0f;
  float cosR = std::cos(rad), sinR = std::sin(rad);
  float fx = _impl->resizeDragFixedLocal.x(),
        fy = _impl->resizeDragFixedLocal.y();
  float dcx = mx - fx, dcy = my - fy;
  float localW = dcx * cosR - dcy * sinR;
  float localH = dcx * sinR + dcy * cosR;

  const auto &sc = node->scale();
  const auto &piv = node->pivot();
  float newEx = 0, newEy = 0;
  switch (_impl->resizeHandle) {
  case PhTransformGizmoLayerHandle::BR:
    newEx = localW;
    newEy = localH;
    break;
  case PhTransformGizmoLayerHandle::TL:
    newEx = -localW;
    newEy = -localH;
    break;
  case PhTransformGizmoLayerHandle::TR:
    newEx = localW;
    newEy = -localH;
    break;
  case PhTransformGizmoLayerHandle::BL:
    newEx = -localW;
    newEy = localH;
    break;
  case PhTransformGizmoLayerHandle::TC:
    newEx = _impl->resizeDragStartExtent.x();
    newEy = -localH;
    break;
  case PhTransformGizmoLayerHandle::BC:
    newEx = _impl->resizeDragStartExtent.x();
    newEy = localH;
    break;
  case PhTransformGizmoLayerHandle::ML:
    newEx = -localW;
    newEy = _impl->resizeDragStartExtent.y();
    break;
  case PhTransformGizmoLayerHandle::MR:
    newEx = localW;
    newEy = _impl->resizeDragStartExtent.y();
    break;
  default:
    return;
  }
  const bool isCorner =
      _impl->resizeHandle == PhTransformGizmoLayerHandle::TL ||
      _impl->resizeHandle == PhTransformGizmoLayerHandle::TR ||
      _impl->resizeHandle == PhTransformGizmoLayerHandle::BL ||
      _impl->resizeHandle == PhTransformGizmoLayerHandle::BR;
  if (keepAspect && isCorner) {
    float startEx = std::max(_impl->resizeDragStartExtent.x(), 1e-3f);
    float startEy = std::max(_impl->resizeDragStartExtent.y(), 1e-3f);
    float factor = std::max(newEx / startEx, newEy / startEy);

    // Snap the corner onto a line by adjusting the uniform factor: plain point
    // snapping would be overridden by the aspect constraint.
    std::vector<float> xs;
    std::vector<float> ys;
    auto *s = static_cast<PhSceneComposite *>(node->scene());
    const PhLayer *dragged[] = {node};
    if (snap && s)
      phCollectLayerSnapLines(*s, dragged, xs, ys);
    if (s && (!xs.empty() || !ys.empty())) {
      float sx = (_impl->resizeHandle == PhTransformGizmoLayerHandle::TL ||
                  _impl->resizeHandle == PhTransformGizmoLayerHandle::BL)
                     ? -1.0f
                     : 1.0f;
      float sy = (_impl->resizeHandle == PhTransformGizmoLayerHandle::TL ||
                  _impl->resizeHandle == PhTransformGizmoLayerHandle::TR)
                     ? -1.0f
                     : 1.0f;
      auto off = rotateLocal(sx * startEx, sy * startEy, rot);
      PhVector2f fixedC = localToCanvas({fx, fy});
      PhVector2f cornerUnitC = localToCanvas({fx + off.x(), fy + off.y()});
      PhVector2f dirC = cornerUnitC - fixedC; // corner travel per unit factor
      float dirLen = std::sqrt(dirC.x() * dirC.x() + dirC.y() * dirC.y());
      float z = std::max(s->viewZoom(), 1e-4f);
      float bestDist = kSnapThresholdPx / z;
      float best = factor;
      auto consider = [&](float p0, float d, float edge) {
        if (std::abs(d) < 1e-6f)
          return;
        float f = (edge - p0) / d;
        if (f <= 0.0f)
          return;
        float dist = std::abs(f - factor) * dirLen;
        if (dist <= bestDist) {
          bestDist = dist;
          best = f;
        }
      };
      for (float line : xs)
        consider(fixedC.x(), dirC.x(), line);
      for (float line : ys)
        consider(fixedC.y(), dirC.y(), line);
      factor = best;
    }

    newEx = startEx * factor;
    newEy = startEy * factor;
  }

  // The layer is as much larger as the frame is pulled, and what is in that
  // stays where it is.
  if (node->shownFrame()) {
    const PhVector2f &extent = _impl->resizeDragStartExtent;
    const PhVector2f &start = _impl->resizeDragStartSize;
    if (std::abs(extent.x()) > 1e-3f && std::abs(extent.y()) > 1e-3f)
      node->setSize({std::max(1.0f, start.x() * newEx / extent.x()),
                     std::max(1.0f, start.y() * newEy / extent.y())});
    return;
  }

  float newSzX = std::max(1.0f, newEx / sc.x());
  float newSzY = std::max(1.0f, newEy / sc.y());

  float pivOffLx = 0, pivOffLy = 0;
  switch (_impl->resizeHandle) {
  case PhTransformGizmoLayerHandle::BR:
    pivOffLx = piv.x() * newEx;
    pivOffLy = piv.y() * newEy;
    break;
  case PhTransformGizmoLayerHandle::TL:
    pivOffLx = -(1 - piv.x()) * newEx;
    pivOffLy = -(1 - piv.y()) * newEy;
    break;
  case PhTransformGizmoLayerHandle::TR:
    pivOffLx = piv.x() * newEx;
    pivOffLy = -(1 - piv.y()) * newEy;
    break;
  case PhTransformGizmoLayerHandle::BL:
    pivOffLx = -(1 - piv.x()) * newEx;
    pivOffLy = piv.y() * newEy;
    break;
  case PhTransformGizmoLayerHandle::TC:
    pivOffLx = 0;
    pivOffLy = -(1 - piv.y()) * newEy;
    break;
  case PhTransformGizmoLayerHandle::BC:
    pivOffLx = 0;
    pivOffLy = piv.y() * newEy;
    break;
  case PhTransformGizmoLayerHandle::ML:
    pivOffLx = -(1 - piv.x()) * newEx;
    pivOffLy = 0;
    break;
  case PhTransformGizmoLayerHandle::MR:
    pivOffLx = piv.x() * newEx;
    pivOffLy = 0;
    break;
  default:
    break;
  }
  float cosRev = std::cos(-rad), sinRev = std::sin(-rad);
  float newPosX = fx + pivOffLx * cosRev - pivOffLy * sinRev;
  float newPosY = fy + pivOffLx * sinRev + pivOffLy * cosRev;

  node->setSize({newSzX, newSzY});
  node->setPosition({newPosX, newPosY});
}

// ---------------------------------------------------------------------------
// Render
// ---------------------------------------------------------------------------
void PhTransformGizmoLayerComponent::invalidateGpu() {
  _impl->stripeBatch.invalidate();
  _impl->outlineBatch.invalidate();
  _impl->handleBatch.invalidate();
}

// Clip the polygon against the half-plane sign*(x - y - c) <= 0
// (Sutherland–Hodgman, used to cut diagonal stripe bands out of a rect).
static void clipStripePoly(std::vector<PhVector2f> &poly, float c, float sign) {
  std::vector<PhVector2f> out;
  const size_t n = poly.size();
  for (size_t i = 0; i < n; ++i) {
    const PhVector2f &a = poly[i];
    const PhVector2f &b = poly[(i + 1) % n];
    float fa = sign * (a.x() - a.y() - c);
    float fb = sign * (b.x() - b.y() - c);
    if (fa <= 0.0f)
      out.push_back(a);
    if ((fa <= 0.0f) != (fb <= 0.0f)) {
      float t = fa / (fa - fb);
      out.push_back({a.x() + (b.x() - a.x()) * t, a.y() + (b.y() - a.y()) * t});
    }
  }
  poly = std::move(out);
}

void PhTransformGizmoLayerComponent::renderOverlay(PhGpuCommandBuffer &cb,
                                                   const PhMatrix4f &ortho) {
  auto *node = layer();
  if (!node)
    return;

  auto *s = static_cast<PhSceneComposite *>(node->scene());
  if (!s)
    return;
  float vpW = static_cast<float>(s->viewportWidth());
  float vpH = static_cast<float>(s->viewportHeight());
  if (vpW <= 0 || vpH <= 0)
    return;

  float z = s->viewZoom();
  // Handle half-size in canvas units (constant viewport px); line widths
  // are viewport px natively.
  float hs = kHandleHalfSize / z;

  auto hc = computeHandlesLocal();
  if (!hc.valid)
    return;

  // The viewport pass has no depth attachment.
  _impl->stripeBatch.setDepthFormat(PhGpuTextureFormat::Unknown);
  _impl->outlineBatch.setDepthFormat(PhGpuTextureFormat::Unknown);
  _impl->handleBatch.setDepthFormat(PhGpuTextureFormat::Unknown);

  // ---- Out-of-canvas indicator (diagonal stripes) ----
  // Stripes are fill polygons clipped exactly to the node rect in local
  // space; the outside-canvas restriction is applied with scissor rects at
  // flush, so both clip edges are pixel-exact.
  auto &stripes = _impl->stripeBatch;
  stripes.clear();
  PhGpuScissor stripeScissors[4];
  size_t stripeScissorCount = 0;
  // The out-of-canvas stripes are one node's; the box of a selection has none.
  if (auto canvasBounds = _impl->selectionBounds(*node)
                              ? std::nullopt
                              : containingCanvasBounds()) {
    const PhVector2f canvasMin = canvasBounds->min();
    const PhVector2f canvasMax = canvasBounds->max();
    const auto &pos = node->position();
    float rot = node->rotation();
    const auto [l, r, t, b] = sidesOf(*node);

    PhMatrix4f parentWorld = parentWorldMatrix();
    auto toCanvas = [&](const PhVector2f &lp) -> PhVector3f {
      auto rv = rotateLocal(lp.x(), lp.y(), rot);
      auto cp =
          transformPoint2d(parentWorld, {pos.x() + rv.x(), pos.y() + rv.y()});
      return {cp.x(), cp.y(), 0.0f};
    };

    // Diagonal stripe bands: |(x − y) − c| ≤ halfWidth across the local
    // rect, spaced a constant number of viewport px apart. The (x − y)
    // measure is √2 × the perpendicular distance to a 45° line, so scale
    // the px values up to keep true on-screen thickness and spacing.
    constexpr float sqrt2 = std::numbers::sqrt2_v<float>;
    float spacing = kStripeSpacingPx / z * sqrt2;
    float halfWidth = kStripeWidthPx * 0.5f / z * sqrt2;
    float cMin = l - b, cMax = r - t;
    for (float c = std::floor(cMin / spacing) * spacing; c <= cMax;
         c += spacing) {
      std::vector<PhVector2f> poly = {{l, t}, {r, t}, {r, b}, {l, b}};
      clipStripePoly(poly, c + halfWidth, 1.0f);  // x - y <= c + hw
      clipStripePoly(poly, c - halfWidth, -1.0f); // x - y >= c - hw
      if (poly.size() < 3)
        continue;
      std::vector<PhVector3f> verts;
      std::vector<uint16_t> indices;
      verts.reserve(poly.size());
      for (const auto &lp : poly)
        verts.push_back(toCanvas(lp));
      for (uint16_t i = 1; i + 1 < poly.size(); ++i)
        indices.insert(indices.end(), {0, i, static_cast<uint16_t>(i + 1)});
      stripes.addTriangles(verts.data(), verts.size(), indices.data(),
                           indices.size(), kStripeColor);
    }

    // Scissor bands covering the outside-canvas region (the canvas rect is
    // axis-aligned in viewport space, so the cut is exact).
    auto tl = canvasToViewport(canvasMin.x(), canvasMax.y());
    auto br = canvasToViewport(canvasMax.x(), canvasMin.y());
    int w = static_cast<int>(vpW), h = static_cast<int>(vpH);
    int x0 = std::clamp(static_cast<int>(std::lround(tl.x())), 0, w);
    int x1 = std::clamp(static_cast<int>(std::lround(br.x())), 0, w);
    int y0 = std::clamp(static_cast<int>(std::lround(tl.y())), 0, h);
    int y1 = std::clamp(static_cast<int>(std::lround(br.y())), 0, h);
    if (x0 > 0)
      stripeScissors[stripeScissorCount++] = {0, 0, x0, h};
    if (x1 < w)
      stripeScissors[stripeScissorCount++] = {x1, 0, w - x1, h};
    if (y0 > 0)
      stripeScissors[stripeScissorCount++] = {x0, 0, x1 - x0, y0};
    if (y1 < h)
      stripeScissors[stripeScissorCount++] = {x0, y1, x1 - x0, h - y1};
  }

  // ---- Outline (bounding box) + stem to the rotate handle ----
  auto &outline = _impl->outlineBatch;
  outline.clear();
  const PhVector3f corners[4] = {{hc.tl.x(), hc.tl.y(), 0},
                                 {hc.tr.x(), hc.tr.y(), 0},
                                 {hc.br.x(), hc.br.y(), 0},
                                 {hc.bl.x(), hc.bl.y(), 0}};
  outline.addPolyline(corners, 4, kOutlineThickness, kGizmoColor, true);
  if (hc.turns)
    outline.addLine({hc.bc.x(), hc.bc.y(), 0}, {hc.rot.x(), hc.rot.y(), 0},
                    kOutlineThickness, kGizmoColor);

  // ---- Handles (8 squares) + rotate knob (filled circle) ----
  auto &handles = _impl->handleBatch;
  handles.clear();
  for (auto &pt : {hc.tl, hc.tc, hc.tr, hc.ml, hc.mr, hc.bl, hc.bc, hc.br}) {
    const PhVector3f quad[4] = {{pt.x() - hs, pt.y() - hs, 0},
                                {pt.x() + hs, pt.y() - hs, 0},
                                {pt.x() + hs, pt.y() + hs, 0},
                                {pt.x() - hs, pt.y() + hs, 0}};
    const uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
    handles.addTriangles(quad, 4, indices, 6, kGizmoColor);
  }
  if (hc.turns)
    handles.addPoint({hc.rot.x(), hc.rot.y(), 0}, kRotHandleRadius * 2.0f,
                     kGizmoColor);

  // Stripes are pre-transformed to canvas space; handle geometry is in
  // parent-local space, so its parent frame folds into the projection.
  PhMatrix4f viewProjection = ortho * parentWorldMatrix();
  if (stripeScissorCount > 0)
    stripes.flush(cb, ortho, vpW, vpH, stripeScissors, stripeScissorCount);
  outline.flush(cb, viewProjection, vpW, vpH);
  handles.flush(cb, viewProjection, vpW, vpH);
}
