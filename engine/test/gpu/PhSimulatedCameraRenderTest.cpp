#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <device/depthcamera/PhDepthCamera.hpp>
#include <device/sensor/PhSensors.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/device/PhSimulatedCameraResource.hpp>
#include <resource/device/PhSimulatedDepthCameraResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhSimulatedCameraComponent3d.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <numbers>
#include <thread>

#include <gtest/gtest.h>

// A camera node filming a simulated camera: what is read from the device is
// what the node's camera sees, with the intrinsics that map its pixels to rays.
namespace {

class PhSimulatedCameraRender : public ::testing::Test {
protected:
  static bool _engineReady;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
  }
};

bool PhSimulatedCameraRender::_engineReady = false;

// The content phase as a runtime runs it: under the GPU lock. Filming that
// takes the lock again would hang here.
void updateContent(PhScene3d &scene) {
  std::unique_lock lock(PhSceneRuntime::gpuRenderMutex(), std::defer_lock);
  ASSERT_TRUE(lock.try_lock_for(std::chrono::seconds(5)));
  scene.updateContent();
}

// A red square on the right of the camera's view, 3 m in front of it,
// nothing on the left.
template <typename Device = PhSimulatedCameraResource> struct Stage {
  PhScene3d scene;
  std::shared_ptr<PhMesh3dResource> quad;
  PhSimulatedCameraComponent3d *film = nullptr;
  std::shared_ptr<Device> device = std::make_shared<Device>();

  Stage() {
    quad = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeQuadGeometry(1.0f, 1.0f));
    quad->prepareGpuResources();
    auto *square =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Square"));
    square->transform().setPosition({-0.6f, 0.0f, 0.0f});
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(quad));
    square->addComponent(std::move(mesh));
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, std::move(material));
    square->addComponent(std::move(renderer));

    auto *eye = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Eye"));
    eye->transform().setPosition({0.0f, 0.0f, 3.0f});
    eye->transform().lookAt(PhVector3f::Zero());
    auto camera = std::make_shared<PhCameraComponent3d>();
    camera->setResolution({96, 64});
    camera->setPerspective(50.0f, 0.1f, 100.0f);
    eye->addComponent(camera);
    auto component = std::make_shared<PhSimulatedCameraComponent3d>();
    component->setDevice(PhRef<PhSensorSourceResource>(
        std::shared_ptr<PhSensorSourceResource>(device)));
    component->setRate(1000.0f);
    film = component.get();
    eye->addComponent(std::move(component));
  }
};

} // namespace

TEST_F(PhSimulatedCameraRender, FilmsWhatTheNodesCameraSeesWhileItIsRead) {
  Stage<> stage;
  const auto sensor = stage.device->find<PhCameraSensor>();
  ASSERT_TRUE(sensor);
  EXPECT_TRUE(stage.device->isSimulated());

  stage.scene.load();
  updateContent(stage.scene);
  EXPECT_EQ(stage.film->frameCount(), 0) << "nobody reads it";
  EXPECT_FALSE(sensor->latest());

  stage.device->enable();
  ASSERT_TRUE(stage.device->isStreaming());
  updateContent(stage.scene);
  ASSERT_EQ(stage.film->frameCount(), 1) << stage.film->status().message;
  const auto frame = sensor->latest();
  ASSERT_TRUE(frame && frame->image);
  ASSERT_EQ(frame->image->width(), 96);
  ASSERT_EQ(frame->image->height(), 64);

  // The camera looks back down -z from +z: its right is the scene's -x, so
  // the square at -x is on the right of the picture.
  const PhColor right = frame->image->getPixel(66, 32);
  const PhColor left = frame->image->getPixel(30, 32);
  EXPECT_GT(right.r, 0.5f);
  EXPECT_LT(right.g, 0.3f);
  EXPECT_LT(left.r, 0.5f);

  // The pinhole the picture was drawn with: 50 degrees vertically.
  const PhCameraIntrinsics &k = frame->intrinsics;
  EXPECT_EQ(k.width, 96);
  EXPECT_EQ(k.height, 64);
  EXPECT_NEAR(k.fy, 32.0f / std::tan(25.0f * std::numbers::pi_v<float> / 180),
              0.05f);
  EXPECT_NEAR(k.cx, 47.5f, 0.6f);

  stage.device->disable();
}

// A depth camera's frames: the distance along the view where the square is,
// no reading where nothing is, on the colour's grid with its intrinsics.
TEST_F(PhSimulatedCameraRender, MeasuresDepthWhenTheDeviceHasADepthSensor) {
  Stage<PhSimulatedDepthCameraResource> stage;
  const auto color = stage.device->find<PhCameraSensor>("Color");
  const auto depth = stage.device->find<PhDepthSensor>("Depth");
  ASSERT_TRUE(color && depth);

  stage.scene.load();
  stage.device->enable();
  updateContent(stage.scene);
  ASSERT_EQ(stage.film->frameCount(), 1) << stage.film->status().message;
  const auto frame = depth->latest();
  ASSERT_TRUE(frame && frame->depth) << stage.film->status().message;
  ASSERT_EQ(frame->depth->format(), PhImage::Format::R32F);
  ASSERT_EQ(frame->depth->width(), 96);
  ASSERT_EQ(frame->depth->height(), 64);
  EXPECT_EQ(frame->color, color->latest()->image);
  EXPECT_EQ(frame->intrinsics.fx, color->latest()->intrinsics.fx);

  const auto at = [&](int x, int y) {
    return reinterpret_cast<const float *>(
        frame->depth->data())[size_t(y) * frame->depth->width() + x];
  };
  EXPECT_NEAR(at(66, 32), 3.0f, 0.01f); // the square, 3 m along the view
  EXPECT_EQ(at(30, 32), 0.0f);          // nothing there
  EXPECT_EQ(frame->color->getPixel(66, 32).r > 0.5f, true);

  // Farther than the working range is no reading.
  stage.film->setMaxRange(2.0f);
  // Filmed again once the rate allows it, which a fast frame comes before.
  const auto start = std::chrono::steady_clock::now();
  while (stage.film->frameCount() < 2 &&
         std::chrono::steady_clock::now() - start < std::chrono::seconds(5)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    updateContent(stage.scene);
  }
  ASSERT_EQ(stage.film->frameCount(), 2) << stage.film->status().message;
  const auto far = depth->latest();
  ASSERT_TRUE(far && far->depth);
  EXPECT_EQ(
      reinterpret_cast<const float *>(far->depth->data())[size_t(32) * 96 + 66],
      0.0f);
  EXPECT_EQ(far->maxRange, 2.0f);

  stage.device->disable();
}
