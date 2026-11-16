#pragma once

#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <vector>

class PH_API PhTactileSensorComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTactileSensorComponent3d();
  ~PhTactileSensorComponent3d() override;

  PhTactileSensorComponent3d(const PhTactileSensorComponent3d &) = delete;
  PhTactileSensorComponent3d &
  operator=(const PhTactileSensorComponent3d &) = delete;

  const std::vector<PhVector3f> &getTaxelPositions() const;
  void setTaxelPositions(std::vector<PhVector3f> positions);
  const std::vector<PhVector3f> &getTaxelNormals() const;
  void setTaxelNormals(std::vector<PhVector3f> normals);
  const std::vector<PhVector3f> &getTaxelTangent1() const;
  void setTaxelTangent1(std::vector<PhVector3f> tangent);
  const std::vector<PhVector3f> &getTaxelTangent2() const;
  void setTaxelTangent2(std::vector<PhVector3f> tangent);
  const std::vector<uint32_t> &getTriangles() const;
  void setTriangles(std::vector<uint32_t> triangles);

  // Channel-major normal, tangent 1 and tangent 2 readings. Runtime write-back
  // owns this transient array; authored taxel geometry remains unchanged.
  const std::vector<float> &getValues() const;
  void applyValues(std::vector<float> values);
};
