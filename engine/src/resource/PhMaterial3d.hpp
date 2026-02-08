#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhMatrix.hpp"
#include "PhResource.hpp"
#include "PhVector.hpp"
#include <memory>
#include <string>

class PhGpuPipeline;
class PhGpuTexture;
class PhGpuCommandBuffer;

/**
 * @brief 3d material resource (shader + parameters)
 *
 * PhMaterial3d combines a graphics pipeline (shader) with textures and
 * parameters that can be bound to the GPU for 3d rendering.
 */
class PH_API PhMaterial3d : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMaterial3d();
  ~PhMaterial3d() override;

  // Delete copy and move
  PhMaterial3d(const PhMaterial3d &) = delete;
  PhMaterial3d &operator=(const PhMaterial3d &) = delete;
  PhMaterial3d(PhMaterial3d &&) = delete;
  PhMaterial3d &operator=(PhMaterial3d &&) = delete;

  // Shader
  /**
   * @brief Set graphics pipeline (shader)
   * @param pipeline Graphics pipeline
   */
  void setShader(std::shared_ptr<PhGpuPipeline> pipeline);

  /**
   * @brief Get graphics pipeline
   */
  std::shared_ptr<PhGpuPipeline> getShader() const;

  // Textures
  /**
   * @brief Set texture parameter
   * @param name Parameter name
   * @param texture Texture
   */
  void setTexture(const std::string &name,
                  std::shared_ptr<PhGpuTexture> texture);

  /**
   * @brief Get texture parameter
   * @param name Parameter name
   */
  std::shared_ptr<PhGpuTexture> getTexture(const std::string &name) const;

  // Parameters
  /**
   * @brief Set float parameter
   * @param name Parameter name
   * @param value Float value
   */
  void setFloat(const std::string &name, float value);

  /**
   * @brief Get float parameter
   * @param name Parameter name
   * @return Float value (0.0 if not found)
   */
  float getFloat(const std::string &name) const;

  /**
   * @brief Set vector parameter
   * @param name Parameter name
   * @param value Vector value
   */
  void setVector(const std::string &name, const PhVector4f &value);

  /**
   * @brief Get vector parameter
   * @param name Parameter name
   * @return Vector value (zero vector if not found)
   */
  PhVector4f getVector(const std::string &name) const;

  /**
   * @brief Set color parameter
   * @param name Parameter name
   * @param value Color value
   */
  void setColor(const std::string &name, const PhColor &value);

  /**
   * @brief Get color parameter
   * @param name Parameter name
   * @return Color value (black if not found)
   */
  PhColor getColor(const std::string &name) const;

  /**
   * @brief Set matrix parameter
   * @param name Parameter name
   * @param value Matrix value
   */
  void setMatrix(const std::string &name, const PhMatrix4f &value);

  /**
   * @brief Get matrix parameter
   * @param name Parameter name
   * @return Matrix value (identity if not found)
   */
  PhMatrix4f getMatrix(const std::string &name) const;

  /**
   * @brief Bind material to command buffer (apply pipeline and parameters)
   * @param commandBuffer Command buffer
   */
  void bind(PhGpuCommandBuffer &commandBuffer);
};
