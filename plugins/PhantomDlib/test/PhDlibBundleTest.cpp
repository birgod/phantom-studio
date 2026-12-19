#include <PhEngine.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <core/PhProviderServer.hpp>
#include <cv/PhFaceProvider.hpp>
#include <plugin/PhPluginServer.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/cv/PhFaceTrackerResource.hpp>
#include <scene/PhPropertyClipboard.hpp>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <thread>

#include <gtest/gtest.h>

// The built bundle loaded as the engine loads it, its ways used through the
// face server by a Face Tracker. With PHANTOM_DLIB_MODELS and
// PHANTOM_FACE_IMAGES (as PhantomDlibTest's) it knows someone from their
// picture; without, it only comes and goes.

namespace fs = std::filesystem;

namespace {

bool waitFor(const std::function<bool()> &condition,
             std::chrono::milliseconds limit = std::chrono::seconds(20)) {
  const auto end = std::chrono::steady_clock::now() + limit;
  while (std::chrono::steady_clock::now() < end) {
    if (condition())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return condition();
}

// The built bundle, alone in a root of its own and switched on: the plugin
// ships off, and turning it on through settings would write the person's
// settings file.
fs::path bundleAlone() {
  const fs::path built = PH_DLIB_BUNDLE;
  const fs::path root = fs::temp_directory_path() / "ph-dlib-bundle";
  fs::remove_all(root);
  fs::create_directories(root / "Dlib");
  fs::copy(built / "bin", root / "Dlib" / "bin", fs::copy_options::recursive);
  std::stringstream manifest;
  manifest << std::ifstream(built / "plugin.toml").rdbuf();
  std::string text = manifest.str();
  const std::string off = "default_enabled = false";
  if (const auto at = text.find(off); at != std::string::npos)
    text.replace(at, off.size(), "default_enabled = true");
  std::ofstream(root / "Dlib" / "plugin.toml") << text;
  return root / "Dlib";
}

std::string fromEnv(const char *name, const char *file) {
  const char *value = std::getenv(name);
  if (!value || !*value)
    return {};
  const fs::path path = fs::path(value) / file;
  return fs::exists(path) ? path.string() : std::string();
}

std::shared_ptr<const PhImage> picture(const char *name, bool mirror = false) {
  const std::string path = fromEnv("PHANTOM_FACE_IMAGES", name);
  if (path.empty())
    return nullptr;
  PhImage loaded;
  PhReadImage(path, loaded);
  auto rgb = PhImageOps::convert(loaded, PhPixelFormat::RGB8);
  if (rgb && mirror) {
    const int w = rgb->width();
    for (int y = 0; y < rgb->height(); ++y)
      for (int x = 0; x < w / 2; ++x)
        for (int c = 0; c < 3; ++c)
          std::swap(rgb->data()[(y * w + x) * 3 + c],
                    rgb->data()[(y * w + (w - 1 - x)) * 3 + c]);
  }
  return rgb;
}

class StillCamera final : public PhSensorSourceResource {
public:
  StillCamera() { setSensors({color}); }
  std::shared_ptr<PhCameraSensor> color =
      std::make_shared<PhCameraSensor>("Color");
  void show(std::shared_ptr<const PhImage> image) {
    PhCameraFrame frame;
    frame.image = std::move(image);
    color->publish(std::move(frame));
  }
};

std::shared_ptr<PhResource> model(const char *file) {
  auto *type = PhTypeRegistry::findType("DlibModelResource");
  if (!type)
    return nullptr;
  auto resource = std::dynamic_pointer_cast<PhResource>(phNewObjectOf(type));
  if (resource)
    resource->loadSource(fromEnv("PHANTOM_DLIB_MODELS", file));
  return resource;
}

} // namespace

TEST(PhDlibBundle, ATrackerKnowsSomeoneByDlibsWays) {
  auto &engine = PhEngine::instance();
  if (!engine.findSubsystem<PhProviderServer>())
    engine.registerSubsystem(std::make_unique<PhProviderServer>());
  const fs::path bundle = bundleAlone();

  PhPluginServer plugins;
  ASSERT_TRUE(plugins.loadBundle(bundle.string()));
  plugins.initializePlugins();
  const auto detectors = phFaceMethodNames(PhFaceStage::Detect);
  EXPECT_NE(std::ranges::find(detectors, "dlib HOG"), detectors.end());

  const auto tom = picture("Tom_Cruise_avp_2014_4.jpg");
  const std::string resnetFile = fromEnv(
      "PHANTOM_DLIB_MODELS", "dlib_face_recognition_resnet_model_v1.dat");
  if (tom && !resnetFile.empty()) {
    auto camera = std::make_shared<StillCamera>();
    auto landmarks = model("shape_predictor_68_face_landmarks.dat");
    auto resnet = model("dlib_face_recognition_resnet_model_v1.dat");
    ASSERT_TRUE(landmarks && resnet);
    EXPECT_EQ(resnet->getProperty("kind").toString(),
              "Face recogniser (dlib ResNet)");
    {
      PhFaceTrackerResource tracker;
      tracker.setCamera(PhRef<PhSensorSourceResource>(camera));
      tracker.setDetector("dlib HOG");
      tracker.setLandmarks("dlib Landmarks");
      tracker.setLandmarkModel(PhRef<PhResource>(landmarks));
      tracker.setRecogniser("dlib ResNet");
      tracker.setRecogniserModel(PhRef<PhResource>(resnet));
      tracker.enable();
      const auto faces = tracker.find<PhFaceSensor>("Faces");
      const auto seen = [&](const char *person) {
        return waitFor([&] {
          const auto frame = faces->latest();
          return frame && frame->faces.size() == 1 &&
                 frame->faces[0].person == person;
        });
      };
      camera->show(tom);
      ASSERT_TRUE(seen("")) << tracker.status().message;
      const PhFace face = faces->latest()->faces[0];
      EXPECT_EQ(face.layout, PhFaceLandmarks::Ibug68);
      EXPECT_TRUE(face.hasHead);
      EXPECT_FALSE(face.expressions.empty());
      ASSERT_TRUE(tracker.enrollAs("Tom")) << tracker.status().message;
      EXPECT_TRUE(seen("Tom")) << tracker.status().message;

      // Tom in a mirror, as somebody new (another place in the picture):
      // still Tom.
      tracker.setMaxFaces(1);
      camera->show(picture("Tom_Cruise_avp_2014_4.jpg", true));
      EXPECT_TRUE(waitFor([&] {
        const auto frame = faces->latest();
        return frame && frame->faces.size() == 1 &&
               frame->faces[0].id != face.id && frame->faces[0].person == "Tom";
      })) << tracker.status().message;

      // Somebody else is nobody it knows.
      camera->show(picture("bald_guys.jpg"));
      EXPECT_TRUE(waitFor([&] {
        const auto frame = faces->latest();
        return frame && frame->faces.size() == 1 &&
               frame->faces[0].id != face.id && frame->faces[0].person.empty();
      })) << tracker.status().message;
      tracker.disable();
    }
    // The models are the module's types: they go before it does.
  }

  plugins.unloadPlugin("Dlib");
  EXPECT_TRUE(phFaceMethodNames(PhFaceStage::Detect).empty());
  fs::remove_all(bundle.parent_path());
}
