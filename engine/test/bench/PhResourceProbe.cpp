// What loading a resource costs, and on which thread: run by hand, not part of
// the test suite, to compare before and after a change to how resources load.
//
//   PhResourceProbe <model.glb> <image.png> [race seconds]
//
// M1  opening a model: how long the thread that asks is held.
// M2  first use on the GPU: what a draw pays, under the one GPU lock every
//     scene and output draws under, the first time it touches the resource.
// M3  a reload while a draw uses the texture: whether the two collide.

#include "PhEngine.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhSceneContainer3dResource.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/texture/PhImageTextureResource.hpp"
#include "scene/PhSceneRuntime.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;

double msSince(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start)
      .count();
}

void model(PhResourceServer &resources, const std::string &path) {
  auto container = resources.create<PhSceneContainer3dResource>("probe-model");
  auto start = Clock::now();
  const bool read = container->loadSource(path);
  const double parse = msSince(start);
  start = Clock::now();
  container->load();
  const double load = msSince(start);
  std::printf("M1 model %s: loadSource %.1f ms (read=%d), load %.1f ms, "
              "%zu meshes, %zu textures\n",
              path.c_str(), parse, read, load, container->getMeshCount(),
              container->getTextureCount());

  // What the first frame that draws it pays.
  std::lock_guard gpu(PhSceneRuntime::gpuRenderMutex());
  start = Clock::now();
  for (const auto &entry : container->getMeshes())
    if (entry.mesh)
      entry.mesh->getVertexBuffer();
  const double meshes = msSince(start);
  start = Clock::now();
  for (const auto &entry : container->getTextures())
    if (entry.texture)
      entry.texture->getGpuTexture();
  const double textures = msSince(start);
  std::printf("M2 model first draw under the GPU lock: meshes %.1f ms, "
              "textures %.1f ms\n",
              meshes, textures);
}

// As an asset opens one: told its file, then loaded.
std::shared_ptr<PhImageTextureResource> openImage(PhResourceServer &resources,
                                                  const std::string &id,
                                                  const std::string &path,
                                                  double &openMs) {
  const auto start = Clock::now();
  auto texture = std::static_pointer_cast<PhImageTextureResource>(
      resources.createInternal(id, [&] {
        auto made = std::make_shared<PhImageTextureResource>();
        made->loadSource(path);
        return made;
      }));
  openMs = msSince(start);
  return texture;
}

void image(PhResourceServer &resources, const std::string &path) {
  double open = 0;
  auto texture = openImage(resources, "probe-image", path, open);
  // Drawn by something, as a material holding it is.
  const auto used = Clock::now();
  texture->enable();
  const double enable = msSince(used);
  resources.waitForLoads(std::chrono::seconds(60));
  const double visible = msSince(used);
  std::lock_guard gpu(PhSceneRuntime::gpuRenderMutex());
  const auto start = Clock::now();
  PhGpuTexture *uploaded = texture->getGpuTexture();
  std::printf(
      "M2 image %ux%u: open %.1f ms and enable %.1f ms on the caller, "
      "on screen after %.1f ms, first draw %.3f ms under the GPU lock\n",
      uploaded ? uploaded->width() : 0, uploaded ? uploaded->height() : 0, open,
      enable, visible, msSince(start));
}

void race(PhEngine &engine, PhResourceServer &resources,
          const std::string &path, int seconds) {
  double open = 0;
  auto texture = openImage(resources, "probe-image-race", path, open);
  texture->enable();
  resources.waitForLoads(std::chrono::seconds(60));
  std::atomic<bool> stop{false};
  std::atomic<uint64_t> draws{0};
  // A scene's thread drawing it, frame after frame, as a scene does.
  std::thread drawing([&] {
    while (!stop) {
      std::lock_guard gpu(PhSceneRuntime::gpuRenderMutex());
      if (PhGpuTexture *each = texture->getGpuTexture())
        (void)each->width();
      ++draws;
    }
  });
  uint64_t reloads = 0;
  const auto until = Clock::now() + std::chrono::seconds(seconds);
  while (Clock::now() < until) {
    resources.queueReload(*texture);
    engine.update(); // where queued reloads are applied: the main thread
    ++reloads;
  }
  resources.waitForLoads(std::chrono::seconds(60));
  stop = true;
  drawing.join();
  std::printf("M3 race: %llu reloads beside %llu draws, no crash\n",
              static_cast<unsigned long long>(reloads),
              static_cast<unsigned long long>(draws.load()));
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 3) {
    std::fprintf(stderr,
                 "PhResourceProbe <model.glb> <image.png> [race seconds]\n");
    return 64;
  }
  auto &engine = PhEngine::getInstance();
  if (!engine.initialize())
    return 1;
  auto &resources = engine.getSubsystem<PhResourceServer>();
  if (!engine.getSubsystem<PhGpuServer>().getDevice()) {
    std::fprintf(stderr, "no GPU device\n");
    engine.finalize();
    return 1;
  }
  model(resources, argv[1]);
  image(resources, argv[2]);
  if (argc > 3)
    race(engine, resources, argv[2], std::atoi(argv[3]));
  engine.finalize();
  return 0;
}
