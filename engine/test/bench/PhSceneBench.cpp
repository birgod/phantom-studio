// How long the steps of a 3D scene with a model in it take while somebody works
// on it in the editor. Not a test: run it by hand before and after a change.
//
//   PhSceneBench <model.gltf> [steps]
//
// A model of many parts is what this is about: what is done for each of them on
// every step adds up, however few triangles they have.
#include "PhEngine.hpp"
#include "core/PhStepProfile.hpp"
#include "gpu/PhGpuMeter.hpp"
#include "gpu/PhGpuServer.hpp"
#include "resource/3d/PhSceneContainer3dResource.hpp"
#include "resource/PhResourceServer.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhLightComponent3d.hpp"
#include "scene/3d/components/PhModelComponent3d.hpp"
#include "scene/3d/components/PhTransformGizmoComponent3d.hpp"
#include "scene/PhSceneObjectDirectory.hpp"
#include "scene/PhSceneRuntime.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

double msSince(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start)
      .count();
}

void bench(const char *name, int runs, const std::function<void()> &work) {
  std::vector<double> times;
  for (int i = 0; i < runs; ++i) {
    const auto start = Clock::now();
    work();
    times.push_back(msSince(start));
  }
  std::ranges::sort(times);
  std::printf("  %-34s %9.2f ms  (median %9.2f)\n", name, times.front(),
              times[times.size() / 2]);
}

// `each` before every step, as a task: what the editor's views send.
void steps(PhSceneRuntime &runtime, const char *name, int count,
           const std::function<void(int)> &each) {
  static constexpr std::array<const char *, kPhStepParts> kNames{
      "edits", "update", "physics", "content", "drawing",
      "views", "gpu",    "rest",    "scenes",  "outputs"};
  std::vector<double> times;
  const auto step = [&](int i) {
    if (each)
      runtime.postTask([&each, i](PhScene &) { each(i); });
    const auto start = Clock::now();
    runtime.flush();
    return msSince(start);
  };
  for (int i = 0; i < count + 2; ++i)
    if (const double time = step(i); i >= 2) // the first ones warm up
      times.push_back(time);
  double whole = 0.0;
  for (const double time : times)
    whole += time;
  std::ranges::sort(times);
  std::printf("%-22s mean %8.2f ms, median %8.2f, longest %8.2f\n   ", name,
              whole / count, times[times.size() / 2], times.back());

  // Its parts, in steps of their own: telling them apart takes time as well.
  const PhStepProfile::Watch watch;
  const PhGpuMeter::Watch gpuWatch;
  runtime.profile().clear();
  for (int i = 0; i < 10; ++i)
    step(count + 2 + i);
  const auto records = runtime.profile().steps();
  for (size_t part = 0; part < kPhStepParts; ++part) {
    double ms = 0.0;
    for (const PhStepRecord &record : records)
      ms += record.partMs[part];
    if (!records.empty() && ms / records.size() >= 0.01)
      std::printf(" %s %.2f", kNames[part], ms / records.size());
  }
  // What the GPU worked for them: a step that is shorter waits for it.
  double gpu = 0.0;
  for (const PhStepRecord &record : records)
    gpu += record.gpuMs;
  if (!records.empty())
    std::printf(" | on the GPU %.2f", gpu / records.size());
  std::printf("\n");
}

