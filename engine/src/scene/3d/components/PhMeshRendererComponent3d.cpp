#include "PhMeshRendererComponent3d.hpp"
#include "PhComponent3d.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhMaterial3d.hpp"
#include "PhMesh3d.hpp"
#include "PhModel3d.hpp"
#include "PhNode3d.hpp"
#include "PhPbrMaterial3d.hpp"
#include "PhReflection.hpp"
#include <iostream>

struct PhMeshRendererComponent3d::Impl {
  std::shared_ptr<PhModel3d> model;
  std::shared_ptr<PhMaterial3d> material;

  bool castShadows = true;
  bool receiveShadows = true;
};

PhMeshRendererComponent3d::PhMeshRendererComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhMeshRendererComponent3d::~PhMeshRendererComponent3d() = default;

void PhMeshRendererComponent3d::setModel(std::shared_ptr<PhModel3d> model) {
  if (_impl->model == model) {
    return;
  }
  _impl->model = model;
  notifyChanged("model");
}

std::shared_ptr<PhModel3d> PhMeshRendererComponent3d::getModel() const {
  return _impl->model;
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
  if (!_impl->model || !_impl->material || !_impl->model->isLoaded())
    return;

  PhMatrix4f modelMatrix =
      getNode() ? getNode()->getWorldMatrix() : PhMatrix4f::Identity();

  PhMaterialRenderContext ctx;
  ctx.mvp = viewProjection * modelMatrix;
  ctx.modelMatrix = modelMatrix;
  ctx.cameraPosition = cameraPosition;

  _impl->material->bind(commandBuffer, ctx);

  auto &subMeshes = _impl->model->getSubMeshes();
  for (auto &subMesh : subMeshes) {
    if (!subMesh.mesh || !subMesh.mesh->isGpuReady())
      continue;
    auto *vb = subMesh.mesh->getVertexBuffer();
    auto *ib = subMesh.mesh->getIndexBuffer();
    if (!vb || !ib)
      continue;

    commandBuffer.bindVertexBuffer(0, *vb, 0);
    commandBuffer.bindIndexBuffer(*ib, 0, false);

    if (subMesh.material)
      subMesh.material->bindSubmesh(commandBuffer);

    commandBuffer.drawIndexed(subMesh.mesh->getIndexCount(), 1, 0, 0, 0);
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
      .property(
          "castShadows",
          [](const PhMeshRendererComponent3d &m) { return m.getCastShadows(); },
          [](PhMeshRendererComponent3d &m, bool v) { m.setCastShadows(v); })
      .property(
          "receiveShadows",
          [](const PhMeshRendererComponent3d &m) {
            return m.getReceiveShadows();
          },
          [](PhMeshRendererComponent3d &m, bool v) { m.setReceiveShadows(v); });
}

void PhMeshRendererComponent3d::onStart() {
  // Resources are managed by PhResourceServer
  // Check if model is GPU-ready
  if (_impl->model && !_impl->model->isGpuReady()) {
    std::cerr << "Model is not GPU-ready." << std::endl;
  }
}

void PhMeshRendererComponent3d::onStop() {
  // Resources are managed by PhResourceServer, no cleanup needed here
}
