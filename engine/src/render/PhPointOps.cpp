#include "render/PhPointOps.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhImage.hpp"
#include "core/PhPointCloud.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <vector>

namespace {

constexpr uint32_t kThreads = 64;
// How many points, or parts, one group of a survey takes together.
constexpr uint32_t kSurveyed = 256;
constexpr uint32_t kPartBytes = 48;

struct Uniform {
  float move[16] = {};
  uint32_t counts[4] = {};
  uint32_t how[4] = {};
  float a[4] = {};
  float b[4] = {};
  float c[4] = {};
  float d[4] = {};
};
static_assert(sizeof(Uniform) == 160);

template <typename T> PhByteArray bytesOf(const T &value) {
  return PhByteArray(reinterpret_cast<const uint8_t *>(&value), sizeof(T));
}

void put(float (&to)[4], const PhVector3f &v, float w = 0.0f) {
  to[0] = v.x(), to[1] = v.y(), to[2] = v.z(), to[3] = w;
}
void put(float (&to)[4], const PhColor &c) {
  to[0] = c.r, to[1] = c.g, to[2] = c.b, to[3] = c.a;
}

// The pipelines, for the whole process. Dropped at device teardown, which this
// outlives.
enum Program {
  Cloud,
  Depth,
  Surface,
  Vertices,
  Transform,
  Noise,
  Filter,
  Color,
  SurveyPoints,
  SurveyParts,
  Programs
};

struct PipelineCache {
  std::mutex mutex;
  std::array<std::unique_ptr<PhGpuComputePipeline>, Programs> pipelines;
  PhGpuServer *teardownServer = nullptr;
};

// What clouds are sent in, kept from one to the next: a live sensor's comes
// many times a second. Held until what reads it is submitted.
struct Staging {
  // More than this is a file's, sent once.
  static constexpr uint32_t kMostKept = 32u << 20;

