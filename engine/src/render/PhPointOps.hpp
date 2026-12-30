#pragma once

#include "core/PhColor.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhGpuPoints.hpp"
#include "render/PhMeshVertices.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>

class PhGpuBuffer;
struct PhDepthFrame;
namespace PhDepthOps {
struct PointCloudParams;
}

// What Noise Points moves.
enum class PhPointNoiseTarget : uint8_t { Position, Swirl, Size };

struct PhPointNoise {
  PhPointNoiseTarget target = PhPointNoiseTarget::Position;
  // How far it moves them at most along each axis, in metres; of a size, how
  // much of it.
  PhVector3f amount{0.1f, 0.1f, 0.1f};
  // How far apart, in metres, two points move as if they had nothing to do
  // with one another.
  float scale = 0.5f;
  int octaves = 1;
  int seed = 0;
  // Where in the noise it is: going on, it changes.
  float phase = 0.0f;
};

enum class PhPointFilterBy : uint8_t { Box, Sphere, Color, Intensity, Share };

// Which points stay. The others are not shown any more.
struct PhPointFilter {
  PhPointFilterBy by = PhPointFilterBy::Box;
  PhVector3f center{0.0f, 0.0f, 0.0f};
  PhVector3f size{1.0f, 1.0f, 1.0f};
  float radius = 0.5f;
  PhColor color = PhColor::White;
  // 0 is that very colour, 1 every one.
  float tolerance = 0.2f;
  PhVector2f range{0.0f, 1.0f};
  float share = 0.5f;
  int seed = 0;
  bool invert = false;
};

enum class PhPointColorBy : uint8_t {
  Constant,
  X,
  Y,
  Z,
  Distance,
  Speed,
  Intensity,
};

struct PhPointColoring {
  PhPointColorBy by = PhPointColorBy::Constant;
  PhColor color = PhColor::White;
  PhColor colorTo = PhColor::White;
  // What has the one and what the other.
  PhVector2f range{0.0f, 1.0f};
  PhVector3f center{0.0f, 0.0f, 0.0f};
  // On the colour they have, or in place of it.
  bool multiply = false;
  float amount = 1.0f;
};

// What is done to points on the GPU, each making new ones of those it is given
// in a submission of its own, and waiting for nothing. All give null when the
// GPU would not.
namespace PhPointOps {

using Points = std::shared_ptr<PhGpuPoints>;

// Moved by the matrix, and what way they face and go with them. How large each
// is is not the matrix's: it is `size` times what it was.
PH_API Points transform(const PhGpuPoints &points, const PhMatrix4f &matrix,
                        float size = 1.0f);
PH_API Points noise(const PhGpuPoints &points, const PhPointNoise &noise);
PH_API Points filter(const PhGpuPoints &points, const PhPointFilter &filter);
PH_API Points color(const PhGpuPoints &points, const PhPointColoring &coloring);
// One after the other, as many as there may be (PhGpuPoints::MostPoints).
PH_API Points merge(std::span<const Points> points);

// Points on a mesh, +Y along its normal.
struct MeshSource {
  PhGpuBuffer *vertices = nullptr; // a mesh's, which lie so:
  PhMeshVertexLayout vertexLayout = PhMeshVertexLayout::Full;
  PhGpuBuffer *triangles = nullptr; // PhMeshSurfaceTable; none: its vertices
  uint32_t available = 0;           // of triangles, or of vertices
  uint32_t count = 0;
  uint32_t seed = 0;
  PhAABB bounds;
};
PH_API Points fromMesh(const MeshSource &source);

} // namespace PhPointOps

// A depth image as points, as PhDepthOps::depthToPointCloud makes them, but
// for those without a reading: they are there and not shown. Keeps the rays of
// the lens from one frame to the next.
class PH_API PhDepthToPoints {
public:
  PhDepthToPoints();
  ~PhDepthToPoints();

  std::shared_ptr<PhGpuPoints> make(const PhDepthFrame &frame,
                                    const PhDepthOps::PointCloudParams &params);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// How many of the points are shown, where they are on average and what box
// they take up, worked out on the GPU and read back once it is through: some
// frames late, and never waited for.
class PH_API PhPointSurvey {
public:
  struct Result {
    uint32_t count = 0;
    // None of these without a point.
    PhVector3f center{0.0f, 0.0f, 0.0f};
    PhVector3f min{0.0f, 0.0f, 0.0f};
    PhVector3f max{0.0f, 0.0f, 0.0f};
    float largest = 0.0f; // the size of the largest
  };

  PhPointSurvey();
  ~PhPointSurvey();

  // Asks about them. Nothing while the last answer is still on its way: false,
  // to be asked again.
  bool ask(const PhGpuPoints &points);
  bool isPending() const;
  // The answer, once.
  std::optional<Result> take();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
