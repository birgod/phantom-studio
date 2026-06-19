#include "PhMeshRendererComponent3d.hpp"
#include "PhComponent3d.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhMaterial3d.hpp"
#include "PhMesh3d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"

struct PhMeshRendererComponent3d::Impl {
  PhResourceRef<PhMesh3d> mesh;
  std::vector<PhResourceRef<PhMaterial3d>> materials;
  bool active = false;

  bool castShadows = true;
  bool receiveShadows = true;
};

PhMeshRendererComponent3d::PhMeshRendererComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhMeshRendererComponent3d::~PhMeshRendererComponent3d() = default;

void PhMeshRendererComponent3d::setMesh(PhSharedRef<PhMesh3d> mesh) {
  if (_impl->mesh.get() == mesh.get()) {
    return;
  }
  _impl->mesh.set(mesh.shared());
  if (_impl->active)
    _impl->mesh.setActive(true);
  notifyPropertyChanged("mesh");
}

PhSharedRef<PhMesh3d> PhMeshRendererComponent3d::getMesh() const {
  return _impl->mesh.shared();
}

void PhMeshRendererComponent3d::setMaterials(
    std::vector<std::shared_ptr<PhMaterial3d>> materials) {
  _impl->materials.clear();
  _impl->materials.reserve(materials.size());
  for (auto &m : materials) {
    PhResourceRef<PhMaterial3d> slot(std::move(m));
    slot.setActive(_impl->active);
    _impl->materials.push_back(std::move(slot));
  }
  notifyPropertyChanged("materials");
}

std::vector<std::shared_ptr<PhMaterial3d>>
PhMeshRendererComponent3d::getMaterials() const {
  std::vector<std::shared_ptr<PhMaterial3d>> out;
  out.reserve(_impl->materials.size());
  for (const auto &m : _impl->materials)
    out.push_back(m.shared());
  return out;
}

void PhMeshRendererComponent3d::setMaterialAt(
    uint32_t slotIndex, std::shared_ptr<PhMaterial3d> material) {
  if (slotIndex >= _impl->materials.size()) {
    _impl->materials.resize(slotIndex + 1);
  }
  _impl->materials[slotIndex].set(std::move(material));
  _impl->materials[slotIndex].setActive(_impl->active);
  notifyPropertyChanged("materials");
}

std::shared_ptr<PhMaterial3d>
PhMeshRendererComponent3d::getMaterialAt(uint32_t slotIndex) const {
  if (slotIndex >= _impl->materials.size()) {
    return nullptr;
  }
  return _impl->materials[slotIndex].shared();
}

void PhMeshRendererComponent3d::render3d(PhGpuCommandBuffer &commandBuffer,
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
    // One submesh-less mesh: each material slot is a render layer drawn over the
    // whole mesh (Unity-style). With a single material this is one draw; extra
    // slots add overlay passes (e.g. base + outline) in slot order.
    if (_impl->materials.empty()) {
      return;
    }
    commandBuffer.bindVertexBuffer(0, *vb, 0);
    commandBuffer.bindIndexBuffer(*ib, 0, false);
    for (auto &slot : _impl->materials) {
      auto *mat = slot.get();
      // Skip the draw when the pipeline is not ready, else SDL_GPU asserts on an
      // indexed draw with no pipeline bound.
      if (!mat || !mat->bind(commandBuffer, ctx)) {
        continue;
      }
      commandBuffer.drawIndexed(_impl->mesh->getIndexCount(), 1, 0, 0, 0);
    }
  } else {
    commandBuffer.bindVertexBuffer(0, *vb, 0);
    commandBuffer.bindIndexBuffer(*ib, 0, false);
    for (const auto &sub : subMeshes) {
      uint32_t slotIdx = sub.materialSlotIndex;
      auto *mat = (slotIdx < _impl->materials.size())
                      ? _impl->materials[slotIdx].get()
                      : nullptr;
      if (!mat) {
        continue;
      }
      if (!mat->bind(commandBuffer, ctx)) {
        continue;
      }
      commandBuffer.drawIndexed(sub.indexCount, 1, sub.firstIndex,
                                sub.vertexOffset, 0);
    }
  }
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
      .type_meta("nodePreset", "Mesh")
      .type_meta("presetCategory", "Geometry")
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
      // Mesh + materials are stored as resource references (ids), resolved on
      // load. Imported model parts are published into the ResourceServer with
      // stable ids, so these edit as ordinary object references in the
      // inspector (single ref + ref list).
      .property("mesh", &PhMeshRendererComponent3d::getMesh,
                &PhMeshRendererComponent3d::setMesh)
      .property("materials", &PhMeshRendererComponent3d::getMaterials,
                &PhMeshRendererComponent3d::setMaterials)
      .property_meta("refElement", "PhMaterial3d");
}

void PhMeshRendererComponent3d::onLoad() {
  // Mesh + material references are resolved by the scene archive before load;
  // activating the holders brings them (and their textures) online while
  // loaded.
  _impl->active = true;
  _impl->mesh.setActive(true);
  for (auto &m : _impl->materials)
    m.setActive(true);
}

void PhMeshRendererComponent3d::onUnload() {
  _impl->active = false;
  _impl->mesh.setActive(false);
  for (auto &m : _impl->materials)
    m.setActive(false);
}

void PhMeshRendererComponent3d::onStart() {}

void PhMeshRendererComponent3d::onStop() {}