  std::mutex mutex;
  std::unique_ptr<PhGpuBuffer> buffer;
};

Staging &staging() {
  static Staging kept;
  return kept;
}

PipelineCache &pipelineCache() {
  static PipelineCache cache;
  return cache;
}

PhGpuDevice *gpuDevice() {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  return server ? server->device() : nullptr;
}

PhGpuComputePipeline *pipelineOf(PhGpuDevice &device, Program program) {
  struct Shader {
    const char *path;
    uint32_t reads;
  };
  static constexpr Shader kShaders[Programs] = {
      {"exe://shader/points_cloud.comp.spv", 1},
      {"exe://shader/points_depth.comp.spv", 3},
      {"exe://shader/points_surface.comp.spv", 2},
      {"exe://shader/points_vertices.comp.spv", 1},
      {"exe://shader/points_transform.comp.spv", 1},
      {"exe://shader/points_noise.comp.spv", 1},
      {"exe://shader/points_filter.comp.spv", 1},
      {"exe://shader/points_color.comp.spv", 1},
      {"exe://shader/point_survey.comp.spv", 1},
      {"exe://shader/point_survey_parts.comp.spv", 1}};
  PipelineCache &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  auto &slot = cache.pipelines[program];
  if (slot)
    return slot.get();
  auto &server = PhEngine::instance().getSubsystem<PhGpuServer>();
  if (cache.teardownServer != &server) {
    cache.teardownServer = &server;
    server.addDeviceTeardownHandler([] {
      // One lock after the other: a cloud being sent holds the staging's while
      // it asks for its pipeline.
      {
        Staging &sent = staging();
        std::lock_guard held(sent.mutex);
        sent.buffer.reset();
      }
      PipelineCache &dropped = pipelineCache();
      std::lock_guard held(dropped.mutex);
      dropped.pipelines = {};
      dropped.teardownServer = nullptr;
    });
  }
  auto made = device.newComputePipeline();
  PhGpuComputePipeline::Desc desc;
  desc.path = kShaders[program].path;
  desc.readOnlyStorageBuffers = kShaders[program].reads;
  desc.readWriteStorageBuffers = 1;
  desc.uniformBuffers = 1;
  desc.threadsX = kThreads;
  if (!made->create(desc))
    return nullptr;
  slot = std::move(made);
  return slot.get();
}

// One of the dispatches that write the points.
struct Run {
  std::array<PhGpuBuffer *, 3> read{};
  Uniform uniform;
};

// Points of what `program` makes, `total` in all.
std::shared_ptr<PhGpuPoints> make(Program program, std::span<const Run> runs,
                                  uint32_t total, const PhAABB &bounds,
                                  float largest = 1.0f) {
  PhGpuDevice *device = gpuDevice();
  if (!device || total == 0)
    return nullptr;
  auto buffer = PhGpuPoints::newBuffer(total);
  PhGpuComputePipeline *pipeline = pipelineOf(*device, program);
  if (!buffer || !pipeline)
    return nullptr;
  const auto commands = device->acquireCommandBuffer();
  // Cycled: a draw on its way may still read what the buffer held for others.
  PhGpuBuffer *const written[] = {buffer.get()};
  if (!commands || !commands->beginComputePass(written))
    return nullptr;
  commands->bindComputePipeline(*pipeline);
  // Each writes a part of its own, so they may run at once.
  for (const Run &run : runs) {
    commands->bindComputeStorageBuffers(
        0, std::span(run.read.data(), pipeline->desc().readOnlyStorageBuffers));
    commands->pushComputeUniformData(0, bytesOf(run.uniform));
    commands->dispatch((run.uniform.counts[0] + kThreads - 1) / kThreads);
  }
  commands->endComputePass();
  if (!commands->submit(false))
    return nullptr;
  return std::make_shared<PhGpuPoints>(std::move(buffer), total, bounds,
                                       largest);
}

// One of each of `points`.
std::shared_ptr<PhGpuPoints> makeOf(Program program, const PhGpuPoints &points,
                                    Run run, const PhAABB &bounds,
                                    float sized = 1.0f) {
  run.read[0] = points.buffer().get();
  run.uniform.counts[0] = points.count();
  return make(program, {&run, 1}, points.count(), bounds,
              points.largest() * sized);
}

// What is sent to the GPU every time: written whole, while the last may still
// be read.
bool upload(PhGpuDevice &device, std::unique_ptr<PhGpuBuffer> &buffer,
            const uint8_t *data, size_t size) {
  // A shader reads four bytes at a time.
  const size_t whole = (size + 3) / 4 * 4;
  if (whole > std::numeric_limits<uint32_t>::max())
    return false;
  if (!buffer || buffer->size() < whole) {
    auto made = device.newBuffer();
    made->setType(PhGpuBufferType::Storage);
    made->setUsage(PhGpuBufferUsage::Stream);
    made->setSize(static_cast<uint32_t>(whole));
    if (!made->create())
      return false;
    buffer = std::move(made);
  }
  PhByteArray bytes(whole);
  std::memcpy(bytes.data(), data, size);
  std::memset(bytes.data() + size, 0, whole - size);
  return buffer->update(bytes);
}

PhAABB movedBounds(const PhAABB &box, const PhMatrix4f &matrix) {
  PhAABB moved;
  if (!box.isValid())
    return moved;
  const Eigen::Affine3f by(matrix.toEigen());
  for (int corner = 0; corner < 8; ++corner)
    moved.expand(PhVector3f(Eigen::Vector3f(
        by * Eigen::Vector3f((corner & 1 ? box.max : box.min).x(),
                             (corner & 2 ? box.max : box.min).y(),
                             (corner & 4 ? box.max : box.min).z()))));
  return moved;
}

// What both take up; nothing when they do not meet.
PhAABB commonBounds(const PhAABB &a, const PhVector3f &low,
                    const PhVector3f &high) {
  PhAABB both = a;
  if (!a.isValid())
    return both;
  for (int axis = 0; axis < 3; ++axis) {
    both.min[axis] = std::max(a.min[axis], low[axis]);
    both.max[axis] = std::min(a.max[axis], high[axis]);
    if (!(both.min[axis] <= both.max[axis]))
      return {};
  }
  return both;
}

// Where in the noise a seed is: far from every other, and near enough for a
// float to tell small steps apart.
PhVector3f placeOfSeed(int seed) {
  const auto part = [&](uint32_t factor) {
    return static_cast<float>(static_cast<uint32_t>(seed) * factor >> 24);
  };
  return {part(2654435761u) + 0.31f, part(3266489917u) + 0.67f,
          part(668265263u) + 0.13f};
}

} // namespace

