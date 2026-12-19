#include <codec/PhCodecs.hpp>
#include <core/PhByteArray.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <device/sensor/PhSensors.hpp>
#include <os/PhEnvironment.hpp>
#include <resource/device/PhStillCameraResource.hpp>
#include "PhGPhoto2Camera.hpp"
#include "PhGPhoto2Library.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <thread>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;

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

// The same small resource the plugin registers, without the plugin: the test
// compiles the module's sources.
class CameraResource : public PhStillCameraResource {
public:
  ~CameraResource() override { stopDriver(); }

protected:
  std::vector<PhStillCameraInfo> listCameras() const override {
    std::vector<PhStillCameraInfo> cameras;
    for (const auto &found : phGPhoto2ListCameras())
      cameras.push_back({found.id, found.model});
    return cameras;
  }
  std::unique_ptr<PhStillCamera> openCamera(const PhStillCameraInfo &camera,
                                            std::string &error) override {
    for (const auto &found : phGPhoto2ListCameras())
      if (found.id == camera.id)
        return PhGPhoto2Camera::open(found.model, found.port, error);
    error = "gone";
    return nullptr;
  }
};

// libgphoto2's own virtual camera: a Nikon D750 in a port library. Everything
// above the USB transfer is the real thing. Its pictures are the files in
// VCAMERADIR; a capture hands back a copy of one.
class VirtualCamera : public ::testing::Test {
protected:
  void SetUp() override {
    _dir = fs::temp_directory_path() / "PhantomGPhoto2Test";
    fs::remove_all(_dir);
    fs::create_directories(_dir / "camera");
    auto image = PhImage::createSolid(120, 80, PhColor(0.2f, 0.6f, 0.9f, 1.f));
    PhByteArray bytes;
    ASSERT_TRUE(PhEncodeImage(*PhImageOps::convert(*image, PhPixelFormat::RGB8),
                              "jpg", bytes));
    std::ofstream(_dir / "camera" / "DSC_0001.JPG", std::ios::binary)
        .write(reinterpret_cast<const char *>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    PhEnvironment::set("VCAMERADIR", (_dir / "camera").string());
    phGPhoto2UseLibraries(PH_GPHOTO2_CAMLIBS, PH_GPHOTO2_VIRTUAL_IOLIBS);
  }

  fs::path _dir;
};

} // namespace

TEST(PhGPhoto2Values, EachNameMeansOneControl) {
  EXPECT_EQ(phGPhoto2ControlName("iso"), PhStillControl::kIso);
  EXPECT_EQ(phGPhoto2ControlName("aperture"), PhStillControl::kAperture);
  EXPECT_EQ(phGPhoto2ControlName("f-number"), PhStillControl::kAperture);
  EXPECT_EQ(phGPhoto2ControlName("shutterspeed"),
            PhStillControl::kShutterSpeed);
  EXPECT_EQ(phGPhoto2ControlName("imageformat"), "");
}

TEST(PhGPhoto2Values, EveryBodysSpellingComesOutOneWay) {
  using namespace PhStillControl;
  EXPECT_EQ(phGPhoto2ValueIn(kAperture, "5.6"), "5.6");
  EXPECT_EQ(phGPhoto2ValueIn(kAperture, "f/5.6"), "5.6");
  EXPECT_EQ(phGPhoto2ValueIn(kAperture, "implicit auto"), "auto");
  EXPECT_EQ(phGPhoto2ValueIn(kShutterSpeed, "1/125"), "1/125");
  EXPECT_EQ(phGPhoto2ValueIn(kShutterSpeed, "1/125s"), "1/125");
  EXPECT_EQ(phGPhoto2ValueIn(kShutterSpeed, "bulb"), "bulb");
  EXPECT_EQ(phGPhoto2ValueIn(kShutterSpeed, "auto"), "auto");
  // What a Kiss X7 says.
  EXPECT_EQ(phGPhoto2ValueIn(kExposureCompensation, "-4.6"), "-4 2/3");
  EXPECT_EQ(phGPhoto2ValueIn(kExposureCompensation, "-4.3"), "-4 1/3");
  EXPECT_EQ(phGPhoto2ValueIn(kExposureCompensation, "-4"), "-4");
  EXPECT_EQ(phGPhoto2ValueIn(kExposureCompensation, "0"), "0");
  EXPECT_EQ(phGPhoto2ValueIn(kExposureCompensation, "0.3"), "+1/3");
  EXPECT_EQ(phGPhoto2ValueIn(kExposureCompensation, "1.5"), "+1 1/2");
  EXPECT_EQ(phGPhoto2ValueIn(kExposureCompensation, "not a number"),
            "not a number");
  EXPECT_EQ(phGPhoto2ValueIn(kWhiteBalance, "Automatic"), "Auto");
  EXPECT_EQ(phGPhoto2ValueIn(kWhiteBalance, "Shadow"), "Shade");
  EXPECT_EQ(phGPhoto2ValueIn(kIso, "400"), "400");
}

