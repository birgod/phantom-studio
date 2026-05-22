#include "PhMeshRendererComponent3d.hpp"
#include "PhComponent3d.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhMaterial3d.hpp"
#include "PhMesh3d.hpp"
#include "PhNode3d.hpp"
#include "PhPbrMaterial3d.hpp"
#include "PhReflection.hpp"
#include "PhSceneContainer3d.hpp"
#include <algorithm>
#include <iostream>

struct PhMeshRendererComponent3d::Impl {
  std::shared_ptr<PhSceneContainer3d> sceneContainer;
  std::shared_ptr<PhMaterial3d> material;
  std::vector<std::string> primitiveIds;

  bool castShadows = true;
  bool receiveShadows = true;
};

PhMeshRendererComponent3d::PhMeshRendererComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhMeshRendererComponent3d::~PhMeshRendererComponent3d() = default;

void PhMeshRendererComponent3d::setSceneContainer(
    PhSharedRef<PhSceneContainer3d> sceneContainer) {
  auto ptr = sceneContainer.shared();
  if (_impl->sceneContainer == ptr) {
    return;
  }
  _impl->sceneContainer = std::move(ptr);
  notifyChanged("sceneContainer");
}

PhSharedRef<PhSceneContainer3d>
PhMeshRendererComponent3d::getSceneContainer() const {
  return PhSharedRef<PhSceneContainer3d>(_impl->sceneContainer);
}

void PhMeshRendererComponent3d::setPrimitiveIds(
    std::vector<std::string> primitiveIds) {
  if (_impl->primitiveIds == primitiveIds) {
    return;
  }
  _impl->primitiveIds = std::move(primitiveIds);
  notifyChanged("primitiveIds");
}

const std::vector<std::string> &
PhMeshRendererComponent3d::getPrimitiveIds() const {
  return _impl->primitiveIds;
}

void PhMeshRendererComponent3d::clearPrimitiveIds() {
  if (_impl->primitiveIds.empty()) {
    return;
  }
  _impl->primitiveIds.clear();
  notifyChanged("primitiveIds");
}

void PhMeshRendererComponent3d::setMaterial(
    std::shared_ptr<PhMaterial3d> material) {
  if (_impl->material == material) {
    return;
  }
  _impl->material = material;
  notifyChanged("material");
}

std::shared_ptr<PhMaterial3d> PhMeshRendererComponent3d::getMaterial() const {
  return _impl->material;
}

void PhMeshRendererComponent3d::render(PhGpuCommandBuffer &commandBuffer,
                                       const PhMatrix4f &viewProjection,
                                       const PhVector3f &cameraPosition) {
  if (!_impl->sceneContainer || !_impl->material ||
      !_impl->sceneContainer->isLoaded()) {
    return;
  }

  PhMatrix4f modelMatrix =
      getNode() ? getNode()->getWorldMatrix() : PhMatrix4f::Identity();

  PhMaterialRenderContext ctx;
  ctx.mvp = viewProjection * modelMatrix;
  ctx.modelMatrix = modelMatrix;
  ctx.cameraPosition = cameraPosition;

  _impl->material->bind(commandBuffer, ctx);

  for (const auto &primitive : _impl->sceneContainer->getPrimitives()) {
    if (!_impl->primitiveIds.empty() &&
        std::find(_impl->primitiveIds.begin(), _impl->primitiveIds.end(),
                  primitive.id) == _impl->primitiveIds.end()) {
      continue;
    }

    auto mesh = _impl->sceneContainer->getMesh(primitive.meshId);
    if (!mesh || !mesh->isGpuReady()) {
      continue;
    }
    auto *vb = mesh->getVertexBuffer();
    auto *ib = mesh->getIndexBuffer();
    if (!vb || !ib) {
      continue;
    }

    commandBuffer.bindVertexBuffer(0, *vb, 0);
    commandBuffer.bindIndexBuffer(*ib, 0, false);

    if (auto material =
            _impl->sceneContainer->getMaterial(primitive.materialId)) {
      material->bindSubmesh(commandBuffer);
    }

    commandBuffer.drawIndexed(mesh->getIndexCount(), 1, 0, 0, 0);
  }
}

void PhMeshRendererComponent3d::setCastShadows(bool castShadows) {
  if (_impl->castShadows == castShadows) {
    return;
  }
  _impl->castShadows = castShadows;
  notifyChanged("castShadows");
}

bool PhMeshRendererComponent3d::getCastShadows() const {
  return _impl->castShadows;
}

void PhMeshRendererComponent3d::setReceiveShadows(bool receiveShadows) {
  if (_impl->receiveShadows == receiveShadows) {
    return;
  }
  _impl->receiveShadows = receiveShadows;
  notifyChanged("receiveShadows");
}

bool PhMeshRendererComponent3d::getReceiveShadows() const {
  return _impl->receiveShadows;
}

PH_REGISTRATION {
  PhType<PhMeshRendererComponent3d>("PhMeshRendererComponent3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .property("sceneContainer",
                &PhMeshRendererComponent3d::getSceneContainer,
                &PhMeshRendererComponent3d::setSceneContainer)
      .property(
          "castShadows",
          [](const PhMeshRendererComponent3d &m) { return m.getCastShadows(); },
          [](PhMeshRendererComponent3d &m, bool v) { m.setCastShadows(v); })
      .property(
          "receiveShadows",
          [](const PhMeshRendererComponent3d &m) {
            return m.getReceiveShadows();
          },
          [](PhMeshRendererComponent3d &m, bool v) {
            m.setReceiveShadows(v);
          });
}

void PhMeshRendererComponent3d::onStart() {
  if (_impl->sceneContainer && !_impl->sceneContainer->isGpuReady()) {
    std::cerr << "Scene container is not GPU-ready." << std::endl;
  }
}

void PhMeshRendererComponent3d::onStop() {
  // Resources are managed by PhResourceServer, no cleanup needed here
}
