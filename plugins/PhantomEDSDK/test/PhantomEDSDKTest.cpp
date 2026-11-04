#include "PhEdsdkCamera.hpp"
#include "PhEdsdkHost.hpp"
#include "PhEdsdkValues.hpp"
#include "PhFakeEdsdk.hpp"
#include <EDSDK.h>
#include <PhStillCameraResource.hpp>
#include <chrono>
#include <filesystem>
#include <functional>
#include <gtest/gtest.h>
#include <thread>

namespace {

namespace fs = std::filesystem;
using PhFakeEdsdk::with;

bool waitFor(const std::function<bool()> &condition,
             std::chrono::milliseconds limit = std::chrono::seconds(5)) {
  const auto end = std::chrono::steady_clock::now() + limit;
  while (std::chrono::steady_clock::now() < end) {
    if (condition())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return condition();
}

uint32_t property(uint32_t id) {
  uint32_t value = 0;
  with([&](PhFakeEdsdk::State &s) { value = s.properties[id]; });
  return value;
}

class Fixture : public ::testing::Test {
protected:
  void SetUp() override { PhFakeEdsdk::reset(); }

  // What every test holds to, whatever it did: one thread, nothing left open.
  void TearDown() override {
    PhEdsdkHost::instance().shutdown();
    with([](PhFakeEdsdk::State &s) {
      EXPECT_EQ(s.wrongThreadCalls, 0);
      EXPECT_EQ(s.sessionsOpened, s.sessionsClosed);
      EXPECT_EQ(s.sdkStarts, s.sdkTerminates);
      EXPECT_FALSE(s.shutterHeld) << "the button was left pressed";
    });
    EXPECT_EQ(PhFakeEdsdk::liveObjects(), 0) << "a reference was not released";
  }
};

std::unique_ptr<PhEdsdkCamera> openFirst(std::string &error) {
  auto cameras = PhEdsdkCamera::list();
  if (cameras.empty()) {
    error = "nothing listed";
    return nullptr;
  }
  return PhEdsdkCamera::open(cameras[0].id, error);
}

class CameraResource : public PhStillCameraResource {
public:
  ~CameraResource() override { stopCamera(); }

protected:
  std::vector<PhStillCameraInfo> listCameras() const override {
    return PhEdsdkCamera::list();
  }
  std::unique_ptr<PhStillCamera> openCamera(const PhStillCameraInfo &camera,
                                            std::string &error) override {
    return PhEdsdkCamera::open(camera.id, error);
  }
};

} // namespace

TEST(PhEdsdkValues, SpeakTheWordsTheOtherSdkDoes) {
  using K = PhEdsdkValueKind;
  EXPECT_EQ(phEdsdkValueText(K::Iso, 0x00), "Auto");
  EXPECT_EQ(phEdsdkValueText(K::Iso, 0x48), "100");
  EXPECT_EQ(phEdsdkValueText(K::Iso, 0x78), "6400");
  EXPECT_EQ(phEdsdkValueText(K::Aperture, 0x30), "5.6");
  EXPECT_EQ(phEdsdkValueText(K::Aperture, 0x38), "8");
  EXPECT_EQ(phEdsdkValueText(K::Aperture, 0xff), "auto");
  EXPECT_EQ(phEdsdkValueText(K::ShutterSpeed, 0x70), "1/125");
  EXPECT_EQ(phEdsdkValueText(K::ShutterSpeed, 0x40), "0.5");
  EXPECT_EQ(phEdsdkValueText(K::ShutterSpeed, 0x10), "30");
  EXPECT_EQ(phEdsdkValueText(K::ShutterSpeed, 0x0c), "bulb");
  EXPECT_EQ(phEdsdkValueText(K::WhiteBalance, 8), "Shade");
  EXPECT_EQ(phEdsdkValueText(K::AeMode, 3), "M");
  EXPECT_EQ(phEdsdkValueText(K::Number, 75), "75");
  // Unnamed still lists and chooses.
  EXPECT_EQ(phEdsdkValueText(K::Iso, 0x12), "0x12");
}

TEST(PhEdsdkValues, CompensationCountsInThirdsAndHalves) {
  using K = PhEdsdkValueKind;
  EXPECT_EQ(phEdsdkValueText(K::ExposureCompensation, 0x00), "0");
  EXPECT_EQ(phEdsdkValueText(K::ExposureCompensation, 0x03), "+1/3");
  EXPECT_EQ(phEdsdkValueText(K::ExposureCompensation, 0x04), "+1/2");
  EXPECT_EQ(phEdsdkValueText(K::ExposureCompensation, 0x05), "+2/3");
  EXPECT_EQ(phEdsdkValueText(K::ExposureCompensation, 0x08), "+1");
  EXPECT_EQ(phEdsdkValueText(K::ExposureCompensation, 0x0b), "+1 1/3");
  EXPECT_EQ(phEdsdkValueText(K::ExposureCompensation, 0xfd), "-1/3");
  EXPECT_EQ(phEdsdkValueText(K::ExposureCompensation, 0xfb), "-2/3");
  EXPECT_EQ(phEdsdkValueText(K::ExposureCompensation, 0xf8), "-1");
  EXPECT_EQ(phEdsdkValueText(K::ExposureCompensation, 0xdb), "-4 2/3");
  EXPECT_EQ(phEdsdkValueText(K::ExposureCompensation, 0xd8), "-5");
}

TEST(PhEdsdkValues, ImageQualityAndHowManyFilesItMakes) {
  EXPECT_EQ(phEdsdkFilesPerShot(0x0013ff0f), 1); // L JPEG Fine
  EXPECT_EQ(phEdsdkFilesPerShot(0x0064ff0f), 1); // RAW
  EXPECT_EQ(phEdsdkFilesPerShot(0x00640013), 2); // RAW + L JPEG Fine
  using K = PhEdsdkValueKind;
  EXPECT_EQ(phEdsdkValueText(K::ImageQuality, 0x0013ff0f), "L JPEG Fine");
  EXPECT_EQ(phEdsdkValueText(K::ImageQuality, 0x0064ff0f), "RAW");
  EXPECT_EQ(phEdsdkValueText(K::ImageQuality, 0x00640013),
            "RAW + L JPEG Fine");
}

TEST(PhEdsdkValues, AnErrorIsWords) {
  EXPECT_EQ(phEdsdkErrorText(EDS_ERR_TAKE_PICTURE_AF_NG),
            "The camera could not focus");
  EXPECT_EQ(phEdsdkErrorText(EDS_ERR_COMM_DISCONNECTED),
            "The camera was disconnected");
  EXPECT_EQ(phEdsdkErrorText(0x12345), "EDSDK error 0x00012345");
}

TEST_F(Fixture, ListsWithoutASessionAndTheIdStartsWithTheModel) {
  const auto cameras = PhEdsdkCamera::list();
  ASSERT_EQ(cameras.size(), 1u);
  EXPECT_EQ(cameras[0].name, "Canon EOS 100D");
  EXPECT_TRUE(cameras[0].id.starts_with(cameras[0].name));
  with([](PhFakeEdsdk::State &s) { EXPECT_EQ(s.sessionsOpened, 0); });
}

TEST_F(Fixture, OpensASessionAndClosesItWithItsHandlersGone) {
  std::string error;
  auto camera = openFirst(error);
  ASSERT_TRUE(camera) << error;
  with([](PhFakeEdsdk::State &s) { EXPECT_EQ(s.sessionsOpened, 1); });
  camera.reset();
  with([](PhFakeEdsdk::State &s) {
    EXPECT_EQ(s.sessionsClosed, 1);
    // Before the object they point at is gone.
    EXPECT_TRUE(s.handlersCleared);
  });
}

TEST_F(Fixture, ACameraThatIsNotThereSaysSo) {
  std::string error;
  EXPECT_FALSE(PhEdsdkCamera::open("Canon EOS 100D@elsewhere", error));
  EXPECT_FALSE(error.empty());
}

TEST(PhEdsdkHost, AnSdkThatWillNotStartSaysWhy) {
  PhFakeEdsdk::reset();
  with([](PhFakeEdsdk::State &s) { s.startRefused = true; });
  std::string error;
  EXPECT_FALSE(PhEdsdkCamera::open("anything", error));
  EXPECT_NE(error.find("would not start"), std::string::npos) << error;
  EXPECT_TRUE(PhEdsdkCamera::list().empty());
  PhEdsdkHost::instance().shutdown();
}

TEST_F(Fixture, StartsAgainAfterShutdown) {
  EXPECT_EQ(PhEdsdkCamera::list().size(), 1u);
  PhEdsdkHost::instance().shutdown();
  EXPECT_EQ(PhEdsdkCamera::list().size(), 1u);
  with([](PhFakeEdsdk::State &s) { EXPECT_EQ(s.sdkStarts, 2); });
}

TEST_F(Fixture, LiveViewTurnsOnWhatItNeedsAndWaitsWhenNotReady) {
  std::string error;
  auto camera = openFirst(error);
  ASSERT_TRUE(camera) << error;
  std::vector<uint8_t> jpeg;

  // Not started: the picture is not ready, which is not a failure.
  EXPECT_EQ(camera->grabLiveView(jpeg, error), PhStillGrab::NotReady);

  ASSERT_TRUE(camera->setLiveView(true, error)) << error;
  EXPECT_EQ(property(kEdsPropID_Evf_Mode), 1u);
  // On top of the body's own screen, not instead of it.
  EXPECT_EQ(property(kEdsPropID_Evf_OutputDevice),
            kEdsEvfOutputDevice_TFT | kEdsEvfOutputDevice_PC);

  with([](PhFakeEdsdk::State &s) { s.notReadyFrames = 2; });
  EXPECT_EQ(camera->grabLiveView(jpeg, error), PhStillGrab::NotReady);
  EXPECT_EQ(camera->grabLiveView(jpeg, error), PhStillGrab::NotReady);
  EXPECT_EQ(camera->grabLiveView(jpeg, error), PhStillGrab::Frame);
  EXPECT_EQ(jpeg.size(), 5u);

  ASSERT_TRUE(camera->setLiveView(false, error));
  EXPECT_EQ(property(kEdsPropID_Evf_OutputDevice), kEdsEvfOutputDevice_TFT);
}

TEST_F(Fixture, AShotSaysThereIsRoomPressesLetsGoAndFinishesTheDownload) {
  std::string error;
  auto camera = openFirst(error);
  ASSERT_TRUE(camera) << error;
  std::vector<PhStillPhoto> photos;
  ASSERT_TRUE(camera->capture(false, photos, error)) << error;
  ASSERT_EQ(photos.size(), 1u);
  EXPECT_EQ(photos[0].fileName, "IMG_0001.JPG");
  EXPECT_EQ(photos[0].data.size(), 6u);
  with([](PhFakeEdsdk::State &s) {
    EXPECT_TRUE(s.capacitySet);
    EXPECT_EQ(s.shutterPresses, 1);
    EXPECT_EQ(s.shutterReleases, 1);
    // Or the body takes no more.
    EXPECT_EQ(s.downloadsCompleted, 1);
  });
  // A press on the body afterwards goes to its card, not to nobody.
  EXPECT_EQ(property(kEdsPropID_SaveTo), kEdsSaveTo_Camera);
}

TEST_F(Fixture, RawAndJpegAreOneShotOfTwoFiles) {
  with([](PhFakeEdsdk::State &s) {
    s.properties[kEdsPropID_ImageQuality] = 0x00640013;
  });
  std::string error;
  auto camera = openFirst(error);
  ASSERT_TRUE(camera) << error;
  std::vector<PhStillPhoto> photos;
  ASSERT_TRUE(camera->capture(false, photos, error)) << error;
  ASSERT_EQ(photos.size(), 2u);
  EXPECT_EQ(photos[0].fileName, "IMG_0001.CR2");
  EXPECT_EQ(photos[1].fileName, "IMG_0001.JPG");
}

TEST_F(Fixture, FocusThatFailsSaysSoAndStillLetsGo) {
  with([](PhFakeEdsdk::State &s) {
    s.shutterError = EDS_ERR_TAKE_PICTURE_AF_NG;
  });
  std::string error;
  auto camera = openFirst(error);
  ASSERT_TRUE(camera) << error;
  std::vector<PhStillPhoto> photos;
  error.clear();
  EXPECT_FALSE(camera->capture(false, photos, error));
  EXPECT_EQ(error, "The camera could not focus");
  with([](PhFakeEdsdk::State &s) { EXPECT_FALSE(s.shutterHeld); });
  EXPECT_EQ(property(kEdsPropID_SaveTo), kEdsSaveTo_Camera);
}

TEST_F(Fixture, AnErrorFromTheBodyAfterThePressEndsTheWait) {
  with([](PhFakeEdsdk::State &s) {
    s.captureErrorEvent = EDS_ERR_TAKE_PICTURE_CARD_PROTECT_NG;
  });
  std::string error;
  auto camera = openFirst(error);
  ASSERT_TRUE(camera) << error;
  std::vector<PhStillPhoto> photos;
  const auto start = std::chrono::steady_clock::now();
  EXPECT_FALSE(camera->capture(true, photos, error));
  EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(5));
  EXPECT_NE(error.find("write protected"), std::string::npos) << error;
}

