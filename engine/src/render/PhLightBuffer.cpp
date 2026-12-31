#include "render/PhLightBuffer.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace {

constexpr uint32_t kMaskBytes = sizeof(PhLightMask);
constexpr uint32_t kGridBytes = 3 * PhLightGrid::Parts * kMaskBytes;
constexpr uint32_t kBytes =
    PhFrameLighting::MaxLights * sizeof(PhPackedLight) + kGridBytes;

// The buffer bound where there are no lights. It outlives the server, whose
// device it belongs to.
struct Shared {
  std::unique_ptr<PhGpuBuffer> none;
  PhGpuServer *teardownServer = nullptr;
};

Shared &shared() {
  static Shared shared;
  return shared;
}

std::unique_ptr<PhGpuBuffer> newBuffer(PhGpuDevice &device, uint32_t size) {
  auto buffer = device.newBuffer();
  buffer->setType(PhGpuBufferType::Storage);
  buffer->setUsage(PhGpuBufferUsage::Stream);
  buffer->setSize(size);
  return buffer->create() ? std::move(buffer) : nullptr;
}

PhGpuServer *serverOfDevice() {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  return server && server->device() ? server : nullptr;
}

} // namespace

PhLightReach phLightReach(const PhLightRenderData &light) {
  if (light.kind == PhLightKind::Directional)
    return {};
  // As far as phAllRoundReach in lighting.hlsli.
  const float range = std::max(light.range, 1e-4f) + phLightRim(light);
  if (light.kind != PhLightKind::Spot || light.cosOuter <= 0.0f)
    return {light.position, range};
  // The smallest ball round a cone.
  const PhVector3f way = light.direction.normalized();
  const float cosine = std::min(light.cosOuter, 1.0f);
  if (cosine > std::sqrt(0.5f)) {
    const float radius = range / (2.0f * cosine);
    return {light.position + way * radius, radius};
  }
  return {light.position + way * (range * cosine),
          range * std::sqrt(1.0f - cosine * cosine)};
}

PhPackedLight phPackLight(const PhLightRenderData &light) {
  PhPackedLight out{};
  const auto put = [](float (&to)[4], const PhVector3f &xyz, float w) {
    to[0] = xyz.x();
    to[1] = xyz.y();
    to[2] = xyz.z();
    to[3] = w;
  };
  put(out.positionRange, light.position, light.range);
  put(out.directionKind, light.direction, static_cast<float>(light.kind));
  put(out.colorIntensity,
      PhVector3f(light.color.r, light.color.g, light.color.b), light.intensity);
  out.spot[0] = light.cosOuter;
  out.spot[1] = light.cosInner;
  out.spot[2] = static_cast<float>(light.cookieLayout);
  if (light.kind == PhLightKind::Point || light.kind == PhLightKind::Spot)
    out.spot[2] = light.isInUnits ? 1.0f : 0.0f;
  out.spot[3] = std::max(light.size, 0.0f);
  std::memcpy(out.frustum, light.frustum.data(), sizeof(out.frustum));

  if (phIsAreaLight(light.kind)) {
    // What each point of it sends: from afar they add up to the intensity.
    out.colorIntensity[3] /= std::max(phLightArea(light), 1e-8f);
    out.spot[0] = light.twoSided ? 1.0f : 0.0f;
    out.spot[1] = phLightRim(light);
    std::copy_n(light.halfAcross.data(), 3, out.frustum);
    std::copy_n(light.halfUp.data(), 3, out.frustum + 4);
  }
  if (light.hasCookie)
    put(out.cookieTile, light.cookieTile, light.cookieLinear ? 2.0f : 1.0f);
  if (light.lensBend.bends) {
    std::memcpy(out.bendFrame, light.lensBend.frame, sizeof(out.bendFrame));
    std::memcpy(out.bendPixel, light.lensBend.pixel, sizeof(out.bendPixel));
    std::memcpy(out.bendRadial, light.lensBend.coeffs, sizeof(out.bendRadial));
    std::memcpy(out.bendRational, light.lensBend.coeffs + 4,
                sizeof(out.bendRational));
  }
  if (light.kind == PhLightKind::Decal) {
    // In place of a shadow and a lens (phOfDecal in decal.hlsli).
    const PhDecalRenderData &decal = light.decal;
    const float values[16] = {decal.normalTile.x(),  decal.normalTile.y(),
                              decal.normalTile.z(),  decal.normalScale,
                              decal.surfaceTile.x(), decal.surfaceTile.y(),
                              decal.surfaceTile.z(), decal.fade,
                              decal.colorWeight,     decal.surfaceWeight,
                              decal.roughness,       decal.metalness,
                              decal.emission.r,      decal.emission.g,
                              decal.emission.b,      decal.cosLimit};
    static_assert(sizeof(values) == sizeof(out.shadowViewProjection));
    std::memcpy(out.shadowViewProjection, values, sizeof(values));
  } else if (light.castsShadows) {
    std::memcpy(out.shadowViewProjection, light.shadowViewProjection.data(),
                sizeof(out.shadowViewProjection));
    put(out.shadowTile, light.shadowTile, 1.0f);
    if (const PhShadowCascades &all = light.cascades; all.count > 0) {
      // Such a light has no cone, and no frustum.
      static_assert(sizeof(out.frustum) ==
                    PhShadowCascades::Most * 4 * sizeof(float));
      out.spot[0] = static_cast<float>(all.count);
      for (int k = 0; k < PhShadowCascades::Most; ++k)
        std::copy_n(all.parts[static_cast<size_t>(k)].data(), 3,
                    out.frustum + k * 4);
    }
    if (const PhSmokeTile &smoke = light.smoke; smoke.across > 0) {
      put(out.smokeTile, smoke.place, static_cast<float>(smoke.across));
      out.smokeReach[0] = smoke.reach.x();
      out.smokeReach[1] =
          1.0f / std::max(smoke.reach.y() - smoke.reach.x(), 1e-4f);
      out.smokeReach[2] = smoke.inset;
    }
    if (const PhSmokeTile &all = light.particles; all.across > 0)
      put(out.particleTile, all.place, static_cast<float>(all.across));
  }
  return out;
}

