#include "PhScene2d.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhSpriteRendererComponent2d.hpp"
#include <algorithm>
#include <functional>

struct PhScene2d::Impl {
  std::unique_ptr<PhNode2d> root;
  int canvasWidth = 1920;
  int canvasHeight = 1080;
  PhColor clearColor{0.1f, 0.1f, 0.1f, 1.0f};
};

PhScene2d::PhScene2d()
    : PhScene(SceneType::Scene2D), _impl(std::make_unique<Impl>()) {
  _impl->root = std::make_unique<PhNode2d>("Root");
  _impl->root->setScene(this);
  setRenderTargetSize(static_cast<uint32_t>(_impl->canvasWidth),
                      static_cast<uint32_t>(_impl->canvasHeight));
}

PhScene2d::~PhScene2d() = default;

void PhScene2d::setCanvasSize(int w, int h) {
  _impl->canvasWidth = w;
  _impl->canvasHeight = h;
  setRenderTargetSize(static_cast<uint32_t>(w), static_cast<uint32_t>(h));
}

int PhScene2d::getCanvasWidth() const { return _impl->canvasWidth; }
int PhScene2d::getCanvasHeight() const { return _impl->canvasHeight; }

void PhScene2d::setClearColor(const PhColor &c) { _impl->clearColor = c; }
PhColor PhScene2d::getClearColor() const { return _impl->clearColor; }

PhNode2d *PhScene2d::getRootNode() { return _impl->root.get(); }
const PhNode2d *PhScene2d::getRootNode() const { return _impl->root.get(); }

void PhScene2d::onSceneStart() { _impl->root->start(); }
void PhScene2d::onSceneStop() { _impl->root->stop(); }
void PhScene2d::onSceneUpdate(double dt) { _impl->root->update(dt); }

void PhScene2d::collectNodes(PhNode2d *node,
                              std::vector<PhNode2d *> &out) const {
  if (!node || !node->isActiveInHierarchy())
    return;
  if (!node->hasFlag(PhNode2dFlag::HiddenInHierarchy))
    out.push_back(node);
  for (size_t i = 0; i < node->getChildCount(); ++i)
    collectNodes(node->getChild(i), out);
}

void PhScene2d::renderScene(PhGpuCommandBuffer &commandBuffer) {
  float w = static_cast<float>(_impl->canvasWidth);
  float h = static_cast<float>(_impl->canvasHeight);

  // Orthographic projection: canvas pixels -> NDC, Y-down
  PhMatrix4f ortho = PhMatrix4f::Zero();
  ortho(0, 0) = 2.0f / w;
  ortho(1, 1) = 2.0f / h;
  ortho(2, 2) = 1.0f;
  ortho(3, 3) = 1.0f;
  ortho(0, 3) = -1.0f;
  ortho(1, 3) = -1.0f;

  std::vector<PhNode2d *> nodes;
  for (size_t i = 0; i < _impl->root->getChildCount(); ++i)
    collectNodes(_impl->root->getChild(i), nodes);

  std::stable_sort(nodes.begin(), nodes.end(),
                   [](const PhNode2d *a, const PhNode2d *b) {
                     return a->zOrder() < b->zOrder();
                   });

  for (auto *node : nodes) {
    auto *sprite = node->getComponent<PhSpriteRendererComponent2d>();
    if (sprite)
      sprite->render(commandBuffer, ortho);
  }
}

void PhScene2d::onSceneRender(PhGpuCommandBuffer &cb) { renderScene(cb); }

void PhScene2d::removeNodeSafe(PhNode2d *node) {
  if (node)
    node->destroyLater();
}

void PhScene2d::flushPendingDeletions() {
  std::vector<PhNode2d *> toDelete;
  std::function<void(PhNode2d *)> collect = [&](PhNode2d *n) {
    for (size_t i = 0; i < n->getChildCount(); ++i)
      collect(n->getChild(i));
    if (n->isDestroyPending())
      toDelete.push_back(n);
  };
  collect(_impl->root.get());
  for (auto *n : toDelete)
    delete n;
}

PH_REGISTRATION {
  PhType<PhScene2d>("PhScene2d").constructor<>().base_class<PhScene>();
}