TEST_F(Fixture, ABodyThatGoesAwayDuringAnExposureEndsTheWait) {
  with([](PhFakeEdsdk::State &s) { s.silentShot = true; });
  std::string error;
  auto camera = openFirst(error);
  ASSERT_TRUE(camera) << error;
  std::thread pull([] {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    PhFakeEdsdk::pushShutdown();
  });
  std::vector<PhStillPhoto> photos;
  const auto start = std::chrono::steady_clock::now();
  EXPECT_FALSE(camera->capture(false, photos, error));
  pull.join();
  EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(5));
  EXPECT_EQ(error, "The camera was disconnected");
}

TEST_F(Fixture, BusyIsAskedAgain) {
  with([](PhFakeEdsdk::State &s) { s.busyAnswers = 3; });
  std::string error;
  auto camera = openFirst(error);
  ASSERT_TRUE(camera) << error;
  ASSERT_TRUE(camera->setLiveView(true, error)) << error;
  EXPECT_EQ(property(kEdsPropID_Evf_Mode), 1u);
}

TEST_F(Fixture, ListsTheBodysSettingsInCommonWordsAndSendsItsCodes) {
  std::string error;
  auto camera = openFirst(error);
  ASSERT_TRUE(camera) << error;
  const auto controls = camera->controls();
  auto find = [&](const std::string &name) {
    return std::ranges::find(controls, name, &PhStillCameraControl::name);
  };
  auto shutter = find(PhStillControl::kShutterSpeed);
  ASSERT_NE(shutter, controls.end());
  EXPECT_EQ(shutter->value, "1/125");
  EXPECT_EQ(shutter->choices,
            (std::vector<std::string>{"1/30", "1/125", "1"}));
  EXPECT_FALSE(shutter->readOnly);

  auto stops = find(PhStillControl::kExposureCompensation);
  ASSERT_NE(stops, controls.end());
  EXPECT_EQ(stops->choices,
            (std::vector<std::string>{"-2/3", "0", "+1/3"}));

  auto mode = find("aeMode");
  ASSERT_NE(mode, controls.end());
  EXPECT_EQ(mode->value, "M");
  EXPECT_TRUE(mode->readOnly);
  EXPECT_NE(find("productName"), controls.end());
  EXPECT_NE(find("lensName"), controls.end());

  ASSERT_TRUE(camera->setControl(PhStillControl::kShutterSpeed, "1/30", error))
      << error;
  EXPECT_EQ(property(kEdsPropID_Tv), 0x60u);
  ASSERT_TRUE(
      camera->setControl(PhStillControl::kExposureCompensation, "-2/3", error));
  EXPECT_EQ(property(kEdsPropID_ExposureCompensation), 0xfbu);

  EXPECT_FALSE(camera->setControl(PhStillControl::kIso, "999", error));
  EXPECT_NE(error.find("999"), std::string::npos);
  EXPECT_FALSE(camera->setControl("aeMode", "P", error));
  EXPECT_FALSE(camera->setControl("nothing", "1", error));
}

