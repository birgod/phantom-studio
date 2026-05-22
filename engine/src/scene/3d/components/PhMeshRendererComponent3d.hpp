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
class PhSceneContainer3d;

/**
 * @brief 3d mesh renderer component
 *
 * PhMeshRendererComponent3d renders 3D scene-container primitives.
 */
class PH_API PhMeshRendererComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMeshRendererComponent3d();
  ~PhMeshRendererComponent3d() override;

  // Delete copy and move
  PhMeshRendererComponent3d(const PhMeshRendererComponent3d &) = delete;
  PhMeshRendererComponent3d &
  operator=(const PhMeshRendererComponent3d &) = delete;
  PhMeshRendererComponent3d(PhMeshRendererComponent3d &&) = delete;
  PhMeshRendererComponent3d &operator=(PhMeshRendererComponent3d &&) = delete;

  void setSceneContainer(PhSharedRef<PhSceneContainer3d> sceneContainer);
  PhSharedRef<PhSceneContainer3d> getSceneContainer() const;

  void setPrimitiveIds(std::vector<std::string> primitiveIds);
  const std::vector<std::string> &getPrimitiveIds() const;
  void clearPrimitiveIds();

  void setMaterial(std::shared_ptr<PhMaterial3d> material);
  std::shared_ptr<PhMaterial3d> getMaterial() const;

  void render(PhGpuCommandBuffer &commandBuffer,
              const PhMatrix4f &viewProjection,
              const PhVector3f &cameraPosition);

  // Visibility
  /**
   * @brief Enable/disable shadow casting
   * @param castShadows true to cast shadows
   */
  void setCastShadows(bool castShadows);

  /**
   * @brief Check if casting shadows
   */
  bool getCastShadows() const;

  /**
   * @brief Enable/disable shadow receiving
   * @param receiveShadows true to receive shadows
   */
  void setReceiveShadows(bool receiveShadows);

  /**
   * @brief Check if receiving shadows
   */
  bool getReceiveShadows() const;

protected:
  void onStart() override;
  void onStop() override;
};
