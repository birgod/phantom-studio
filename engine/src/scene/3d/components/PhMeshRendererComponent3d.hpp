#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include <memory>
#include <vector>

class PhMaterial3dResource;
class PhGpuCommandBuffer;
class PhMesh3dResource;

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

  void
  setMaterials(std::vector<std::shared_ptr<PhMaterial3dResource>> materials);
  std::vector<std::shared_ptr<PhMaterial3dResource>> getMaterials() const;
  void setMaterialAt(uint32_t slotIndex,
                     std::shared_ptr<PhMaterial3dResource> material);
  std::shared_ptr<PhMaterial3dResource> getMaterialAt(uint32_t slotIndex) const;

  void render3d(const PhRender3dContext &context) override;
  bool drawsInPass(PhRender3dPass pass) const override;
  void renderDepth3d(const PhDepthRender3dContext &context) override;
  uint64_t depthSignature() const override;

  void setCastShadows(bool castShadows);
  bool getCastShadows() const;

  void setReceiveShadows(bool receiveShadows);
  bool getReceiveShadows() const;

  void setReceiveProjectors(bool receiveProjectors);
  bool getReceiveProjectors() const;

protected:
  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
};