TEST(PhGPhoto2Library, AnAddressThatIsNotUsbHasNoPort) {
  EXPECT_EQ(phGPhoto2UsbPortPath("ptpip:192.168.0.1"), "");
  EXPECT_EQ(phGPhoto2UsbPortPath("usb:999,999"), "");
}

TEST_F(VirtualCamera, IsFoundAndOpened) {
  const auto cameras = phGPhoto2ListCameras();
  ASSERT_EQ(cameras.size(), 1u);
  EXPECT_NE(cameras[0].model.find("D750"), std::string::npos)
      << cameras[0].model;
  EXPECT_TRUE(cameras[0].id.starts_with(cameras[0].model));

  std::string error;
  auto camera = PhGPhoto2Camera::open(cameras[0].model, cameras[0].port, error);
  ASSERT_TRUE(camera) << error;

  bool changed = false;
  EXPECT_TRUE(camera->poll(changed, error)) << error;
}

TEST_F(VirtualCamera, ListsItsSettingsAndSendsTheBodysOwnSpelling) {
  const auto cameras = phGPhoto2ListCameras();
  ASSERT_EQ(cameras.size(), 1u);
  std::string error;
  auto camera = PhGPhoto2Camera::open(cameras[0].model, cameras[0].port, error);
  ASSERT_TRUE(camera) << error;

  const auto controls = camera->controls();
  auto aperture =
      std::ranges::find(controls, std::string(PhStillControl::kAperture),
                        &PhStillCameraControl::name);
  ASSERT_NE(aperture, controls.end());
  ASSERT_GE(aperture->choices.size(), 2u);
  // Nikon says "f/5.6"; here it is "5.6".
  for (const auto &choice : aperture->choices)
    EXPECT_FALSE(choice.starts_with("f/")) << choice;

  const std::string other = aperture->choices.front() == aperture->value
                                ? aperture->choices.back()
                                : aperture->choices.front();
  ASSERT_TRUE(camera->setControl(PhStillControl::kAperture, other, error))
      << error;
  const auto after = camera->controls();
  auto changed =
      std::ranges::find(after, std::string(PhStillControl::kAperture),
                        &PhStillCameraControl::name);
  ASSERT_NE(changed, after.end());
  EXPECT_EQ(changed->value, other);

  EXPECT_FALSE(camera->setControl("no such setting", "1", error));
  EXPECT_NE(error.find("no such setting"), std::string::npos);
}

TEST_F(VirtualCamera, TakesAPictureAndTheAssetSavesAndDecodesIt) {
  CameraResource camera;
  camera.setLiveView(false);
  camera.setSaveDirectory((_dir / "saved").string());
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }))
      << camera.status().message;

  auto access = camera.findService<PhStillCameraAccess>();
  const auto result = access->capture();
  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_GE(result.paths.size(), 1u);
  EXPECT_TRUE(fs::exists(result.paths[0]));
  ASSERT_TRUE(result.image);
  EXPECT_EQ(result.image->width(), 120);
  EXPECT_EQ(camera.find<PhCameraSensor>("Photo")->frameCount(), 1u);

  // A second one with the body in the state the first left it.
  EXPECT_TRUE(access->capture().ok);

  // The menu of settings reached the panel's lists.
  EXPECT_NE(camera.apertureOptions().find('\n'), std::string::npos);
  camera.disable();
}

// ── A real camera ────────────────────────────────────────────────────────
// PHANTOM_GPHOTO2_CAMERA=1 uses whatever is plugged in. It raises the mirror
// and fires the shutter, into RAM: the card is not written.
namespace {

class RealCamera : public ::testing::Test {
protected:
  void SetUp() override {
    if (!std::getenv("PHANTOM_GPHOTO2_CAMERA"))
      GTEST_SKIP() << "PHANTOM_GPHOTO2_CAMERA is not set";
    phGPhoto2UseLibraries(PH_GPHOTO2_CAMLIBS, PH_GPHOTO2_IOLIBS);
    _dir = fs::temp_directory_path() / "PhantomGPhoto2RealTest";
    fs::remove_all(_dir);
  }
  fs::path _dir;
};

} // namespace

