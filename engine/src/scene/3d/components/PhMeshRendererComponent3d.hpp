#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhMatrix.hpp"
#include "PhVector.hpp"
#include <memory>

class PhModel3d;
class PhMaterial3d;
class PhGpuCommandBuffer;

/**
 * @brief 3d mesh renderer component
 *
 * PhMeshRendererComponent3d renders a 3d model with a material.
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

  // Mesh (reference to PhModel3d resource)
  /**
   * @brief Set model to render
   * @param model Model resource
   */
  void setModel(std::shared_ptr<PhModel3d> model);

  /**
   * @brief Get model
   */
  std::shared_ptr<PhModel3d> getModel() const;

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
