#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhComponent3d.hpp"
#include <memory>

/**
 * @brief 3d light component
 *
 * PhLightComponent3d provides lighting for 3d scenes.
 * Supports directional, point, and spot lights.
 */
class PH_API PhLightComponent3d : public PhComponent3d {
public:
  enum class LightType { Directional, Point, Spot };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLightComponent3d();
  ~PhLightComponent3d() override;

  // Delete copy and move
  PhLightComponent3d(const PhLightComponent3d &) = delete;
  PhLightComponent3d &operator=(const PhLightComponent3d &) = delete;
  PhLightComponent3d(PhLightComponent3d &&) = delete;
  PhLightComponent3d &operator=(const PhLightComponent3d &&) = delete;

  // Type
  /**
   * @brief Set light type
   * @param type Light type
   */
  void setLightType(LightType type);

  /**
   * @brief Get light type
   */
  LightType getLightType() const;

  // Properties
  /**
   * @brief Set light color
   * @param color Light color
   */
  void setColor(const PhColor &color);

  /**
   * @brief Get light color
   */
  PhColor getColor() const;

  /**
   * @brief Set light intensity
   * @param intensity Light intensity (multiplier)
   */
  void setIntensity(float intensity);

  /**
   * @brief Get light intensity
   */
  float getIntensity() const;

  /**
   * @brief Set light range (point and spot lights only)
   * @param range Light range
   */
  void setRange(float range);

  /**
   * @brief Get light range
   */
  float getRange() const;

  // Spot light specific
  /**
   * @brief Set spot angle (spot lights only)
   * @param angle Outer cone angle in degrees
   */
  void setSpotAngle(float angle);

  /**
   * @brief Get spot angle
   */
  float getSpotAngle() const;

  /**
   * @brief Set inner spot angle (spot lights only)
   * @param angle Inner cone angle in degrees
   */
  void setInnerSpotAngle(float angle);

  /**
   * @brief Get inner spot angle
   */
  float getInnerSpotAngle() const;

  // Shadows
  /**
   * @brief Enable/disable shadow casting
   * @param castShadows true to cast shadows
   */
  void setCastShadows(bool castShadows);

  /**
   * @brief Check if casting shadows
   */
  bool getCastShadows() const;

protected:
  void onUpdate(double deltaTime) override;
};
