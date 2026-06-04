#include "PhMeshRendererComponent3d.hpp"
#include "PhAssetServer.hpp"
#include "PhComponent3d.hpp"
#include "PhEngine.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhMaterial3d.hpp"
#include "PhMesh3d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include "PhResourceServer.hpp"
#include "PhSceneContainer3d.hpp"

struct PhMeshRendererComponent3d::Impl {
  std::shared_ptr<PhMesh3d> mesh;
  std::vector<std::shared_ptr<PhMaterial3d>> materials;
  std::string sourceContainerId;

  bool castShadows = true;
  bool receiveShadows = true;
};

PhMeshRendererComponent3d::PhMeshRendererComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhMeshRendererComponent3d::~PhMeshRendererComponent3d() = default;

void PhMeshRendererComponent3d::setMesh(PhSharedRef<PhMesh3d> mesh) {
  auto ptr = mesh.shared();
  if (_impl->mesh == ptr) {
    return;
  }
  _impl->mesh = std::move(ptr);
  notifyPropertyChanged("mesh");
}

PhSharedRef<PhMesh3d> PhMeshRendererComponent3d::getMesh() const {
  return PhSharedRef<PhMesh3d>(_impl->mesh);
}

void PhMeshRendererComponent3d::setMaterials(
    std::vector<std::shared_ptr<PhMaterial3d>> materials) {
  _impl->materials = std::move(materials);
  notifyPropertyChanged("materials");
}

const std::vector<std::shared_ptr<PhMaterial3d>> &
PhMeshRendererComponent3d::getMaterials() const {
  return _impl->materials;
}

void PhMeshRendererComponent3d::setMaterialAt(
    uint32_t slotIndex, std::shared_ptr<PhMaterial3d> material) {
  if (slotIndex >= _impl->materials.size()) {
    _impl->materials.resize(slotIndex + 1);
  }
  _impl->materials[slotIndex] = std::move(material);
  notifyPropertyChanged("materials");
}

std::shared_ptr<PhMaterial3d>
PhMeshRendererComponent3d::getMaterialAt(uint32_t slotIndex) const {
  if (slotIndex >= _impl->materials.size()) {
    return nullptr;
  }
  return _impl->materials[slotIndex];
}

void PhMeshRendererComponent3d::render(PhGpuCommandBuffer &commandBuffer,
                                       const PhMatrix4f &viewProjection,
                                       const PhVector3f &cameraPosition) {
  if (!_impl->mesh) {
    return;
  }

  PhMatrix4f modelMatrix =
      getNode() ? getNode()->getWorldMatrix() : PhMatrix4f::Identity();

  PhMaterialRenderContext ctx;
  ctx.mvp = viewProjection * modelMatrix;
  ctx.modelMatrix = modelMatrix;
  ctx.cameraPosition = cameraPosition;

  auto *vb = _impl->mesh->getVertexBuffer();
  auto *ib = _impl->mesh->getIndexBuffer();
  if (!vb || !ib) {
    return;
  }

  const auto &subMeshes = _impl->mesh->getSubMeshes();

  if (subMeshes.empty()) {
    auto mat = _impl->materials.empty() ? nullptr : _impl->materials[0];
    if (!mat) {
      return;
    }
    mat->bind(commandBuffer, ctx);
    commandBuffer.bindVertexBuffer(0, *vb, 0);
    commandBuffer.bindIndexBuffer(*ib, 0, false);
    commandBuffer.drawIndexed(_impl->mesh->getIndexCount(), 1, 0, 0, 0);
  } else {
    commandBuffer.bindVertexBuffer(0, *vb, 0);
    commandBuffer.bindIndexBuffer(*ib, 0, false);
    for (const auto &sub : subMeshes) {
      uint32_t slotIdx = sub.materialSlotIndex;
      auto mat = (slotIdx < _impl->materials.size()) ? _impl->materials[slotIdx]
                                                     : nullptr;
      if (!mat) {
        continue;
      }
      mat->bind(commandBuffer, ctx);
      commandBuffer.drawIndexed(sub.indexCount, 1, sub.firstIndex,
                                sub.vertexOffset, 0);
    }
  }
}

void PhMeshRendererComponent3d::setSourceContainerId(const std::string &id) {
  _impl->sourceContainerId = id;
}

const std::string &PhMeshRendererComponent3d::getSourceContainerId() const {
  return _impl->sourceContainerId;
}

void PhMeshRendererComponent3d::setCastShadows(bool castShadows) {
  if (_impl->castShadows == castShadows) {
    return;
  }
  _impl->castShadows = castShadows;
  notifyPropertyChanged("castShadows");
}

bool PhMeshRendererComponent3d::getCastShadows() const {
  return _impl->castShadows;
}

void PhMeshRendererComponent3d::setReceiveShadows(bool receiveShadows) {
  if (_impl->receiveShadows == receiveShadows) {
    return;
  }
  _impl->receiveShadows = receiveShadows;
  notifyPropertyChanged("receiveShadows");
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
          [](PhMeshRendererComponent3d &m, bool v) { m.setReceiveShadows(v); })
      .property("sourceContainerId",
                &PhMeshRendererComponent3d::getSourceContainerId,
                &PhMeshRendererComponent3d::setSourceContainerId)
      .property_meta("editorVisible", false);
}

// Resolve mesh + materials from the referenced scene-container asset. Driven by
// the serialized sourceContainerId so the scene archive stays type-agnostic.
void PhMeshRendererComponent3d::onLoad() {
  if (_impl->mesh || _impl->sourceContainerId.empty())
    return;
  auto *rs = PhEngine::getInstance().getSubsystem<PhResourceServer>();
  if (!rs)
    return;
  auto *as = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  auto container = rs->create<PhSceneContainer3d>(_impl->sourceContainerId);
  if (container && !container->isLoaded() && as) {
    if (const PhAsset *asset = as->getById(_impl->sourceContainerId))
      container->loadFromFile(PhAssetServer::resolveSource(*asset));
  }
  if (container && container->isLoaded()) {
    setMesh(container->toMesh3d());
    setMaterials(container->toMaterialList());
  }
}

void PhMeshRendererComponent3d::onStart() {}

void PhMeshRendererComponent3d::onStop() {}
