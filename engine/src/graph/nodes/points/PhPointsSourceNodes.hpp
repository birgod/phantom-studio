#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "device/sensor/PhSensor.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

class PhMesh3dResource;
class PhTableResource;

enum class PhPointsOnMesh : uint8_t { Surface, Vertices };

// Points on a mesh, made on the GPU and staying there: spread evenly over its
// surface, or one on each of its vertices. Each has the mesh's colour there and
// stands on it, +Y along the normal. The mesh is as its resource has it, not
// bent by a skeleton.
class PH_API PhPointsFromMeshNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPointsFromMeshNode();
  ~PhPointsFromMeshNode() override;

  PhRef<PhMesh3dResource> mesh() const;
  void setMesh(PhRef<PhMesh3dResource> mesh);
  PhPointsOnMesh placing() const;
  void setPlacing(PhPointsOnMesh placing);
  int count() const;
  void setCount(int count);
  int seed() const;
  void setSeed(int seed);

  PhDiagnostic status() const;

  void process() override;
};

// A depth image as points, as Depth To Point Cloud makes them, but on the GPU:
// for a picture that is only shown, or gone on with there. A pixel without a
// reading is a point that is not shown, so there are always as many.
class PH_API PhPointsFromDepthNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPointsFromDepthNode();
  ~PhPointsFromDepthNode() override;

  int stride() const;
  void setStride(int stride);
  // 0 = the sample's own working range.
  float minDepth() const;
  void setMinDepth(float metres);
  float maxDepth() const;
  void setMaxDepth(float metres);
  PhSensorAxes axes() const;
  void setAxes(PhSensorAxes axes);

  PhDiagnostic status() const;

  void process() override;
};

// The rows of a Table as points: x, y and z in metres, and where there are such
// columns r, g, b and a from 0 to 1, and intensity.
class PH_API PhPointsFromTableNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPointsFromTableNode();
  ~PhPointsFromTableNode() override;

  PhRef<PhTableResource> table() const;
  void setTable(PhRef<PhTableResource> table);

  PhDiagnostic status() const;

  void process() override;

protected:
  void onStart() override;
};
