#include "PhMeshRenderer3d.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhMaterial.hpp"
#include "PhModel.hpp"
#include "PhNode.hpp"
#include <iostream>

struct PhMeshRenderer3d::Impl {
  std::shared_ptr<PhModel> model;
  std::shared_ptr<PhMaterial> material;

  bool castShadows = true;
  bool receiveShadows = true;
};

PhMeshRenderer3d::PhMeshRenderer3d() : _impl(std::make_unique<Impl>()) {}

PhMeshRenderer3d::~PhMeshRenderer3d() = default;

void PhMeshRenderer3d::setModel(std::shared_ptr<PhModel> model) {
  _impl->model = model;
}

std::shared_ptr<PhModel> PhMeshRenderer3d::getModel() const {
  return _impl->model;
}

void PhMeshRenderer3d::setMaterial(std::shared_ptr<PhMaterial> material) {
  _impl->material = material;
}

std::shared_ptr<PhMaterial> PhMeshRenderer3d::getMaterial() const {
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

  // Draw each mesh
  auto &meshes = _impl->model->getMeshes();
  for (auto &mesh : meshes) {
    if (!mesh.vertexBuffer || !mesh.indexBuffer) {
      continue;
    }

    // Bind vertex buffer
    commandBuffer.bindVertexBuffer(0, *(mesh.vertexBuffer), 0);

    // Bind index buffer (assuming 32-bit indices)
    commandBuffer.bindIndexBuffer(*(mesh.indexBuffer), 0, false);

    // Bind texture if available
    if (mesh.hasTexture && mesh.gpuTexture && mesh.gpuSampler) {
      commandBuffer.bindFragmentSampler(0, *(mesh.gpuTexture),
                                         *(mesh.gpuSampler));
    }

    // Draw indexed
    commandBuffer.drawIndexed(mesh.indexCount, 1, 0, 0, 0);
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
  // Ensure model is loaded and GPU-ready
  if (_impl->model && !_impl->model->isGpuReady()) {
    if (_impl->model->isStarted()) {
      // Model is started but not GPU ready - this shouldn't happen
      std::cerr << "Model is started but not GPU-ready." << std::endl;
    } else {
      // Start the model resource
      _impl->model->start();
    }
  }

  // Ensure material is started
  if (_impl->material && !_impl->material->isStarted()) {
    _impl->material->start();
  }
}

void PhMeshRenderer3d::onStop() {
  // Resources are managed by PhResourceServer, no cleanup needed here
}
