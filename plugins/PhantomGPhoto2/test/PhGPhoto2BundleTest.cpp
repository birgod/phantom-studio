#include <codec/PhCodecs.hpp>
#include <core/PhByteArray.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <device/sensor/PhSensors.hpp>
#include <os/PhEnvironment.hpp>
#include <plugin/PhPluginServer.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/device/PhStillCameraResource.hpp>
#include <scene/PhPropertyClipboard.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <thread>

#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

bool waitFor(const std::function<bool()> &condition,
             std::chrono::milliseconds limit = std::chrono::seconds(15)) {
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
  const fs::path built = PH_GPHOTO2_BUNDLE;
  const fs::path root = fs::temp_directory_path() / "ph-gphoto2-bundle";
  fs::remove_all(root);
  fs::create_directories(root / "GPhoto2");
  fs::copy(built / "bin", root / "GPhoto2" / "bin",
           fs::copy_options::recursive);
  std::stringstream manifest;
  manifest << std::ifstream(built / "plugin.toml").rdbuf();
  std::string text = manifest.str();
  const std::string off = "default_enabled = false";
  if (const auto at = text.find(off); at != std::string::npos)
    text.replace(at, off.size(), "default_enabled = true");
  std::ofstream(root / "GPhoto2" / "plugin.toml") << text;
  return root / "GPhoto2";
}

} // namespace

// libgphoto2's drivers and port libraries, which nothing links, found through
// what the plugin says at initialize. A camera with no hardware: the bundle's
// port libraries swapped for the virtual one, the rest as shipped. Without a
// real PHANTOM_GPHOTO2_CAMERA, which uses the bundle's own and takes live view
// too: that is what finds a libusb the bundle did not bring.
TEST(PhGPhoto2Bundle, FindsItsDriversAndTakesAPicture) {
  const bool real = std::getenv("PHANTOM_GPHOTO2_CAMERA") != nullptr;
  const fs::path bundle = bundleAlone();
  const fs::path bin = bundle / "bin" / PH_GPHOTO2_PLATFORM;
  ASSERT_TRUE(fs::exists(bin / "camlibs" / "ptp2.so"));
  ASSERT_TRUE(fs::exists(bin / "iolibs" / "usb1.so"));
  const fs::path pictures = bundle.parent_path() / "pictures";

  if (!real) {
    fs::remove_all(bin / "iolibs");
    fs::create_directories(bin / "iolibs");
    fs::copy_file(fs::path(PH_GPHOTO2_VIRTUAL_IOLIBS) / "vusb.so",
                  bin / "iolibs" / "vusb.so");
    const fs::path shots = bundle.parent_path() / "camera";
    fs::create_directories(shots);
    auto image = PhImage::createSolid(40, 30, PhColor(0.5f, 0.5f, 0.5f, 1.f));
    PhByteArray bytes;
    ASSERT_TRUE(PhEncodeImage(*PhImageOps::convert(*image, PhPixelFormat::RGB8),
                              "jpg", bytes));
    std::ofstream(shots / "DSC_0001.JPG", std::ios::binary)
        .write(reinterpret_cast<const char *>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    PhEnvironment::set("VCAMERADIR", shots.string());
  }

  PhPluginServer plugins;
  ASSERT_TRUE(plugins.loadBundle(bundle.string()));
  plugins.initializePlugins();
  // It looked beside itself, not where it was built.
  EXPECT_NE(
      PhEnvironment::get("CAMLIBS").value_or("").find("ph-gphoto2-bundle"),
      std::string::npos);

  {
    auto *type = PhTypeRegistry::findType("GPhoto2CameraResource");
    ASSERT_NE(type, nullptr);
    auto camera =
        std::dynamic_pointer_cast<PhStillCameraResource>(phNewObjectOf(type));
    ASSERT_TRUE(camera);
    EXPECT_NE(camera->cameraOptions().find(real ? "Canon" : "D750"),
              std::string::npos)
        << camera->cameraOptions();

    camera->setSaveDirectory(pictures.string());
    camera->setLiveView(real);
    camera->enable();
    ASSERT_TRUE(waitFor([&] { return camera->isStreaming(); }))
        << camera->status().message;
    if (real) {
      auto sensor = camera->find<PhCameraSensor>("Live View");
      EXPECT_TRUE(waitFor([&] { return sensor->frameCount() > 2; }));
    }
    const auto result = camera->findService<PhStillCameraAccess>()->capture();
    ASSERT_TRUE(result.ok) << result.error;
    ASSERT_FALSE(result.paths.empty());
    EXPECT_TRUE(fs::exists(result.paths[0]));
    EXPECT_TRUE(result.image);
    // The camera is held until the asset goes, so before the module does.
    camera->disable();
  }

  plugins.unloadPlugin("GPhoto2");
  fs::remove_all(bundle.parent_path());
}