TEST_F(Fixture, TheDialIsNoticedAndTheLiveViewsOwnChangesAreNot) {
  std::string error;
  auto camera = openFirst(error);
  ASSERT_TRUE(camera) << error;
  bool changed = false;
  ASSERT_TRUE(camera->poll(changed, error));

  PhFakeEdsdk::pushPropertyChanged(kEdsPropID_Evf_ZoomPosition);
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  ASSERT_TRUE(camera->poll(changed, error));
  EXPECT_FALSE(changed);

  PhFakeEdsdk::pushPropertyChanged(kEdsPropID_AEMode);
  EXPECT_TRUE(waitFor([&] {
    camera->poll(changed, error);
    return changed;
  }));
  // Once per change.
  ASSERT_TRUE(camera->poll(changed, error));
  EXPECT_FALSE(changed);
}

TEST_F(Fixture, TheBodysSleepIsPutOff) {
  std::string error;
  auto camera = openFirst(error);
  ASSERT_TRUE(camera) << error;
  PhFakeEdsdk::pushWillSoonShutDown();
  EXPECT_TRUE(waitFor([] {
    int extended = 0;
    with([&](PhFakeEdsdk::State &s) { extended = s.extended; });
    return extended == 1;
  }));
}

TEST_F(Fixture, ThroughTheAssetALiveViewAShotAndBackAfterAnUnplug) {
  const fs::path directory =
      fs::temp_directory_path() / "PhantomEDSDKTest" / "saved";
  fs::remove_all(directory);
  CameraResource camera;
  camera.setSaveDirectory(directory.string());
  camera.setIso("400");
  auto sensor = camera.find<PhCameraSensor>("Live View");
  camera.enable();
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }))
      << camera.getStatus();
  EXPECT_TRUE(waitFor([] { return property(kEdsPropID_ISOSpeed) == 0x58; }));
  EXPECT_EQ(camera.getIso(), "400");

  // Not a decodable picture, so nothing is published, but it did not fail.
  EXPECT_TRUE(waitFor([] {
    return property(kEdsPropID_Evf_OutputDevice) & kEdsEvfOutputDevice_PC;
  }));

  auto access = camera.findService<PhStillCameraAccess>();
  const auto result = access->capture();
  ASSERT_TRUE(result.ok) << result.error;
  ASSERT_EQ(result.paths.size(), 1u);
  EXPECT_TRUE(fs::exists(result.paths[0]));

  std::string focusError;
  EXPECT_TRUE(access->autofocus(focusError)) << focusError;
  with([](PhFakeEdsdk::State &s) {
    EXPECT_EQ(s.focusStarts, 1);
    EXPECT_EQ(s.focusStops, 1); // through live view, which it was in
  });

  // The body goes; its session is closed; it comes back.
  PhFakeEdsdk::pushShutdown();
  ASSERT_TRUE(waitFor([&] { return !camera.isStreaming(); }));
  ASSERT_TRUE(waitFor([&] { return camera.isStreaming(); }));
  with([](PhFakeEdsdk::State &s) { EXPECT_EQ(s.sessionsOpened, 2); });

  camera.disable();
  EXPECT_FALSE(camera.isStreaming());
  (void)sensor;
}
