#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhMatrix.hpp"
#include "PhVector.hpp"
#include <memory>

/**
 * @brief 3d camera component
 *
 * PhCamera3d provides camera functionality for 3d scenes, including
 * perspective and orthographic projections.
 */
class PH_API PhCamera3d : public PhComponent3d {
public:
  enum class ProjectionType { Perspective, Orthographic };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCamera3d();
  ~PhCamera3d() override;

  // Delete copy and move
  PhCamera3d(const PhCamera3d &) = delete;
  PhCamera3d &operator=(const PhCamera3d &) = delete;
  PhCamera3d(PhCamera3d &&) = delete;
  PhCamera3d &operator=(PhCamera3d &&) = delete;

  // Projection
  /**
   * @brief Set perspective projection
   * @param fov Field of view in degrees
   * @param aspectRatio Aspect ratio (width / height)
   * @param nearPlane Near clipping plane
   * @param farPlane Far clipping plane
   */
  void setPerspective(float fov, float aspectRatio, float nearPlane,
                      float farPlane);

  /**
   * @brief Set orthographic projection
   * @param left Left boundary
   * @param right Right boundary
   * @param bottom Bottom boundary
   * @param top Top boundary
   * @param nearPlane Near clipping plane
   * @param farPlane Far clipping plane
   */
  void setOrthographic(float left, float right, float bottom, float top,
                       float nearPlane, float farPlane);

  /**
   * @brief Get projection type
   */
  ProjectionType getProjectionType() const;

  /**
   * @brief Set projection type while keeping the current projection values
   */
  void setProjectionType(ProjectionType type);

  /**
   * @brief Get projection matrix
   */
  PhMatrix4f getProjectionMatrix() const;

  /**
   * @brief Get view matrix (camera transform)
   */
  PhMatrix4f getViewMatrix() const;

  /**
   * @brief Get view-projection matrix
   */
  PhMatrix4f getViewProjectionMatrix() const;

  // Parameters
  /**
   * @brief Set field of view (perspective only)
   * @param fov Field of view in degrees
   */
  void setFieldOfView(float fov);

  /**
   * @brief Get field of view
   */
  float getFieldOfView() const;

  /**
   * @brief Set aspect ratio
   * @param aspectRatio Aspect ratio (width / height)
   */
  void setAspectRatio(float aspectRatio);

  /**
   * @brief Get aspect ratio
   */
  float getAspectRatio() const;

  /**
   * @brief Set near clipping plane
   * @param nearPlane Near plane distance
   */
  void setNearPlane(float nearPlane);

  /**
   * @brief Get near clipping plane
   */
  float getNearPlane() const;

  /**
   * @brief Set far clipping plane
   * @param farPlane Far plane distance
   */
  void setFarPlane(float farPlane);

  /**
   * @brief Get far clipping plane
   */
  float getFarPlane() const;

  // Viewport
  /**
   * @brief Set viewport (normalized 0-1 coordinates)
   * @param x Viewport x
   * @param y Viewport y
   * @param width Viewport width
   * @param height Viewport height
   */
  void setViewport(float x, float y, float width, float height);

  /**
   * @brief Get viewport
   * @return Vector4 (x, y, width, height)
   */
  PhVector4f getViewport() const;

  // Culling
  /**
   * @brief Enable/disable frustum culling
   * @param enabled true to enable culling
   */
  void setCullingEnabled(bool enabled);

  /**
   * @brief Check if culling is enabled
   */
  bool isCullingEnabled() const;

protected:
  void onUpdate(double deltaTime) override;

private:
  void updateProjectionMatrix();
};
