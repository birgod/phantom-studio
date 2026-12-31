// How long the GPU takes over what a show draws every frame. Not a test: run
// it by hand before and after a change, with nothing else on the GPU. An
// argument keeps only the cases whose name contains it.
#include "PhEngine.hpp"
#include "core/PhPointCloud.hpp"
#include "core/PhPrimitiveMesh3d.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhAmbientOcclusion.hpp"
#include "render/PhDepthOfField.hpp"
#include "render/PhFog.hpp"
#include "render/PhLightBuffer.hpp"
#include "render/PhLighting3d.hpp"
#include "render/PhMeshDepth.hpp"
#include "render/PhMotionBlur.hpp"
#include "render/PhMotionPicture.hpp"
#include "render/PhParticleSystem.hpp"
#include "render/PhPointOps.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhSceneDepth.hpp"
#include "resource/3d/PhMesh3dResource.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <format>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <Eigen/Geometry>

namespace {

std::string filter;
constexpr uint32_t kWidth = 1920;
constexpr uint32_t kHeight = 1080;

bool wanted(const std::string &name) {
  return filter.empty() || name.find(filter) != std::string::npos;
}

// `work` ends with the GPU idle; the times are of one `part` of it.
void bench(const std::string &name, int runs, int parts,
           const std::function<void()> &work) {
  std::vector<double> times;
  for (int i = 0; i <= runs; ++i) {
    const auto start = std::chrono::steady_clock::now();
    work();
    const std::chrono::duration<double, std::milli> took =
        std::chrono::steady_clock::now() - start;
    if (i > 0) // the first warms up
      times.push_back(took.count() / parts);
  }
  std::ranges::sort(times);
  std::printf("%-44s %8.3f ms  (median %8.3f)\n", name.c_str(), times.front(),
              times[times.size() / 2]);
}

std::unique_ptr<PhGpuTexture> target(PhGpuDevice &device,
                                     PhGpuTextureFormat format,
                                     PhGpuTextureUsage usage) {
  auto texture = device.newTexture();
  texture->setFormat(format);
  texture->setSize(kWidth, kHeight);
  texture->setUsage(usage);
  return texture->create() ? std::move(texture) : nullptr;
}

void benchParticles(PhGpuDevice &device, int count, bool swirling,
                    float trail = 0.0f, int colliders = 0, int forces = 0,
                    bool ribbon = false) {
  const std::string name =
      std::format("particles {}k{}{}{}{}{}", count / 1000,
                  swirling ? " swirling" : "", trail > 0.0f ? " trailing" : "",
                  colliders > 0 ? std::format(" hitting {}", colliders) : "",
                  forces > 0 ? std::format(" pulled by {}", forces) : "",
                  ribbon ? " in a ribbon" : "");
  if (!wanted(name))
    return;
  PhParticleSettings s;
  s.maxParticles = count + count / 10;
  s.lifetime = PhVector2f(10.0f, 10.0f);
  s.rate = float(count) / 10.0f;
  s.shape = PhParticleShape::Box;
  s.shapeSize = PhVector3f(8.0f, 4.0f, 4.0f);
  s.speed = PhVector2f(0.0f, 0.1f);
  s.size = PhVector2f(0.005f, 0.01f);
  s.drag = 0.5f;
  s.turbulence = swirling ? 1.0f : 0.0f;
  s.blend = PhParticleBlend::Alpha;
  s.trail = trail;
  if (ribbon)
    s.facing = PhParticleFacing::Ribbon;
  if (colliders > 0) {
    s.collision = PhParticleCollision::Bounce;
    s.gravity = PhVector3f(0.0f, -1.0f, 0.0f);
  }
  PhParticleSystem system;
  system.setSettings(std::make_shared<const PhParticleSettings>(s));
  PhParticleSystem::Emitter emitter;
  // Balls among them, over a floor they come to lie on.
  for (int i = 0; i < colliders; ++i) {
    PhParticleSystem::Collider collider;
    collider.id = uint64_t(i);
    collider.matrix(1, 3) = -2.0f;
    if (i > 0) {
      collider.shape = PhParticleSystem::Collider::Shape::Capsule;
      collider.size = PhVector3f(0.3f, 0.1f, 0.0f);
      collider.matrix(0, 3) = float(i % 8) - 3.5f;
      collider.matrix(1, 3) = float(i / 8) - 1.5f;
    }
    emitter.colliders.push_back(collider);
  }
  // One of each kind after another, side by side.
  for (int i = 0; i < forces; ++i) {
    PhParticleSystem::Force force;
    force.id = uint64_t(i);
    force.force.kind = static_cast<PhParticleForceKind>(i % 4);
    force.force.strength = 0.1f;
    force.halfSize = PhVector3f(2.0f, 2.0f, 2.0f);
    force.matrix(0, 3) = float(i % 8) - 3.5f;
    emitter.forces.push_back(force);
  }
  double now = 11.0;
  const auto settle = [&] {
    system.moveTo(now, emitter);
    do
      system.prepare();
    while (system.isBehind());
    device.acquireCommandBuffer()->submit(true);
  };
  settle();
  constexpr int kSteps = 4;
  bench(name + ", a step", 20, kSteps, [&] {
    now += kSteps * PhParticleSystem::Step;
    settle();
  });

  auto color = target(device, PhPostProcessChain::HdrFormat,
                      PhGpuTextureUsage::ColorTarget);
  auto depth = target(device, PhGpuTextureFormat::D32F,
                      PhGpuTextureUsage::DepthStencilTarget);
  if (!color || !depth)
    return;
  PhParticleSystem::View view;
  // Six metres off, looking along +Z with 60 degrees from top to bottom.
  Eigen::Matrix4f projection = Eigen::Matrix4f::Zero();
  const float f = 1.7320508f;
  projection(0, 0) = f * float(kHeight) / float(kWidth);
  projection(1, 1) = f;
  projection(2, 2) = 100.0f / 99.9f;
  projection(2, 3) = -10.0f / 99.9f;
  projection(3, 2) = 1.0f;
  Eigen::Matrix4f eye = Eigen::Matrix4f::Identity();
  eye(2, 3) = 6.0f;
  view.viewProjection.toEigen() = projection * eye;
  view.cameraPosition = PhVector3f(0.0f, 0.0f, -6.0f);
  view.viewportHeight = float(kHeight);
  float turned = 0.0f;
  bench(name + ", sorted", 20, 1, [&] {
    // From somewhere else each time: an order it has is not worked out again.
    view.cameraPosition.x() = turned += 0.01f;
    auto commands = device.acquireCommandBuffer();
    system.sort(*commands, view);
    commands->submit(true);
  });
  bench(name + ", placed", 20, 1, [&] {
    auto commands = device.acquireCommandBuffer();
    // Elsewhere each time, for the same reason.
    PhParticleSystem::Placing placing;
    placing.model(0, 3) = turned += 0.01f;
    system.place(placing, commands.get());
    commands->submit(true);
  });
  bench(name + ", drawn", 20, 1, [&] {
    auto commands = device.acquireCommandBuffer();
    PhGpuColorTargetInfo colorInfo;
    colorInfo.texture = color.get();
    colorInfo.clearColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
    PhGpuDepthStencilTargetInfo depthInfo;
    depthInfo.texture = depth.get();
    commands->beginRenderPass(&colorInfo, 1, &depthInfo);
    system.draw(*commands, view, {});
    commands->endRenderPass();
    commands->submit(true);
  });
}

// What a graph does to points that stay on the GPU, one node at a time.
void benchPoints(PhGpuDevice &device, int count) {
  const std::string name = std::format("points {}k", count / 1000);
  if (!wanted(name))
    return;
  std::vector<PhPointCloud::Point> scattered(static_cast<size_t>(count));
  for (int i = 0; i < count; ++i)
    scattered[size_t(i)].position = PhVector3f(
        float(i % 101) * 0.02f, float(i % 97) * 0.02f, float(i % 89) * 0.02f);
  PhPointCloud cloud;
  cloud.setPoints(scattered);
  const auto points = PhGpuPoints::fromCloud(cloud);
  if (!points)
    return;
  const auto each = [&](const char *what,
                        const std::function<PhPointOps::Points()> &make) {
    bench(name + ", " + what, 20, 1, [&] {
      const auto made = make();
      device.acquireCommandBuffer()->submit(true);
    });
  };
  each("sent", [&] { return PhGpuPoints::fromCloud(cloud); });
  each("moved",
       [&] { return PhPointOps::transform(*points, PhMatrix4f::Identity()); });
  PhPointNoise noise;
  each("by noise", [&] { return PhPointOps::noise(*points, noise); });
  noise.target = PhPointNoiseTarget::Swirl;
  each("swirled", [&] { return PhPointOps::noise(*points, noise); });
  each("filtered", [&] { return PhPointOps::filter(*points, {}); });
  each("coloured", [&] { return PhPointOps::color(*points, {}); });
  PhPointSurvey survey;
  bench(name + ", surveyed", 20, 1, [&] {
    survey.ask(*points);
    device.acquireCommandBuffer()->submit(true);
    survey.take();
  });
}

// Those near one another, `near` of them round each on average.
void benchNear(PhGpuDevice &device, int count, int near) {
  const std::string name = std::format("near {}k by {}", count / 1000, near);
  if (!wanted(name))
    return;
  constexpr float kDistance = 0.1f;
  const float side = std::cbrt(float(count) * 4.18879f * kDistance * kDistance *
                               kDistance / float(near));
  PhParticleSettings s;
  s.rate = 0.0f;
  s.burst = s.maxParticles = count;
  s.lifetime = PhVector2f(1000.0f, 1000.0f);
  s.shape = PhParticleShape::Box;
  s.shapeSize = PhVector3f(side, side, side);
  s.speed = PhVector2f(0.0f, 0.0f);
  s.neighborDistance = s.linkDistance = kDistance;
  // Next to nothing, so that they stay as they are spread.
  s.repulsion = 1e-6f;
  PhParticleSystem system;
  system.setSettings(std::make_shared<const PhParticleSettings>(s));
  const PhParticleSystem::Emitter emitter;
  double now = 0.1;
  const auto settle = [&] {
    system.moveTo(now, emitter);
    do
      system.prepare();
    while (system.isBehind());
    device.acquireCommandBuffer()->submit(true);
  };
  settle();
  constexpr int kSteps = 4;
  bench(name + ", a step", 20, kSteps, [&] {
    now += kSteps * PhParticleSystem::Step;
    settle();
  });
  now += 0.1 * PhParticleSystem::Step;
  bench(name + ", linked", 20, 1, [&] {
    // Another moment within the step, or there is nothing to do.
    system.moveTo(now += 1e-6, emitter);
    system.link();
    device.acquireCommandBuffer()->submit(true);
  });
}

void benchFog(PhGpuDevice &device, int lamps) {
  const std::string name =
      lamps > 0 ? std::format("fog with shafts of {}", lamps) : "fog";
  if (!wanted(name))
    return;
  const auto sampled = PhGpuTextureUsage::ColorTarget;
  auto color = target(device, PhPostProcessChain::HdrFormat, sampled);
  auto far = target(device, PhGpuTextureFormat::R32F,
                    sampled | PhGpuTextureUsage::Sampler);
  auto depth = target(device, PhGpuTextureFormat::D32F,
                      PhGpuTextureUsage::DepthStencilTarget);
  if (!color || !far || !depth)
    return;
  PhFogSettings fog;
  fog.shafts = lamps > 0 ? 1.0f : 0.0f;
  std::vector<PhLightRenderData> lights;
  PhFrameLighting lighting;
  // Every lamp shines on all of the view, by a depth map nothing stands in.
  lighting.shadowAtlas = far.get();
  lighting.shadowSampler = PhSceneDepth::sampler();
  for (int i = 0; i < lamps; ++i) {
    PhLightRenderData lamp;
    lamp.kind = PhLightKind::Directional;
    lamp.castsShadows = true;
    lights.push_back(lamp);
  }
  lighting.lights = lights;
  PhLightBuffer lightBuffer;
  lightBuffer.fill(lighting);
  PhFogRenderer renderer;
  PhFogRenderer::View view;
  Eigen::Matrix4f projection = Eigen::Matrix4f::Zero();
  const float f = 1.7320508f;
  projection(0, 0) = f * float(kHeight) / float(kWidth);
  projection(1, 1) = f;
  projection(2, 2) = 100.0f / 99.9f;
  projection(2, 3) = -10.0f / 99.9f;
  projection(3, 2) = 1.0f;
  view.viewProjection.toEigen() = projection;
  view.width = int(kWidth);
  view.height = int(kHeight);
  view.sceneDepth = far.get();
  view.lighting = &lighting;
  bench(name, 30, 1, [&] {
    auto commands = device.acquireCommandBuffer();
    PhGpuColorTargetInfo into;
    into.texture = far.get();
    into.clearColor = PhColor(20.0f, 0.0f, 0.0f, 1.0f);
    commands->beginRenderPass(&into, 1);
    commands->endRenderPass();
    renderer.prepare(*commands, fog, view);
    into.texture = color.get();
    PhGpuDepthStencilTargetInfo depthInfo;
    depthInfo.texture = depth.get();
    commands->beginRenderPass(&into, 1, &depthInfo);
    renderer.draw(*commands, fog, view);
    commands->endRenderPass();
    commands->submit(true);
  });
}

// Every point as far out of focus as it gets, which is the slowest.
void benchDepthOfField(PhGpuDevice &device, float maxBlur) {
  const std::string name =
      std::format("depth of field, {} % of the height", maxBlur * 100.0f);
  if (!wanted(name))
    return;
  const auto usage = PhGpuTextureUsage::ColorTarget;
  auto color = target(device, PhPostProcessChain::HdrFormat,
                      usage | PhGpuTextureUsage::Sampler);
  auto far = target(device, PhGpuTextureFormat::R32F,
                    usage | PhGpuTextureUsage::Sampler);
  if (!color || !far)
    return;
  PhFocus focus;
  focus.metres = 1.0f;
  focus.farRadius = 1000.0f;
  focus.maxRadius = maxBlur * kHeight;
  PhDepthOfField blur;
  bench(name, 30, 1, [&] {
    auto commands = device.acquireCommandBuffer();
    PhGpuColorTargetInfo into;
    into.texture = far.get();
    into.clearColor = PhColor(20.0f, 0.0f, 0.0f, 1.0f);
    commands->beginRenderPass(&into, 1);
    commands->endRenderPass();
    into.texture = color.get();
    commands->beginRenderPass(&into, 1);
    commands->endRenderPass();
    blur.render(*commands, *color, *far, focus);
    commands->submit(true);
  });
}

// All of the picture drawn out as far as it may be.
void benchMotionBlur(PhGpuDevice &device, float maxBlur) {
  const std::string name =
      std::format("motion blur, {} % of the height", maxBlur * 100.0f);
  if (!wanted(name))
    return;
  const auto usage = PhGpuTextureUsage::ColorTarget;
  auto color = target(device, PhPostProcessChain::HdrFormat,
                      usage | PhGpuTextureUsage::Sampler);
  auto far = target(device, PhGpuTextureFormat::R32F,
                    usage | PhGpuTextureUsage::Sampler);
  if (!color || !far)
    return;
  PhViewMotion motion;
  Eigen::Matrix4f view = Eigen::Matrix4f::Identity();
  view.row(3) << 0.0f, 0.0f, 1.0f, 0.0f;
  const Eigen::Affine3f turn(Eigen::AngleAxisf(0.5f, Eigen::Vector3f::UnitY()));
  motion.viewProjection = PhMatrix4f(view);
  motion.previous = PhMatrix4f(Eigen::Matrix4f(view * turn.matrix()));
  motion.share = 1.0f;
  motion.maxRadius = maxBlur * 0.5f * kHeight;
  PhMotionBlur blur;
  bench(name, 30, 1, [&] {
    auto commands = device.acquireCommandBuffer();
    PhGpuColorTargetInfo into;
    into.texture = far.get();
    into.clearColor = PhColor(20.0f, 0.0f, 0.0f, 1.0f);
    commands->beginRenderPass(&into, 1);
    commands->endRenderPass();
    into.texture = color.get();
    commands->beginRenderPass(&into, 1);
    commands->endRenderPass();
    blur.render(*commands, *color, *far, motion);
    commands->submit(true);
  });
}

void benchAmbientOcclusion(PhGpuDevice &device, float radius) {
  const std::string name = std::format("ambient occlusion, {} m", radius);
  if (!wanted(name))
    return;
  // All of the picture, 5 m off.
  PhMesh3dResource wall(PhPrimitiveMesh3d::makeBoxGeometry(40.0f, 40.0f, 1.0f));
  PhMatrix4f model = PhMatrix4f::Identity();
  model(2, 3) = 5.5f;
  Eigen::Matrix4f projection = Eigen::Matrix4f::Zero();
  const float f = 1.7320508f;
  projection(0, 0) = f * float(kHeight) / float(kWidth);
  projection(1, 1) = f;
  projection(2, 2) = 100.0f / 99.9f;
  projection(2, 3) = -10.0f / 99.9f;
  projection(3, 2) = 1.0f;
  const PhMatrix4f view(projection);
  PhAmbientOcclusionSettings settings;
  settings.radius = radius;
  PhAmbientOcclusion occlusion;
  bench(name, 30, 1, [&] {
    auto commands = device.acquireCommandBuffer();
    occlusion.render(*commands, settings, {}, view,
                     PhVector3f(0.0f, 0.0f, 0.0f), int(kWidth), int(kHeight),
                     [&] {
                       phDrawMeshDepth(
                           *commands, wall.view(), view, model,
                           [](size_t) { return nullptr; }, 0.0);
                     });
    commands->submit(true);
  });
}

} // namespace