std::shared_ptr<PhGpuPoints> PhGpuPoints::fromCloud(const PhPointCloud &cloud) {
  PhGpuDevice *device = gpuDevice();
  const uint32_t count = std::min(cloud.pointCount(), MostPoints);
  if (!device || count == 0)
    return nullptr;
  std::vector<PhPointCloud::PackedPoint> packed;
  const uint8_t *data = cloud.pointData().data();
  if (!cloud.isPacked()) {
    packed.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
      PhPointCloud::PackedPoint &point = packed[i];
      if (!cloud.readPosition(i, point.position))
        point.position.x() = std::numeric_limits<float>::quiet_NaN();
      PhColor color = PhColor::White;
      cloud.readColor(i, color);
      const float parts[] = {color.r, color.g, color.b, color.a};
      for (int k = 0; k < 4; ++k)
        point.color[k] = static_cast<uint8_t>(
            std::lround(std::clamp(parts[k], 0.0f, 1.0f) * 255.0f));
      cloud.readIntensity(i, point.intensity);
    }
    data = reinterpret_cast<const uint8_t *>(packed.data());
  }
  // The pipeline first: it is what has the staging dropped with the device.
  if (!pipelineOf(*device, Cloud))
    return nullptr;
  Staging &sent = staging();
  std::lock_guard lock(sent.mutex);
  if (!upload(*device, sent.buffer, data,
              size_t(count) * sizeof(PhPointCloud::PackedPoint)))
    return nullptr;
  Run run;
  run.read[0] = sent.buffer.get();
  run.uniform.counts[0] = count;
  auto points = make(Cloud, {&run, 1}, count, cloud.bounds());
  if (sent.buffer->size() > Staging::kMostKept)
    sent.buffer.reset();
  return points;
}

