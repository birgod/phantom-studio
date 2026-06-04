#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhMatrix.hpp"
#include "PhRef.hpp"
#include "PhVector.hpp"
#include <memory>
#include <string>
#include <vector>

class PhMaterial3d;
class PhGpuCommandBuffer;
class PhMesh3d;

class PH_API PhMeshRendererComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMeshRendererComponent3d();
  ~PhMeshRendererComponent3d() override;

  PhMeshRendererComponent3d(const PhMeshRendererComponent3d &) = delete;
  PhMeshRendererComponent3d &
  operator=(const PhMeshRendererComponent3d &) = delete;
  PhMeshRendererComponent3d(PhMeshRendererComponent3d &&) = delete;
  PhMeshRendererComponent3d &operator=(PhMeshRendererComponent3d &&) = delete;

  void setMesh(PhSharedRef<PhMesh3d> mesh);
  PhSharedRef<PhMesh3d> getMesh() const;

  void setMaterials(std::vector<std::shared_ptr<PhMaterial3d>> materials);
  const std::vector<std::shared_ptr<PhMaterial3d>> &getMaterials() const;
  void setMaterialAt(uint32_t slotIndex, std::shared_ptr<PhMaterial3d> material);
  std::shared_ptr<PhMaterial3d> getMaterialAt(uint32_t slotIndex) const;

  // Serialization hint: the asset that generated this mesh (not used in rendering)
  void setSourceContainerId(const std::string &id);
  const std::string &getSourceContainerId() const;

  void render(PhGpuCommandBuffer &commandBuffer,
              const PhMatrix4f &viewProjection,
              const PhVector3f &cameraPosition);

  void setCastShadows(bool castShadows);
  bool getCastShadows() const;

  void setReceiveShadows(bool receiveShadows);
  bool getReceiveShadows() const;

protected:
  void onLoad() override;
  void onStart() override;
  void onStop() override;
};