int run(PhEngine &engine, const std::string &path, int count) {
  auto &resources = engine.getSubsystem<PhResourceServer>();
  auto start = Clock::now();
  auto model = std::static_pointer_cast<PhSceneContainer3dResource>(
      resources.createInternal("bench-model", [&path] {
        auto made = PhSceneContainer3dResource::createFor(path);
        made->setFoldEmptyNodes(made->isFoldable());
        made->loadSource(path);
        return made;
      }));
  model->publishInto(resources);
  resources.waitForLoads(std::chrono::seconds(60));
  const double read = msSince(start);

  start = Clock::now();
  auto placed = PhModelComponent3d::place(model);
  if (!placed) {
    std::fprintf(stderr, "cannot read %s\n", path.c_str());
    return 1;
  }
  const double build = msSince(start);

  auto scene = std::make_shared<PhScene3d>();
  auto *part = scene->rootNode()->addChild(std::move(placed));
  part->setName("Model");
  auto *lamp = scene->createNode("Sun");
  lamp->transform().setPosition(PhVector3f(20.0f, 40.0f, -20.0f));
  lamp->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
  lamp->addComponent(std::make_shared<PhLightComponent3d>());
  auto *eye = scene->createNode("View");
  eye->setFlags(static_cast<uint32_t>(PhNodeFlag::EditorOnly) |
                static_cast<uint32_t>(PhNodeFlag::HiddenInHierarchy) |
                static_cast<uint32_t>(PhNodeFlag::NotSerializable) |
                static_cast<uint32_t>(PhNodeFlag::NotSelectable));
  auto camera = std::make_shared<PhCameraComponent3d>();
  eye->addComponent(camera);
  auto gizmo = std::make_shared<PhTransformGizmoComponent3d>();
  part->addComponent(gizmo);
  gizmo->setView(camera.get(), 1920, 1080);
  scene->load();
  resources.waitForLoads(std::chrono::seconds(60));

  const PhAABB bounds = scene->computeWorldBounds();
  const PhVector3f middle((bounds.min + bounds.max) * 0.5f);
  const float reach = (bounds.max - bounds.min).norm();
  const auto look = [&](int step) {
    const float angle = 0.02f * static_cast<float>(step);
    eye->transform().setPosition(
        middle +
        PhVector3f(std::sin(angle), 0.3f, -std::cos(angle)) * (reach * 0.7f));
    eye->transform().lookAt(middle);
  };
  look(0);

  PhSceneRuntime runtime(scene);
  runtime.markSaved();
  PhSceneRenderRequest request;
  request.viewportId = 1;
  request.width = 1920;
  request.height = 1080;
  request.cameraId = camera->id();
  request.selectedObjectIds = {part->id()};
  runtime.setRenderRequest(request);

  std::printf("%s\n%zu objects, %zu meshes; read in %.0f ms, built in %.0f "
              "ms\n",
              path.c_str(), scene->collectObjects().size(), model->meshCount(),
              read, build);

  steps(runtime, "pointer over it", count, [](int) {});
  steps(runtime, "the view turns", count, look);
  const PhVector3f home = part->transform().position();
  steps(runtime, "the model is dragged", count, [&](int step) {
    part->transform().setPosition(
        home + PhVector3f(0.01f * static_cast<float>(step), 0.0f, 0.0f));
  });
  steps(runtime, "nothing happens", count, {});
  request.selectedObjectIds.clear();
  runtime.setRenderRequest(request);
  steps(runtime, "turns, none selected", count, look);
  request.width /= 4;
  request.height /= 4;
  runtime.setRenderRequest(request);
  steps(runtime, "the same, but small", count, look);

  std::printf("alone:\n");
  bench("the object directory", 5, [&] { buildSceneObjectDirectory(*scene); });
  bench("the archive", 5, [&] { (void)scene->saveArchive(); });
  bench("the list of its objects", 5, [&] { (void)scene->collectObjects(); });
  bench("an object by its id", 5,
        [&] { (void)scene->findObjectById(camera->id()); });
  bench("its bounds", 5, [&] { (void)scene->computeWorldBounds(); });
  bench("picking", 5, [&] {
    (void)scene->pickNode(960.0f, 540.0f, *camera, 1920, 1080,
                          static_cast<uint32_t>(PhNodeFlag::NotSelectable));
  });
  return 0;
}

} // namespace

int main(int argc, char **argv) {
  if (argc < 2) {
    std::fprintf(stderr, "PhSceneBench <model.gltf> [steps]\n");
    return 64;
  }
  auto &engine = PhEngine::instance();
  if (!engine.initialize())
    return 1;
  int result = 1;
  if (engine.getSubsystem<PhGpuServer>().device())
    result = run(engine, argv[1], argc > 2 ? std::atoi(argv[2]) : 30);
  else
    std::fprintf(stderr, "no GPU device\n");
  engine.finalize();
  return result;
}