namespace PhPointOps {

Points transform(const PhGpuPoints &points, const PhMatrix4f &matrix,
                 float size) {
  Run run;
  std::memcpy(run.uniform.move, matrix.data(), sizeof(run.uniform.move));
  Eigen::Matrix3f turn, scale;
  const Eigen::Affine3f by(matrix.toEigen());
  by.computeRotationScaling(&turn, &scale);
  const Eigen::Quaternionf q(turn);
  put(run.uniform.a, PhVector3f(q.x(), q.y(), q.z()), q.w());
  run.uniform.b[0] = std::max(size, 0.0f);
  return makeOf(Transform, points, run, movedBounds(points.bounds(), matrix),
                run.uniform.b[0]);
}

Points noise(const PhGpuPoints &points, const PhPointNoise &noise) {
  Run run;
  Uniform &u = run.uniform;
  u.how[0] = static_cast<uint32_t>(noise.target);
  u.how[1] = static_cast<uint32_t>(std::clamp(noise.octaves, 1, 8));
  put(u.a, noise.amount, 1.0f / std::max(noise.scale, 1e-4f));
  put(u.b, placeOfSeed(noise.seed), noise.phase);
  PhAABB bounds = points.bounds();
  if (bounds.isValid() && noise.target != PhPointNoiseTarget::Size)
    for (int axis = 0; axis < 3; ++axis) {
      bounds.min[axis] -= std::abs(noise.amount[axis]);
      bounds.max[axis] += std::abs(noise.amount[axis]);
    }
  return makeOf(Noise, points, run, bounds,
                noise.target == PhPointNoiseTarget::Size
                    ? 1.0f + std::abs(noise.amount.x())
                    : 1.0f);
}

Points filter(const PhGpuPoints &points, const PhPointFilter &filter) {
  Run run;
  Uniform &u = run.uniform;
  u.counts[2] = static_cast<uint32_t>(filter.seed);
  u.how[0] = static_cast<uint32_t>(filter.by);
  u.how[1] = filter.invert ? 1 : 0;
  PhAABB bounds = points.bounds();
  switch (filter.by) {
  case PhPointFilterBy::Box: {
    const PhVector3f half(std::abs(filter.size.x()) * 0.5f,
                          std::abs(filter.size.y()) * 0.5f,
                          std::abs(filter.size.z()) * 0.5f);
    put(u.a, filter.center);
    put(u.b, half);
    if (!filter.invert)
      bounds = commonBounds(bounds, filter.center - half, filter.center + half);
    break;
  }
  case PhPointFilterBy::Sphere: {
    const float radius = std::max(filter.radius, 0.0f);
    put(u.a, filter.center, radius);
    if (!filter.invert) {
      const PhVector3f out(radius, radius, radius);
      bounds = commonBounds(bounds, filter.center - out, filter.center + out);
    }
    break;
  }
  case PhPointFilterBy::Color:
    put(u.a, filter.color);
    u.a[3] = std::max(filter.tolerance, 0.0f);
    break;
  case PhPointFilterBy::Intensity:
    u.b[0] = std::min(filter.range.x(), filter.range.y());
    u.b[1] = std::max(filter.range.x(), filter.range.y());
    break;
  case PhPointFilterBy::Share:
    u.a[3] = filter.share;
    break;
  }
  return makeOf(Filter, points, run, bounds);
}

Points color(const PhGpuPoints &points, const PhPointColoring &coloring) {
  Run run;
  Uniform &u = run.uniform;
  u.how[0] = static_cast<uint32_t>(coloring.by);
  u.how[1] = coloring.multiply ? 1 : 0;
  put(u.a, coloring.color);
  put(u.b, coloring.colorTo);
  put(u.c, coloring.center, std::clamp(coloring.amount, 0.0f, 1.0f));
  u.d[0] = coloring.range.x();
  u.d[1] = coloring.range.y();
  return makeOf(Color, points, run, points.bounds());
}

Points merge(std::span<const Points> points) {
  std::vector<Run> runs;
  PhAABB bounds;
  uint32_t total = 0;
  float largest = 0.0f;
  for (const Points &each : points) {
    if (!each || each->count() == 0 || total == PhGpuPoints::MostPoints)
      continue;
    const uint32_t count =
        std::min(each->count(), PhGpuPoints::MostPoints - total);
    Run run;
    run.read[0] = each->buffer().get();
    const PhMatrix4f still = PhMatrix4f::Identity();
    std::memcpy(run.uniform.move, still.data(), sizeof(run.uniform.move));
    run.uniform.counts[0] = count;
    run.uniform.counts[1] = total;
    run.uniform.a[3] = 1.0f;
    run.uniform.b[0] = 1.0f;
    runs.push_back(run);
    total += count;
    largest = std::max(largest, each->largest());
    if (each->bounds().isValid()) {
      bounds.expand(each->bounds().min);
      bounds.expand(each->bounds().max);
    }
  }
  return make(Transform, runs, total, bounds, largest);
}

Points fromMesh(const MeshSource &source) {
  if (!source.vertices || source.available == 0)
    return nullptr;
  Run run;
  run.read = {source.vertices, source.triangles, nullptr};
  uint32_t count = std::min(source.count, PhGpuPoints::MostPoints);
  if (!source.triangles)
    count = std::min(count, source.available);
  run.uniform.counts[0] = count;
  run.uniform.counts[2] = source.seed;
  run.uniform.counts[3] = source.available;
  run.uniform.how[0] = source.vertexLayout == PhMeshVertexLayout::Packed;
  return make(source.triangles ? Surface : Vertices, {&run, 1}, count,
              source.bounds);
}

} // namespace PhPointOps

struct PhDepthToPoints::Impl {
  std::unique_ptr<PhGpuBuffer> depth;
  std::unique_ptr<PhGpuBuffer> color;
  std::unique_ptr<PhGpuBuffer> rays;

  // What the rays are of.
  struct Grid {
    PhCameraIntrinsics intrinsics;
    int width = 0;
    int height = 0;
    int stride = 0;
    bool scene = false;
    bool operator==(const Grid &) const = default;
  };
  std::optional<Grid> grid;
  // The farthest any goes to either side at a depth of 1.
  PhVector2f reach{0.0f, 0.0f};

  bool uploadRays(PhGpuDevice &device, const Grid &wanted, uint32_t columns,
                  uint32_t rows) {
    if (grid == wanted)
      return true;
    grid.reset();
    reach = PhVector2f(0.0f, 0.0f);
    const PhCameraIntrinsics &lens = wanted.intrinsics;
    // As PhDepthOps::depthToPointCloud: pixel centres at whole coordinates,
    // carried into the intrinsics' grid when the image is of another size.
    const float sx = static_cast<float>(lens.width) / wanted.width;
    const float sy = static_cast<float>(lens.height) / wanted.height;
    const bool bent = lens.hasDistortion();
    std::vector<float> table;
    table.reserve(size_t(columns) * rows * 2);
    for (uint32_t row = 0; row < rows; ++row)
      for (uint32_t column = 0; column < columns; ++column) {
        PhVector2f ray(
            ((column * wanted.stride + 0.5f) * sx - 0.5f - lens.cx) / lens.fx,
            ((row * wanted.stride + 0.5f) * sy - 0.5f - lens.cy) / lens.fy);
        if (bent)
          ray = lens.undistort(ray);
        reach.x() = std::max(reach.x(), std::abs(ray.x()));
        reach.y() = std::max(reach.y(), std::abs(ray.y()));
        table.push_back(ray.x());
        table.push_back(wanted.scene ? -ray.y() : ray.y());
      }
    if (!upload(device, rays, reinterpret_cast<const uint8_t *>(table.data()),
                table.size() * sizeof(float)))
      return false;
    grid = wanted;
    return true;
  }
};

