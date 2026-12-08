#include "PhEngine.hpp"
#include "event/PhEvent.hpp"
#include "output/PhOutputServer.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/output/PhWindowOutputResource.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"

#include <chrono>
#include <memory>
#include <thread>

#include <gtest/gtest.h>

// Manual smoke check for canvas video output: builds a 2D scene with one canvas
// and composites it into a single window twice (left/right halves) to exercise
// the per-display composite-window path, pumping the engine for a couple of
// seconds. Disabled by default (needs a display); run with:
//   ./PhCanvasOutputTest --gtest_also_run_disabled_tests
TEST(PhCanvasOutputTest, DISABLED_PresentsCanvasInWindow) {
  if (!PhEngine::getInstance().initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";

  auto *scenes = PhEngine::getInstance().findSubsystem<PhSceneServer>();
  auto *outputs = PhEngine::getInstance().findSubsystem<PhOutputServer>();
  auto *resources = PhEngine::getInstance().findSubsystem<PhResourceServer>();
  ASSERT_NE(scenes, nullptr);
  ASSERT_NE(outputs, nullptr);
  ASSERT_NE(resources, nullptr);

  auto scene = std::make_shared<PhSceneComposite>();
  scene->setName("OutputTest");

  auto canvasNodeOwned = std::make_unique<PhLayer>("Canvas");
  auto *canvasLayer = canvasNodeOwned.get();
  canvasLayer->setSize({1280.0f, 720.0f});
  auto canvas = std::make_shared<PhCanvasLayerComponent>();
  canvas->setBackgroundColor(PhColor{0.10f, 0.45f, 0.20f, 1.0f});
  canvasLayer->addComponent(canvas);
  scene->getRootLayer()->addChild(std::move(canvasNodeOwned));
  const std::string canvasId = canvasLayer->getId();

  ASSERT_TRUE(scenes->registerScene("OutputTest", scene));
  const std::string sceneId = scene->getId();
  scenes->loadScene(sceneId);

  // One device, two outputs: both halves are layers of the same window, which
  // is what sharing a screen means now that the asset is the identity.
  auto device = resources->create<PhWindowOutputResource>("devices/composite");
  ASSERT_NE(device, nullptr);
  device->setName("Phantom Composite Output");

  PhOutputLayout left;
  left.dstX = 0.0f;
  left.dstW = 0.5f; // left half
  const uint64_t leftId = outputs->addOutput(sceneId, canvasId, device, left);
  ASSERT_NE(leftId, 0u);

  PhOutputLayout right;
  right.dstX = 0.5f;
  right.dstW = 0.5f; // right half, same device -> same window
  const uint64_t rightId = outputs->addOutput(sceneId, canvasId, device, right);
  ASSERT_NE(rightId, 0u);

  for (int frame = 0; frame < 180; ++frame) {
    PhEngine::getInstance().update();
    std::this_thread::sleep_for(std::chrono::milliseconds(16));
  }

  outputs->removeOutput(leftId);
  outputs->removeOutput(rightId);
  device.reset();
  resources->destroy("devices/composite");
  scenes->unloadScene(sceneId);
  scenes->unregisterScene("OutputTest");
  // Release every owner of the canvas GPU textures before the device dies.
  canvas.reset();
  scene.reset();
  PhEngine::getInstance().finalize();
}
