#include "PhMeshRenderer3d.hpp"
#include "PhComponent3d.hpp"
#include "PhReflection.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhMaterial3d.hpp"
#include "PhPBRMaterial3d.hpp"
#include "PhMesh3d.hpp"
#include "PhModel3d.hpp"
#include "PhNode3d.hpp"
#include <iostream>

struct PhMeshRenderer3d::Impl {
  std::shared_ptr<PhModel3d>   model;
  std::shared_ptr<PhMaterial3d> material;

  bool castShadows    = true;
  bool receiveShadows = true;
};

PhMeshRenderer3d::PhMeshRenderer3d() : _impl(std::make_unique<Impl>()) {}

PhMeshRenderer3d::~PhMeshRenderer3d() = default;

void PhMeshRenderer3d::setModel(std::shared_ptr<PhModel3d> model) {
  _impl->model = model;
}

std::shared_ptr<PhModel3d> PhMeshRenderer3d::getModel() const {
  return _impl->model;
}

void PhMeshRenderer3d::setMaterial(std::shared_ptr<PhMaterial3d> material) {
  _impl->material = material;
}

std::shared_ptr<PhMaterial3d> PhMeshRenderer3d::getMaterial() const {
  return _impl->material;
}

void PhMeshRenderer3d::render(PhGpuCommandBuffer &commandBuffer,
                               const PhMatrix4f &viewProjection,
                               const PhVector3f &cameraPosition) {
  if (!_impl->model || !_impl->material || !_impl->model->isLoaded())
    return;

  PhMatrix4f modelMatrix =
      getNode() ? getNode()->getWorldMatrix() : PhMatrix4f::Identity();

  PhMaterialRenderContext ctx;
  ctx.mvp            = viewProjection * modelMatrix;
  ctx.modelMatrix    = modelMatrix;
  ctx.cameraPosition = cameraPosition;

  _impl->material->bind(commandBuffer, ctx);

  auto &subMeshes = _impl->model->getSubMeshes();
  for (auto &subMesh : subMeshes) {
    if (!subMesh.mesh || !subMesh.mesh->isGpuReady()) continue;
    auto *vb = subMesh.mesh->getVertexBuffer();
    auto *ib = subMesh.mesh->getIndexBuffer();
    if (!vb || !ib) continue;

    commandBuffer.bindVertexBuffer(0, *vb, 0);
    commandBuffer.bindIndexBuffer(*ib, 0, false);

    if (subMesh.material)
      subMesh.material->bindSubmesh(commandBuffer);

    commandBuffer.drawIndexed(subMesh.mesh->getIndexCount(), 1, 0, 0, 0);
  }
}

void PhMeshRenderer3d::setCastShadows(bool castShadows) {
  _impl->castShadows = castShadows;
}

bool PhMeshRenderer3d::getCastShadows() const { return _impl->castShadows; }

void PhMeshRenderer3d::setReceiveShadows(bool receiveShadows) {
  _impl->receiveShadows = receiveShadows;
}

bool PhMeshRenderer3d::getReceiveShadows() const {
  return _impl->receiveShadows;
}

PH_REGISTRATION {
  PhType<PhMeshRenderer3d>("PhMeshRenderer3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .property("castShadows",
                [](const PhMeshRenderer3d &m) { return m.getCastShadows(); },
                [](PhMeshRenderer3d &m, bool v) { m.setCastShadows(v); })
      .property("receiveShadows",
                [](const PhMeshRenderer3d &m) { return m.getReceiveShadows(); },
                [](PhMeshRenderer3d &m, bool v) { m.setReceiveShadows(v); });
}

void PhMeshRenderer3d::onStart() {
  // Resources are managed by PhResourceServer
  // Check if model is GPU-ready
  if (_impl->model && !_impl->model->isGpuReady()) {
    std::cerr << "Model is not GPU-ready." << std::endl;
  }
}

void PhMeshRenderer3d::onStop() {
  // Resources are managed by PhResourceServer, no cleanup needed here
}