TEST_F(RealCamera, IsFoundByItsPort) {
  const auto cameras = phGPhoto2ListCameras();
  ASSERT_GE(cameras.size(), 1u);
  for (const auto &camera : cameras)
    std::cout << camera.id << "  (" << camera.port << ")\n";
  // Not libgphoto2's bus address, which changes at every replug.
  EXPECT_EQ(cameras[0].id.find("usb:"), std::string::npos);
}

TEST_F(RealCamera, ReadsItsSettings) {
  CameraResource camera;
  camera.setLiveView(false);
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }))
      << camera.status().message;
  for (const auto &control : camera.controls())
    if (!control.readOnly && !control.choices.empty())
      std::cout << control.name << " = " << control.value << " ("
                << control.choices.size() << " choices)\n";
  std::cout << camera.isoOptions() << "\n";
  std::cout << camera.exposureCompensationOptions() << "\n";
  camera.disable();
}

TEST_F(RealCamera, ShowsLiveViewAndHowFast) {
  CameraResource camera;
  auto sensor = camera.find<PhCameraSensor>("Live View");
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return sensor->frameCount() > 0; }))
      << camera.status().message;
  const uint64_t first = sensor->frameCount();
  const auto start = std::chrono::steady_clock::now();
  std::this_thread::sleep_for(std::chrono::seconds(4));
  const double seconds =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
          .count();
  const auto frame = sensor->latest();
  ASSERT_TRUE(frame && frame->image);
  std::cout << frame->image->width() << "x" << frame->image->height() << " at "
            << (sensor->frameCount() - first) / seconds << " fps\n";
  EXPECT_GT(sensor->frameCount() - first, 4u);
  camera.disable();
}

TEST_F(RealCamera, TakesAPictureWithLiveViewOnAndLiveViewContinues) {
  CameraResource camera;
  camera.setSaveDirectory(_dir.string());
  auto sensor = camera.find<PhCameraSensor>("Live View");
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return sensor->frameCount() > 0; }))
      << camera.status().message;

  auto access = camera.findService<PhStillCameraAccess>();
  std::string focusError;
  std::cout << "autofocus: "
            << (access->autofocus(focusError) ? "ok" : focusError) << "\n";

  const auto start = std::chrono::steady_clock::now();
  const auto result = access->capture();
  std::cout << "capture took "
            << std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                             start)
                   .count()
            << " s: " << (result.ok ? "ok" : result.error) << "\n";
  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_GE(result.paths.size(), 1u);
  for (const auto &path : result.paths)
    std::cout << path << " " << fs::file_size(path) << " bytes\n";
  if (result.image)
    std::cout << result.image->width() << "x" << result.image->height() << "\n";

  const uint64_t after = sensor->frameCount();
  EXPECT_TRUE(waitFor([&] { return sensor->frameCount() > after + 3; }))
      << "live view did not come back";
  camera.disable();
}

// ⚠️ Setting a control makes the body report a change, which reads the list and
// comes back. The asset's value goes once, live view carries on, and the body
// is left as it was found.
TEST_F(RealCamera, HoldsASettingWithoutFightingItself) {
  CameraResource camera;
  auto sensor = camera.find<PhCameraSensor>("Live View");
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return sensor->frameCount() > 0; }))
      << camera.status().message;

  auto controls = camera.controls();
  auto iso = std::ranges::find(controls, std::string(PhStillControl::kIso),
                               &PhStillCameraControl::name);
  ASSERT_NE(iso, controls.end());
  const std::string original = iso->value;
  const std::string other = original == "400" ? "800" : "400";

  camera.setIso(other);
  auto current = [&] {
    auto now = camera.controls();
    auto it = std::ranges::find(now, std::string(PhStillControl::kIso),
                                &PhStillCameraControl::name);
    return it == now.end() ? std::string() : it->value;
  };
  EXPECT_TRUE(waitFor([&] { return current() == other; }));

  const uint64_t before = sensor->frameCount();
  std::this_thread::sleep_for(std::chrono::seconds(4));
  EXPECT_EQ(current(), other);
  std::cout << (sensor->frameCount() - before) / 4.0
            << " fps while holding it\n";
  EXPECT_GT(sensor->frameCount() - before, 12u);

  camera.setIso("");
  EXPECT_TRUE(camera.setControl(PhStillControl::kIso, original));
  camera.disable();
}