PhLightGrid::PhLightGrid(std::span<const PhLightRenderData> lights,
                         const PhMatrix4f &viewProjection)
    : _masks(3 * Parts) {
  lights = lights.first(std::min(lights.size(), PhFrameLighting::MaxLights));
  const Eigen::Matrix4f &matrix = viewProjection.toEigen();
  const Eigen::Vector4f rows[3] = {matrix.row(0), matrix.row(1), matrix.row(3)};
  for (int row = 0; row < 3; ++row)
    std::copy_n(rows[row].data(), 4, _view.rows[row]);
  _view.isThere = true;

  struct Seen {
    Eigen::Vector4f middle;
    float radius;
    float nearest, furthest; // along the view
  };
  std::vector<Seen> seen(lights.size());
  float nearest = std::numeric_limits<float>::max();
  float furthest = 0.0f;
  const float along = rows[2].head<3>().norm();
  for (size_t i = 0; i < lights.size(); ++i) {
    const PhLightReach reach = phLightReach(lights[i]);
    const PhVector3f &middle = reach.middle;
    Seen &one = seen[i];
    one = {{middle.x(), middle.y(), middle.z(), 1.0f}, reach.radius, 0, 0};
    if (reach.radius < 0.0f)
      continue;
    const float at = rows[2].dot(one.middle);
    one.nearest = at - reach.radius * along;
    one.furthest = at + reach.radius * along;
    nearest = std::min(nearest, one.nearest);
    furthest = std::max(furthest, one.furthest);
  }
  // Each depth is as many times as far as the one before. The first has all
  // that is nearer too, and the last all that is further.
  furthest = std::max(furthest, 1e-6f);
  nearest = std::clamp(nearest, furthest * 1e-3f, furthest);
  if (furthest > nearest * 1.0001f) {
    _view.depthScale = float(Parts) / std::log2(furthest / nearest);
    _view.depthOffset = -std::log2(nearest) * _view.depthScale;
  }
  // A little more than it takes, for the shader's sums are not quite these.
  constexpr float kSpare = 0.02f;
  const auto depthOf = [&](float metres, float spare) {
    const float depth = std::log2(std::max(metres, 1e-20f)) * _view.depthScale +
                        _view.depthOffset + spare;
    return int(std::clamp(std::floor(depth), 0.0f, float(Parts - 1)));
  };

  for (size_t i = 0; i < lights.size(); ++i) {
    const Seen &one = seen[i];
    const uint32_t bit = 1u << (i % 32);
    const auto mark = [&](uint32_t kind, uint32_t part) {
      _masks[kind * Parts + part][i / 32] |= bit;
    };
    if (one.radius >= 0.0f && one.furthest <= 0.0f)
      continue; // behind the eye
    for (uint32_t kind = 0; kind < 2; ++kind)
      for (uint32_t part = 0; part < Parts; ++part) {
        // Between two planes through the eye.
        const auto beyond = [&](float edge) {
          const Eigen::Vector4f plane = rows[kind] - edge * rows[2];
          return plane.dot(one.middle) /
                 std::max(plane.head<3>().norm(), 1e-20f);
        };
        const float width = 2.0f / float(Parts);
        const float from = -1.0f + float(part) * width;
        if (one.radius >= 0.0f &&
            (beyond(from - kSpare * width) < -one.radius ||
             beyond(from + (1.0f + kSpare) * width) > one.radius))
          continue;
        mark(kind, part);
      }
    const bool isAll = one.radius < 0.0f;
    const int last = isAll ? int(Parts) - 1 : depthOf(one.furthest, kSpare);
    for (int part = isAll ? 0 : depthOf(one.nearest, -kSpare); part <= last;
         ++part)
      mark(2, uint32_t(part));
  }
}

