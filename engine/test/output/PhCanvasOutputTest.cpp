#include "PhCanvasComponent2d.hpp"
#include "PhEngine.hpp"
#include "PhEvent.hpp"
#include "PhNode2d.hpp"
#include "PhOutputServer.hpp"
#include "PhScene2d.hpp"
#include "PhSceneServer.hpp"
#include "PhSdlWindowSink.hpp"
#include <SDL3/SDL.h>
#include <gtest/gtest.h>
#include <memory>

// Manual smoke check for canvas video output (P2): builds a 2D scene with one
// canvas, binds it to an SDL window sink, and pumps the engine so the canvas
// master texture is presented into the window for a couple of seconds.
// Disabled by default (needs a display); run with:
//   ./PhCanvasOutputTest --gtest_also_run_disabled_tests
TEST(PhCanvasOutputTest, DISABLED_PresentsCanvasInWindow) {
  if (!PhEngine::getInstance().initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";

  auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  auto *outputs = PhEngine::getInstance().getSubsystem<PhOutputServer>();
  ASSERT_NE(scenes, nullptr);
  ASSERT_NE(outputs, nullptr);

  auto scene = std::make_shared<PhScene2d>();
  scene->setName("OutputTest");

  auto *canvasNode = new PhNode2d("Canvas");
  canvasNode->setSize({1280.0f, 720.0f});
  auto canvas = std::make_shared<PhCanvasComponent2d>();
  canvas->setBackgroundColor(PhColor{0.10f, 0.45f, 0.20f, 1.0f});
  canvasNode->addComponent(canvas);
  scene->getRootNode()->addChild(canvasNode);
  const std::string canvasId = canvasNode->getId();

  ASSERT_TRUE(scenes->registerScene("OutputTest", scene));
  const std::string sceneId = scene->getId();
  scenes->loadScene(sceneId);

  auto sink =
      std::make_unique<PhSdlWindowSink>(640, 360, "Phantom Canvas Output (P2)");
  const uint64_t outputId =
      outputs->addOutput(sceneId, canvasId, std::move(sink));
  ASSERT_NE(outputId, 0u);

  for (int frame = 0; frame < 180; ++frame) {
    PhEngine::getInstance().update(PhEventPollMode::InputDevicesOnly);
    SDL_Delay(16);
  }

  outputs->removeOutput(outputId);
  scenes->unloadScene(sceneId);
  scenes->unregisterScene("OutputTest");
  // Release every owner of the canvas GPU textures before the device dies.
  canvas.reset();
  scene.reset();
  PhEngine::getInstance().finalize();
}