int main(int argc, char **argv) {
  if (argc > 1)
    filter = argv[1];
  PhEngine &engine = PhEngine::instance();
  if (!engine.initialize()) {
    std::fprintf(stderr, "The engine did not start.\n");
    return 1;
  }
  if (PhGpuDevice *device = engine.getSubsystem<PhGpuServer>().device()) {
    for (const int count : {100'000, 1'000'000})
      for (const bool swirling : {false, true})
        benchParticles(*device, count, swirling);
    for (const int count : {10'000, 100'000})
      benchParticles(*device, count, false, 0.5f);
    for (const int count : {1'000, 10'000})
      benchParticles(*device, count, false, 0.0f, 0, 0, true);
    for (const int colliders : {4, 32})
      benchParticles(*device, 100'000, false, 0.0f, colliders);
    for (const int forces : {4, 32})
      benchParticles(*device, 100'000, false, 0.0f, 0, forces);
    for (const int count : {10'000, 100'000, 1'000'000})
      for (const int near : {5, 30})
        benchNear(*device, count, near);
    for (const int lamps : {0, 1, 4})
      benchFog(*device, lamps);
    for (const float maxBlur : {0.01f, 0.03f, 0.1f})
      benchDepthOfField(*device, maxBlur);
    for (const float maxBlur : {0.02f, 0.05f, 0.1f})
      benchMotionBlur(*device, maxBlur);
    for (const float radius : {0.25f, 1.0f})
      benchAmbientOcclusion(*device, radius);
    for (int count : {10'000, 100'000, 1'000'000})
      benchPoints(*device, count);
  }
  engine.finalize();
  return 0;
}