PhLightMask PhLightGrid::at(const PhVector3f &place) const {
  PhLightMask all;
  all.fill(0xffffffffu);
  if (!_view.isThere)
    return all;
  float seen[3];
  for (int row = 0; row < 3; ++row)
    seen[row] = _view.rows[row][0] * place.x() +
                _view.rows[row][1] * place.y() +
                _view.rows[row][2] * place.z() + _view.rows[row][3];
  if (seen[2] <= 0.0f || std::abs(seen[0]) >= seen[2] ||
      std::abs(seen[1]) >= seen[2])
    return all;
  const float parts[3] = {(seen[0] / seen[2] * 0.5f + 0.5f) * float(Parts),
                          (seen[1] / seen[2] * 0.5f + 0.5f) * float(Parts),
                          std::log2(seen[2]) * _view.depthScale +
                              _view.depthOffset};
  for (uint32_t kind = 0; kind < 3; ++kind) {
    const auto part =
        uint32_t(std::clamp(std::floor(parts[kind]), 0.0f, float(Parts - 1)));
    for (size_t word = 0; word < all.size(); ++word)
      all[word] &= _masks[kind * Parts + part][word];
  }
  return all;
}

PhLightBuffer::PhLightBuffer() = default;
PhLightBuffer::~PhLightBuffer() = default;

bool PhLightBuffer::fill(PhFrameLighting &lighting,
                         const PhMatrix4f *viewProjection) {
  lighting.lightBuffer = nullptr;
  lighting.grid = {};
  if (lighting.lights.empty())
    return true;
  auto *server = serverOfDevice();
  if (!server)
    return false;
  if (!_buffer || !_buffer->isValid())
    _buffer = newBuffer(*server->device(), kBytes);
  if (!_buffer)
    return false;

  const size_t count =
      std::min(lighting.lights.size(), PhFrameLighting::MaxLights);
  PhLightGrid grid;
  if (viewProjection && viewProjection->toEigen().allFinite())
    grid = PhLightGrid(lighting.lights, *viewProjection);
  const size_t lights = count * sizeof(PhPackedLight);
  PhByteArray bytes(lights + grid.masks().size_bytes());
  for (size_t i = 0; i < count; ++i) {
    const PhPackedLight light = phPackLight(lighting.lights[i]);
    std::memcpy(bytes.data() + i * sizeof(light), &light, sizeof(light));
  }
  if (!grid.masks().empty())
    std::memcpy(bytes.data() + lights, grid.masks().data(),
                grid.masks().size_bytes());
  if (!_buffer->update(bytes))
    return false;
  lighting.lightBuffer = _buffer.get();
  lighting.grid = grid.view();
  return true;
}

PhGpuBuffer *PhLightBuffer::none() {
  auto *server = serverOfDevice();
  if (!server)
    return nullptr;
  Shared &made = shared();
  if (made.teardownServer != server) {
    made.teardownServer = server;
    server->addDeviceTeardownHandler([] {
      shared().none.reset();
      shared().teardownServer = nullptr;
    });
  }
  if (!made.none) {
    made.none = newBuffer(*server->device(), kMaskBytes);
    const PhLightMask nothing{};
    if (made.none)
      made.none->update(PhByteArray(
          reinterpret_cast<const uint8_t *>(nothing.data()), sizeof(nothing)));
  }
  return made.none.get();
}
