#include "render/PhWaterMesh.hpp"

#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhWaterRipples.hpp"
#include "render/PhWaterStages.hpp"
#include "render/PhWaterWaves.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

// As far apart by the camera as this part of how far off that is.
constexpr float kFine = 0.006f;

// water_mesh.comp.hlsl's.
struct MeshUniform {
  uint32_t corners[2];
  float size[2];
  float along[2][4];
  float tiles[4];
  uint32_t hasWaves;
  uint32_t hasRipples;
  float unused[2];
};
static_assert(sizeof(MeshUniform) == 80);

} // namespace

PhWaterMesh::PhWaterMesh() = default;
PhWaterMesh::~PhWaterMesh() = default;

PhWaterMesh::Along PhWaterMesh::along(float side, uint32_t cells, float at,
                                      float apart) {
  const float half = 0.5f * side;
  at = std::clamp(at, -half, half);
  const float even = side / float(cells);
  apart = std::min(apart, even);
  const double before = half + at, after = half - at;
  // How many it takes to get so far, each `wider` more than the one before.
  const auto takes = [&](double far, double wider) {
    return wider > 1e-7 ? std::log1p(far * wider / apart) / wider : far / apart;
  };
  double least = 0.0, most = 1.0;
  if (takes(before, 0.0) + takes(after, 0.0) > double(cells) * 1.0001)
    for (int i = 0; i < 60; ++i) {
      const double middle = 0.5 * (least + most);
      (takes(before, middle) + takes(after, middle) > cells ? least : most) =
          middle;
    }
  else
    most = 0.0;
  Along result;
  result.at = at;
  result.wider = float(most);
  result.apart = apart;
  result.corner = float(takes(before, most));
  return result;
}

float PhWaterMesh::placeOf(const Along &along, float corner) {
  const float steps = std::abs(corner - along.corner);
  const float grown = along.wider > 1e-5f
                          ? std::expm1(along.wider * steps) / along.wider
                          : steps;
  return along.at +
         (corner < along.corner ? -1.0f : 1.0f) * along.apart * grown;
}

bool PhWaterMesh::make(PhGpuCommandBuffer &commands, const PhVector2f &size,
                       uint32_t cells, const PhVector3f &eye,
                       const PhWaterWaves *waves,
                       const PhWaterRipples *ripples) {
  _isMade = false;
  cells = std::clamp(cells, LeastCells, MostCells);
  if (waves && !waves->slope(0))
    waves = nullptr;
  if (ripples && !ripples->shown())
    ripples = nullptr;
  const PhWaterStages *stages = PhWaterStages::get();
  PhGpuDevice *device = PhWaterStages::device();
  if (!stages || !device)
    return false;
  const uint32_t side = cells + 1;
  if (cells != _cells || !_arguments) {
    release();
    std::vector<uint32_t> indices;
    indices.reserve(size_t{cells} * cells * 6);
    for (uint32_t z = 0; z < cells; ++z)
      for (uint32_t x = 0; x < cells; ++x) {
        const uint32_t at = z * side + x;
        for (const uint32_t corner :
             {at, at + side, at + 1, at + 1, at + side, at + side + 1})
          indices.push_back(corner);
      }
    _vertices = PhWaterStages::newBuffer(
        *device, size_t{side} * side * sizeof(PhMesh3d::Vertex),
        PhGpuBufferType::Vertex);
    _indices = PhWaterStages::newBuffer(*device, indices.size() * 4,
                                        PhGpuBufferType::Index);
    auto arguments =
        PhWaterStages::newBuffer(*device, 32, PhGpuBufferType::Arguments);
    const std::array<uint32_t, 8> draw{uint32_t(indices.size()), 1, 0, 0, 0};
    if (!_vertices || !_indices || !arguments ||
        !_indices->update(
            PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                        indices.size() * 4)) ||
        !arguments->update(PhWaterStages::bytesOf(draw)))
      return false;
    _arguments = std::move(arguments);
    _cells = cells;
  }

  MeshUniform u{};
  u.corners[0] = u.corners[1] = side;
  u.size[0] = size.x();
  u.size[1] = size.y();
  const PhVector2f nearest(
      std::clamp(eye.x(), -0.5f * size.x(), 0.5f * size.x()),
      std::clamp(eye.z(), -0.5f * size.y(), 0.5f * size.y()));
  const float off =
      std::hypot(eye.x() - nearest.x(), eye.y(), eye.z() - nearest.y());
  const float apart = std::max(off * kFine, 0.002f);
  for (int i = 0; i < 2; ++i) {
    const Along way = along(size[i], cells, nearest[i], apart);
    u.along[i][0] = way.at;
    u.along[i][1] = way.corner;
    u.along[i][2] = way.apart;
    u.along[i][3] = way.wider;
  }
  u.hasWaves = waves != nullptr;
  u.hasRipples = ripples != nullptr;
  if (waves)
    std::ranges::copy(waves->sides(), u.tiles);

  // Each view its own, for one that is being drawn to keep what it has.
  PhGpuBuffer *const written[] = {_vertices.get()};
  if (!commands.beginComputePass(std::span<PhGpuBuffer *const>(written)))
    return false;
  commands.bindComputePipeline((*stages)[PhWaterStages::Mesh]);
  PhGpuTexture &none = stages->none();
  commands.bindComputeSampler(0, ripples ? *ripples->shown() : none,
                              stages->ending());
  for (uint32_t i = 0; i < PhWaterWaves::Tiles; ++i) {
    commands.bindComputeSampler(1 + i, waves ? *waves->shape(i) : none,
                                stages->repeating());
    commands.bindComputeSampler(4 + i, waves ? *waves->slope(i) : none,
                                stages->repeating());
  }
  commands.pushComputeUniformData(0, PhWaterStages::bytesOf(u));
  const uint32_t groups = PhWaterStages::groups(side, PhWaterStages::Square);
  commands.dispatch(groups, groups);
  commands.endComputePass();
  _isMade = true;
  return true;
}

PhMesh3dResource::View PhWaterMesh::view() const {
  return _isMade
             ? PhMesh3dResource::View::ofGpu(*_vertices, *_indices, *_arguments)
             : PhMesh3dResource::View();
}

std::vector<PhMesh3d::Vertex> PhWaterMesh::read() const {
  std::vector<PhMesh3d::Vertex> all;
  std::vector<uint8_t> bytes;
  if (!_isMade || !_vertices->read(bytes))
    return all;
  all.resize(bytes.size() / sizeof(PhMesh3d::Vertex));
  std::memcpy(all.data(), bytes.data(), all.size() * sizeof(PhMesh3d::Vertex));
  return all;
}

void PhWaterMesh::release() {
  _vertices.reset();
  _indices.reset();
  _arguments.reset();
  _cells = 0;
  _isMade = false;
}
