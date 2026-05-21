#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhMatrix.hpp"
#include "PhScene.hpp"
#include "PhVector.hpp"
#include <memory>
#include <vector>

class PhNode3d;
class PhCameraComponent3d;
class PhLightComponent3d;
class PhGpuCommandBuffer;

/**
 * @brief 3d scene with camera and lighting
 *
 * PhScene3d extends PhScene with 3d-specific features like cameras,
 * lights, and a 3d rendering pipeline.
 */
class PH_API PhScene3d : public PhScene {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScene3d();
  ~PhScene3d() override;

  // Delete copy and move
  PhScene3d(const PhScene3d &) = delete;
  PhScene3d &operator=(const PhScene3d &) = delete;
  PhScene3d(PhScene3d &&) = delete;
  PhScene3d &operator=(PhScene3d &&) = delete;

  // Camera management
  /**
   * @brief Set active camera
   * @param camera Camera to activate
   */
  void setActiveCamera(PhCameraComponent3d *camera);

  /**
   * @brief Get active camera
   */
  PhCameraComponent3d *getActiveCamera();
  const PhCameraComponent3d *getActiveCamera() const;

  // Lighting
  /**
   * @brief Add light to the scene
   * @param light Light to add
   */
  void addLight(PhLightComponent3d *light);

  /**
   * @brief Remove light from the scene
   * @param light Light to remove
   */
  void removeLight(PhLightComponent3d *light);

  /**
   * @brief Get all lights in the scene
   */
  std::vector<PhLightComponent3d *> getLights() const;

  // Rendering
  /**
   * @brief Set clear color
   * @param color Clear color
   */
  void setClearColor(const PhColor &color);

  /**
   * @brief Get clear color
   */
  PhColor getClearColor() const;

  /**
   * @brief Set ambient light color
   * @param color Ambient light color
   */
  void setAmbientLight(const PhColor &color);

  /**
   * @brief Get ambient light color
   */
  PhColor getAmbientLight() const;

  // Scene graph root
  /**
   * @brief Get root node of the 3d scene
   */
  PhNode3d *getRootNode();
  const PhNode3d *getRootNode() const;

  // Direct render (for editor integration without threading)
  /**
   * @brief Render the scene directly into the given command buffer.
   *
   * Call this between beginRenderPass / endRenderPass.
   * Requires an active camera to be set.
   */
  void renderScene(PhGpuCommandBuffer &commandBuffer);

  // Thread-safe node removal: blocks until the render is not in progress,
  // detaches the node from its parent, then queues it for deletion.
  // Must call flushPendingDeletions() at the render/main-thread sync point.
  void removeNodeSafe(PhNode3d *node);
  void flushPendingDeletions();

protected:
  void onSceneStart() override;
  void onSceneStop() override;
  void onSceneUpdate(double deltaTime) override;
  void onSceneRender(PhGpuCommandBuffer &commandBuffer) override;

private:
  void renderNode(PhNode3d *node, PhGpuCommandBuffer &commandBuffer,
                  const PhMatrix4f &viewProjection,
                  const PhVector3f &cameraPosition);
};
