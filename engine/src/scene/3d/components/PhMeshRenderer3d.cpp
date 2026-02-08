#include "PhMeshRenderer3d.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhMaterial3d.hpp"
#include "PhMesh3d.hpp"
#include "PhModel3d.hpp"
#include "PhNode3d.hpp"
#include "PhTexture.hpp"
#include <iostream>

struct PhMeshRenderer3d::Impl {
  std::shared_ptr<PhModel3d> model;
  std::shared_ptr<PhMaterial3d> material;

  bool castShadows = true;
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
                               const PhMatrix4f &viewProjection) {
  if (!_impl->model || !_impl->material) {
    return;
  }

  if (!_impl->model->isGpuReady()) {
    return;
  }

  // Bind material (pipeline, textures, uniforms)
  _impl->material->bind(commandBuffer);

  // Get world matrix from node
  PhMatrix4f modelMatrix = PhMatrix4f::Identity();
  if (getNode()) {
    modelMatrix = getNode()->getWorldMatrix();
  }

  // Calculate MVP matrix
  PhMatrix4f mvp = viewProjection * modelMatrix;

  // TODO: Push MVP matrix to GPU (push constants or UBO)
  // For now, we just bind the pipeline and draw

  // Draw each submesh
  auto &subMeshes = _impl->model->getSubMeshes();
  for (auto &subMesh : subMeshes) {
    if (!subMesh.mesh || !subMesh.mesh->isGpuReady()) {
      continue;
    }

    auto *vertexBuffer = subMesh.mesh->getVertexBuffer();
    auto *indexBuffer = subMesh.mesh->getIndexBuffer();

    if (!vertexBuffer || !indexBuffer) {
      continue;
    }

    // Bind vertex buffer
    commandBuffer.bindVertexBuffer(0, *vertexBuffer, 0);

    // Bind index buffer (assuming 32-bit indices)
    commandBuffer.bindIndexBuffer(*indexBuffer, 0, false);

    // Bind texture if available
    if (subMesh.texture && subMesh.texture->isGpuReady()) {
      auto *gpuTexture = subMesh.texture->getGpuTexture();
      auto *gpuSampler = subMesh.texture->getGpuSampler();
      if (gpuTexture && gpuSampler) {
        commandBuffer.bindFragmentSampler(0, *gpuTexture, *gpuSampler);
      }
    }

    // Draw indexed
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