PhDepthToPoints::PhDepthToPoints() : _impl(std::make_unique<Impl>()) {}
PhDepthToPoints::~PhDepthToPoints() = default;

std::shared_ptr<PhGpuPoints>
PhDepthToPoints::make(const PhDepthFrame &frame,
                      const PhDepthOps::PointCloudParams &params) {
  PhGpuDevice *device = gpuDevice();
  const PhImage *depth = frame.depth.get();
  if (!device || !depth || !depth->isValid() ||
      depth->format() != PhPixelFormat::R32F || !frame.intrinsics.isValid())
    return nullptr;
  Impl &d = *_impl;
  const int stride = std::max(params.stride, 1);
  const auto across = [&](int size) {
    return static_cast<uint32_t>((size + stride - 1) / stride);
  };
  const uint32_t columns = across(depth->width());
  const uint32_t rows = across(depth->height());
  const uint64_t total = uint64_t(columns) * rows;
  if (total > PhGpuPoints::MostPoints ||
      !d.uploadRays(*device,
                    {frame.intrinsics, depth->width(), depth->height(), stride,
                     params.axes == PhSensorAxes::Scene},
                    columns, rows) ||
      !upload(*device, d.depth, depth->data(),
              size_t(depth->width()) * depth->height() * sizeof(float)))
    return nullptr;

  Run run;
  Uniform &u = run.uniform;
  u.counts[0] = static_cast<uint32_t>(total);
  u.counts[3] = columns;
  u.how[0] = static_cast<uint32_t>(stride);
  u.how[1] = static_cast<uint32_t>(depth->width());
  if (const PhImage *color = frame.color.get();
      PhDepthOps::colorsDepth(color, *depth) &&
      upload(*device, d.color, color->data(),
             size_t(color->width()) * color->height() *
                 color->bytesPerPixel())) {
    u.how[2] = static_cast<uint32_t>(color->bytesPerPixel());
    switch (color->format()) {
    case PhPixelFormat::R8:
      break;
    case PhPixelFormat::BGR8:
    case PhPixelFormat::BGRA8:
      u.how[3] = 2 | 1 << 2 | 0 << 4;
      break;
    default: // RGB8, RGBA8
      u.how[3] = 0 | 1 << 2 | 2 << 4;
      break;
    }
  }
  const float nearest =
      std::max(params.minDepth > 0.0f ? params.minDepth : frame.minRange, 0.0f);
  float farthest = params.maxDepth > 0.0f ? params.maxDepth : frame.maxRange;
  if (!(farthest > 0.0f))
    farthest = std::numeric_limits<float>::max();
  u.a[0] = nearest;
  u.a[1] = farthest;
  run.read = {d.depth.get(), u.how[2] ? d.color.get() : d.depth.get(),
              d.rays.get()};

  // The farthest reading there is: a range is often not given, or far beyond
  // what is seen.
  const auto *values = reinterpret_cast<const float *>(depth->data());
  float seen = 0.0f;
  for (size_t i = 0, end = size_t(depth->width()) * depth->height(); i < end;
       ++i)
    if (values[i] > seen && values[i] <= farthest)
      seen = values[i];
  PhAABB bounds;
  if (seen > 0.0f) {
    const PhVector3f out(d.reach.x() * seen, d.reach.y() * seen, seen);
    bounds.expand(PhVector3f(-out.x(), -out.y(), std::min(nearest, seen)));
    bounds.expand(out);
  }
  return ::make(Depth, {&run, 1}, u.counts[0], bounds);
}

struct PhPointSurvey::Impl {
  std::unique_ptr<PhGpuBuffer> parts[2];
  PhGpuBuffer *asked = nullptr;
};

PhPointSurvey::PhPointSurvey() : _impl(std::make_unique<Impl>()) {}
PhPointSurvey::~PhPointSurvey() = default;

bool PhPointSurvey::isPending() const { return _impl->asked != nullptr; }

bool PhPointSurvey::ask(const PhGpuPoints &points) {
  Impl &d = *_impl;
  PhGpuDevice *device = gpuDevice();
  if (d.asked || !device || points.count() == 0)
    return false;
  const auto groupsOf = [](uint32_t count) {
    return (count + kSurveyed - 1) / kSurveyed;
  };
  const uint32_t first = groupsOf(points.count());
  const uint32_t sizes[] = {first, groupsOf(first)};
  for (int i = 0; i < 2; ++i) {
    if (d.parts[i] && d.parts[i]->size() >= sizes[i] * kPartBytes)
      continue;
    auto made = device->newBuffer();
    made->setType(PhGpuBufferType::Storage);
    made->setSize(sizes[i] * kPartBytes);
    if (!made->create())
      return false;
    d.parts[i] = std::move(made);
  }
  const auto commands = device->acquireCommandBuffer();
  if (!commands)
    return false;
  PhGpuBuffer *from = points.buffer().get();
  uint32_t count = points.count();
  int to = 0;
  for (bool parts = false; !parts || count > 1; parts = true, to ^= 1) {
    PhGpuComputePipeline *pipeline =
        pipelineOf(*device, parts ? SurveyParts : SurveyPoints);
    // A pass each: one goes on from what the last one made.
    PhGpuBuffer *const written[] = {d.parts[to].get()};
    if (!pipeline || !commands->beginComputePass(written, true))
      return false;
    PhGpuBuffer *const read[] = {from};
    const uint32_t counts[4] = {count, 0, 0, 0};
    commands->bindComputePipeline(*pipeline);
    commands->bindComputeStorageBuffers(0, read);
    commands->pushComputeUniformData(0, bytesOf(counts));
    count = groupsOf(count);
    commands->dispatch(count);
    commands->endComputePass();
    from = d.parts[to].get();
  }
  if (!commands->submit(false) || !from->startRead(kPartBytes))
    return false;
  d.asked = from;
  return true;
}

std::optional<PhPointSurvey::Result> PhPointSurvey::take() {
  Impl &d = *_impl;
  std::vector<uint8_t> bytes;
  if (!d.asked || !d.asked->takeRead(bytes))
    return std::nullopt;
  d.asked = nullptr;
  struct Part {
    float sum[3];
    uint32_t count;
    float low[4];
    float high[4];
  } part;
  static_assert(sizeof(Part) == kPartBytes);
  Result result;
  // Nothing was read: the device is gone.
  if (bytes.size() < sizeof(Part))
    return result;
  std::memcpy(&part, bytes.data(), sizeof(part));
  result.count = part.count;
  if (part.count > 0) {
    const float each = 1.0f / static_cast<float>(part.count);
    result.center =
        PhVector3f(part.sum[0] * each, part.sum[1] * each, part.sum[2] * each);
    result.min = PhVector3f(part.low[0], part.low[1], part.low[2]);
    result.max = PhVector3f(part.high[0], part.high[1], part.high[2]);
    result.largest = part.high[3];
  }
  return result;
}

PH_REGISTRATION {
  PhEnum<PhPointNoiseTarget>("PointNoiseTarget")
      .module("Render")
      .value("Position", PhPointNoiseTarget::Position)
      .value("Swirl", PhPointNoiseTarget::Swirl)
      .value("Size", PhPointNoiseTarget::Size);
  PhEnum<PhPointFilterBy>("PointFilterBy")
      .module("Render")
      .value("Box", PhPointFilterBy::Box)
      .value("Sphere", PhPointFilterBy::Sphere)
      .value("Color", PhPointFilterBy::Color)
      .value("Intensity", PhPointFilterBy::Intensity)
      .value("Share", PhPointFilterBy::Share);
  PhEnum<PhPointColorBy>("PointColorBy")
      .module("Render")
      .value("Constant", PhPointColorBy::Constant)
      .value("X", PhPointColorBy::X)
      .value("Y", PhPointColorBy::Y)
      .value("Z", PhPointColorBy::Z)
      .value("Distance", PhPointColorBy::Distance)
      .value("Speed", PhPointColorBy::Speed)
      .value("Intensity", PhPointColorBy::Intensity);
}
