#include <PhEngine.hpp>
#include <core/PhColorSpace.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <core/PhLightCurve.hpp>
#include <core/PhYuvConversion.hpp>
#include <device/sensor/PhSensors.hpp>
#include <media/PhMediaPlayback.hpp>
#include <media/PhMediaPlayer.hpp>
#include <media/PhMediaService.hpp>
#include <media/PhMediaSource.hpp>
#include <media/PhVideoReading.hpp>
#include <os/PhFilePath.hpp>
#include <render/PhPictureColorSpace.hpp>
#include <resource/device/PhVideoInputResource.hpp>
#include <resource/media/PhMovieResource.hpp>
#include <video/PhVideoFrame.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "../PhTestMovies.hpp"
#include "../PhTestProviders.hpp"
#include <gtest/gtest.h>

// Movies and live inputs whose colour space is said by the person, not by the
// file or the signal.
namespace {

namespace fs = std::filesystem;

// A log of the kind cameras have: a straight line by black, which goes on under
// no light at all, mid grey about 0.4 up, and 60 times white at the top.
float logToLight(float signal) {
  constexpr float kCut = 0.1f;
  const auto curve = [](float v) {
    return (std::exp2(v * 14.0f) - 8.0f) / 270.0f;
  };
  const float slope = 14.0f * std::log(2.0f) * std::exp2(kCut * 14.0f) / 270.0f;
  return signal < kCut ? curve(kCut) + (signal - kCut) * slope : curve(signal);
}

PhRgbF widerToBt709(const PhRgbF &rgb) {
  return phConvertPrimaries(rgb, PhColorPrimaries::BT2020,
                            PhColorPrimaries::BT709);
}

PhRgbF logLight(const PhRgbF &signal) {
  return widerToBt709(
      {logToLight(signal.r), logToLight(signal.g), logToLight(signal.b)});
}

PhColorConversion conversion(std::function<PhRgbF(const PhRgbF &)> of) {
  return [of = std::move(of)](float *rgba, size_t pixels) {
    for (size_t i = 0; i < pixels; ++i, rgba += 4) {
      const PhRgbF light = of({rgba[0], rgba[1], rgba[2]});
      rgba[0] = light.r;
      rgba[1] = light.g;
      rgba[2] = light.b;
      rgba[3] = 99.0f;
    }
  };
}

// Knows "Log", as above and `gain` times as bright, and "Display", which no
// curve and matrix make.
class LogColor : public PhColorTransformProvider {
public:
  std::atomic<uint64_t> number{1};
  std::atomic<float> gain{1.0f};

  std::string name() const override { return "Logger"; }
  uint64_t revision() const override { return number; }
  std::vector<std::string> displays() const override { return {}; }
  std::vector<std::string> views(const std::string &, bool) const override {
    return {};
  }
  std::vector<std::string> looks() const override { return {}; }
  bool bakeView(const PhViewTransformRequest &, PhBakedViewTransform &,
                std::string &) override {
    return false;
  }
  std::vector<std::string> colorSpaces() const override {
    return {"Log", "Display"};
  }
  PhColorConversion toLight(const std::string &space,
                            std::string &error) override {
    if (space == "Log")
      return conversion([by = gain.load()](const PhRgbF &signal) {
        const PhRgbF light = logLight(signal);
        return PhRgbF{light.r * by, light.g * by, light.b * by};
      });
    if (space == "Display")
      return conversion([](const PhRgbF &signal) {
        return phSignalToLinear(
            signal, {PhColorPrimaries::BT2020, PhColorTransfer::Hlg});
      });
    error = "There is no " + space + ".";
    return {};
  }
};

// A capture card with one grey on it, in UYVY at video range, which it makes
// into RGBA for whoever does not take that.
class Card : public PhMediaSource {
public:
  static constexpr uint8_t kLuma = 110;
  bool accept = false;
  uint64_t count = 0;
  PhVideoFrame latest;

  bool open() override { return true; }
  void close() override {}
  bool isOpen() const override { return true; }
  uint64_t frameCount() const override { return count; }
  PhVideoFrame acquireFrame() override { return latest; }
  void setAcceptCompressedVideo(bool to) override { accept = to; }

  void show(std::shared_ptr<PhImage> image) {
    latest = phVideoFrameFromImage(std::move(image), 2.5);
    latest.sequence = ++count;
    latest.captureTimeNs = 1234;
    latest.timecode = PhTimecode(1, 2, 3, 4, PhFrameRate::Fps_25);
  }
  void push() {
    auto image = std::make_shared<PhImage>(4, 2, PhPixelFormat::UYVY);
    for (size_t i = 0; i < image->totalBytes(); ++i)
      image->data()[i] = i % 2 ? kLuma : 128;
    image->setYuvEncoding({PhYuvMatrix::BT709, false});
    if (!accept) {
      auto rgba = std::make_shared<PhImage>(4, 2, PhPixelFormat::RGBA8);
      ASSERT_TRUE(phConvertYuvImage(*image, *rgba));
      image = std::move(rgba);
    }
    show(std::move(image));
  }
};

class CardInput : public PhVideoInputResource {
public:
  explicit CardInput(std::shared_ptr<Card> card) {
    setServices({std::make_shared<PhMediaService>([card = std::move(card)] {
      return std::static_pointer_cast<PhMediaSource>(card);
    })});
  }
};

// One that is read through a sensor, as a webcam is.
class SensorInput : public PhVideoInputResource {
public:
  std::shared_ptr<PhCameraSensor> color =
      std::make_shared<PhCameraSensor>("Color");
  SensorInput() { setSensors({color}); }
};

// The green an SDR output shows for the log's signal.
float shownFor(float signal) {
  return phLinearToSignal(phToneMapToSdr(logLight({signal, signal, signal})),
                          {})
             .g *
         255.0f;
}

class PhMovieColorSpaceTest : public ::testing::Test {
protected:
  fs::path dir = fs::temp_directory_path() / "PhMovieColorSpaceTest";
  std::shared_ptr<LogColor> color = std::make_shared<LogColor>();
  PhTestProviders providers;

  void SetUp() override {
    fs::create_directories(dir);
    providers.add<PhColorTransformProvider>(color);
  }
  void TearDown() override {
    std::error_code ignored;
    fs::remove_all(dir, ignored);
  }
};

} // namespace

// Every colour, not only those the curve was made from.
TEST_F(PhMovieColorSpaceTest, ALogIsACurveAndAMatrix) {
  std::string error;
  const auto curve = phLightCurveOf(conversion(logLight), error);
  ASSERT_TRUE(curve) << error;
  std::mt19937 random(7);
  std::uniform_real_distribution<float> any(0.0f, 1.0f);
  for (int i = 0; i < 20000; ++i) {
    const PhRgbF signal{any(random), any(random), any(random)};
    const PhRgbF wanted = logLight(signal), got = (*curve)(signal);
    const float bright = std::max(
        {std::abs(wanted.r), std::abs(wanted.g), std::abs(wanted.b), 0.01f});
    ASSERT_NEAR(got.r, wanted.r, bright * 1e-4f);
    ASSERT_NEAR(got.g, wanted.g, bright * 1e-4f);
    ASSERT_NEAR(got.b, wanted.b, bright * 1e-4f);
  }
  // Black and what is under it, and past the ends.
  EXPECT_NEAR((*curve)({0, 0, 0}).g, logToLight(0.0f), 1e-5f);
  EXPECT_LT((*curve)({0, 0, 0}).g, 0.0f);
  EXPECT_FLOAT_EQ((*curve)({2, 2, 2}).g, (*curve)({1, 1, 1}).g);
}

TEST_F(PhMovieColorSpaceTest, WhatIsNotIsRefused) {
  std::string error;
  EXPECT_FALSE(phLightCurveOf({}, error));
  EXPECT_FALSE(error.empty());
  error.clear();
  // HLG on its display: how bright a channel is depends on the others.
  EXPECT_FALSE(phLightCurveOf(color->toLight("Display", error), error));
  EXPECT_NE(error.find("matrix"), std::string::npos) << error;
  // A matrix, then a curve.
  EXPECT_FALSE(phLightCurveOf(conversion([](const PhRgbF &signal) {
                                const PhRgbF first = widerToBt709(signal);
                                return PhRgbF{logToLight(first.r),
                                              logToLight(first.g),
                                              logToLight(first.b)};
                              }),
                              error));
  EXPECT_FALSE(phLightCurveOf(conversion([](const PhRgbF &signal) {
                                return PhRgbF{1.0f / signal.r, 0.0f, 0.0f};
                              }),
                              error));
  // A channel of its own for each is still one curve a channel.
  EXPECT_TRUE(phLightCurveOf(conversion([](const PhRgbF &signal) {
                               return PhRgbF{signal.r, signal.g * signal.g,
                                             0.0f};
                             }),
                             error))
      << error;
}

// A pixel reader gets the picture an SDR output shows of that light.
TEST_F(PhMovieColorSpaceTest, PixelReadersGetItTonedDown) {
  std::string error;
  const auto curve = phLightCurveOf(conversion(logLight), error);
  ASSERT_TRUE(curve) << error;
  for (const PhColor &signal :
       {PhColor(0.4f, 0.4f, 0.4f, 0.5f), PhColor(0.8f, 0.3f, 0.2f, 1.0f),
        PhColor(0.0f, 0.0f, 0.0f, 1.0f), PhColor(1.0f, 1.0f, 1.0f, 0.0f)}) {
    const auto stored = PhImage::createSolid(4, 4, signal);
    const uint8_t *p = stored->data();
    const PhRgbF sdr = phLinearToSignal(
        phToneMapToSdr(logLight({p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f})),
        {});
    const auto image = PhImage::reread(stored, {}, curve);
    EXPECT_FALSE(PhImageOps::needsExpansion(*stored));
    ASSERT_TRUE(PhImageOps::needsExpansion(*image));
    const auto shown = PhImageOps::convert(*image, PhPixelFormat::RGBA8);
    ASSERT_TRUE(shown);
    EXPECT_NEAR(shown->data()[0], sdr.r * 255.0f, 1.0f);
    EXPECT_NEAR(shown->data()[1], sdr.g * 255.0f, 1.0f);
    EXPECT_NEAR(shown->data()[2], sdr.b * 255.0f, 1.0f);
    EXPECT_EQ(shown->data()[3], p[3]);
  }
}

TEST_F(PhMovieColorSpaceTest, ARereadPictureSharesItsPixels) {
  auto image = std::make_shared<PhImage>(4, 4, PhPixelFormat::NV12);
  image->setYuvEncoding({PhYuvMatrix::BT601, false});
  const uint8_t *pixels = image->data();
  auto curve = std::make_shared<PhLightCurve>();
  const std::weak_ptr<PhImage> original = image;
  const auto same = PhImage::reread(image, {PhYuvMatrix::BT709, true}, curve);
  EXPECT_FALSE(image->lightCurve()) << "the one it came from is untouched";
  EXPECT_EQ(image->yuvEncoding().matrix, PhYuvMatrix::BT601);
  image.reset();
  EXPECT_FALSE(original.expired()) << "a pool would hand its buffer out again";
  EXPECT_TRUE(same->isValid());
  EXPECT_EQ(same->data(), pixels);
  EXPECT_EQ(same->totalBytes(), 24u);
  EXPECT_EQ(same->lightCurve(), curve);
  EXPECT_TRUE(same->yuvEncoding().fullRange);
}

TEST_F(PhMovieColorSpaceTest, AMovieSaysWhatCameOfItsSpace) {
  PhMovieResource movie;
  EXPECT_FALSE(movie.usesColorManagement());
  EXPECT_EQ(movie.colorSpaceOptions(), "\tAs the file says\nLog\nDisplay");
  movie.load();
  EXPECT_EQ(movie.status().severity, PhSeverity::Info);

  movie.setColorSpace("Log");
  EXPECT_TRUE(movie.usesColorManagement());
  movie.edited();
  EXPECT_EQ(movie.status().severity, PhSeverity::Ok);
  EXPECT_NE(movie.status().message.find("Logger"), std::string::npos);

  movie.setColorSpace("Display");
  movie.edited();
  EXPECT_EQ(movie.status().severity, PhSeverity::Warning);
  EXPECT_NE(movie.status().message.find("as its file says"), std::string::npos)
      << movie.status().message;

  movie.setColorSpace("Unheard of");
  movie.edited();
  EXPECT_NE(movie.status().message.find("There is no Unheard of."),
            std::string::npos);

  movie.setColorSpace("Log");
  providers.remove<PhColorTransformProvider>("Logger");
  movie.edited();
  EXPECT_NE(movie.status().message.find("OpenColorIO"), std::string::npos)
      << movie.status().message;
}

// What is playing follows, a paused picture too, and the picture there was is
// left to whoever holds it.
TEST_F(PhMovieColorSpaceTest, AMoviePlayingFollows) {
  constexpr int kLuma = 110;
  PhMovieResource movie;
  const fs::path path = dir / "grey.mp4";
  if (!PhTestMovies::write(path, PhTestMovies::grey(kLuma)))
    GTEST_SKIP() << "no encoder to make a test movie";
  movie.setSourcePath(PhFilePath::toUtf8(path));
  movie.load();
  const auto source = movie.openSource();
  source->setAcceptCompressedVideo(true);
  if (!source->open())
    GTEST_SKIP() << "no decoder for the test movie";
  const auto until = [&](const std::function<bool()> &there) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!there() && std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  };
  until([&] { return source->acquireFrame().isValid(); });
  const auto asFiled = source->acquireFrame().image;
  ASSERT_TRUE(asFiled);
  EXPECT_FALSE(asFiled->lightCurve());
  if (!phIsYuvFormat(asFiled->format()))
    GTEST_SKIP() << "the decoder here hands out no YUV";
  EXPECT_FALSE(asFiled->yuvEncoding().fullRange);
  // An encoder may round it to a code beside it (Windows' own to the second),
  // which is more than three apart once it is a log that is undone.
  const int luma = asFiled->data()[0];
  EXPECT_NEAR(luma, kLuma, 2);
  const uint64_t count = source->frameCount();
  source->acquireFrame();
  EXPECT_EQ(source->frameCount(), count) << "it is not playing";

  movie.setColorSpace("Log");
  movie.edited();
  const auto logged = source->acquireFrame().image;
  EXPECT_GT(source->frameCount(), count);
  ASSERT_TRUE(logged && logged->lightCurve());
  EXPECT_EQ(logged->data(), asFiled->data()) << "nothing is copied";
  EXPECT_FALSE(asFiled->lightCurve());
  const uint64_t loggedCount = source->frameCount();
  EXPECT_EQ(source->acquireFrame().image, logged);
  EXPECT_EQ(source->frameCount(), loggedCount);

  movie.setLevels(PhVideoLevels::Full);
  const auto full = source->acquireFrame().image;
  EXPECT_GT(source->frameCount(), loggedCount);
  ASSERT_TRUE(full);
  EXPECT_TRUE(full->yuvEncoding().fullRange);
  EXPECT_EQ(full->lightCurve(), logged->lightCurve());

  // Another configuration.
  color->gain = 2.0f;
  ++color->number;
  movie.edited();
  const auto brighter = source->acquireFrame().image;
  ASSERT_TRUE(brighter && brighter->lightCurve());
  const PhRgbF grey{0.4f, 0.4f, 0.4f};
  EXPECT_NEAR((*brighter->lightCurve())(grey).g,
              2.0f * (*logged->lightCurve())(grey).g, 1e-3f);

  movie.setColorSpace("");
  movie.setLevels(PhVideoLevels::Auto);
  movie.edited();
  EXPECT_EQ(source->acquireFrame().image, asFiled);
  source->close();

  // From the first picture, for one that reads pixels: converted as it is
  // decoded.
  movie.setColorSpace("Log");
  movie.setLevels(PhVideoLevels::Full);
  const auto reader = movie.openSource();
  ASSERT_TRUE(reader->open());
  until([&] { return reader->acquireFrame().isValid(); });
  const auto pixels = reader->acquireFrame().image;
  ASSERT_TRUE(pixels);
  ASSERT_EQ(pixels->format(), PhPixelFormat::RGBA8);
  EXPECT_FALSE(pixels->lightCurve());
  const float signal = luma / 255.0f;
  const PhRgbF light = logLight({signal, signal, signal});
  const PhRgbF sdr = phLinearToSignal(
      phToneMapToSdr({light.r * 2.0f, light.g * 2.0f, light.b * 2.0f}), {});
  EXPECT_NEAR(pixels->data()[1], sdr.g * 255.0f, 3.0f)
      << "of a luma of " << luma;
  reader->close();
}

// What a person took for the signal is undone where all codes were in use.
TEST_F(PhMovieColorSpaceTest, ACurveForWhatWasSpreadOut) {
  std::string error;
  const auto curve = phLightCurveOf(conversion(logLight), error);
  ASSERT_TRUE(curve) << error;
  const PhLightCurve expanded = curve->ofExpanded();
  for (const float code : {20.0f, 60.0f, 110.0f, 180.0f, 230.0f}) {
    const float full = code / 255.0f, spread = (code - 16.0f) / 219.0f;
    const PhRgbF wanted = (*curve)({full, full, full});
    EXPECT_NEAR(expanded({spread, spread, spread}).g, wanted.g,
                std::abs(wanted.g) * 1e-3f + 1e-4f)
        << code;
  }
  EXPECT_TRUE(PhLightCurve{}.ofExpanded().entries.empty());
}

TEST_F(PhMovieColorSpaceTest, ALiveInputIsReadAsItWasTold) {
  const auto card = std::make_shared<Card>();
  const auto input = std::make_shared<CardInput>(card);
  EXPECT_FALSE(input->usesColorManagement());
  EXPECT_EQ(input->colorSpaceOptions(), "\tAs the signal says\nLog\nDisplay");
  PhMediaPlayback playback;
  ASSERT_TRUE(playback.setSource(std::static_pointer_cast<PhResource>(input)));
  playback.setActive(true);
  card->push();
  const auto asSent = playback.acquire().image;
  ASSERT_EQ(asSent, card->latest.image) << "nothing is done to it";
  ASSERT_EQ(asSent->format(), PhPixelFormat::UYVY);
  const uint64_t count = playback.frameCount();

  // No other picture comes, and what is shown changes all the same.
  input->setColorSpace("Log");
  EXPECT_TRUE(input->usesColorManagement());
  input->edited();
  EXPECT_EQ(input->colorStatus().severity, PhSeverity::Ok);
  const PhVideoFrame logged = playback.acquire();
  EXPECT_GT(playback.frameCount(), count);
  ASSERT_TRUE(logged.image && logged.image->lightCurve());
  EXPECT_EQ(logged.image->data(), asSent->data()) << "nothing is copied";
  EXPECT_FALSE(asSent->lightCurve()) << "the card's own is left alone";
  EXPECT_EQ(logged.sequence, 1u);
  EXPECT_EQ(logged.captureTimeNs, 1234);
  EXPECT_DOUBLE_EQ(logged.ptsSec, 2.5);
  ASSERT_TRUE(logged.timecode);
  EXPECT_EQ(logged.timecode->seconds(), 3);
  const uint64_t loggedCount = playback.frameCount();
  EXPECT_EQ(playback.acquire().image, logged.image);
  EXPECT_EQ(playback.frameCount(), loggedCount);

  input->setLevels(PhVideoLevels::Full);
  const auto full = playback.acquire().image;
  EXPECT_GT(playback.frameCount(), loggedCount);
  EXPECT_TRUE(full->yuvEncoding().fullRange);
  EXPECT_FALSE(asSent->yuvEncoding().fullRange);

  card->push();
  const uint64_t before = playback.frameCount();
  EXPECT_NE(playback.acquire().image->data(), asSent->data());
  EXPECT_EQ(playback.frameCount(), before);

  // One that cannot be used leaves it as the signal says.
  input->setLevels(PhVideoLevels::Auto);
  input->setColorSpace("Display");
  input->edited();
  EXPECT_EQ(input->colorStatus().severity, PhSeverity::Warning);
  EXPECT_NE(input->colorStatus().message.find("as its signal says"),
            std::string::npos)
      << input->colorStatus().message;
  EXPECT_EQ(playback.acquire().image, card->latest.image);
  EXPECT_GT(playback.frameCount(), before);
  playback.setActive(false);
}

// The card gives everyone the same picture, and each input says its own of it.
TEST_F(PhMovieColorSpaceTest, InputsThatShareACaptureDoNotShareTheirSettings) {
  const auto card = std::make_shared<Card>();
  const auto plain = std::make_shared<CardInput>(card);
  const auto log = std::make_shared<CardInput>(card);
  log->setColorSpace("Log");
  log->setLevels(PhVideoLevels::Full);
  PhMediaPlayback texture, reader, logReader;
  reader.setAcceptCompressedVideo(false);
  logReader.setAcceptCompressedVideo(false);
  texture.setSource(std::static_pointer_cast<PhResource>(plain));
  logReader.setSource(std::static_pointer_cast<PhResource>(log));
  texture.setActive(true);
  logReader.setActive(true);
  card->push(); // before anyone said that the codes are wanted as they are
  EXPECT_FALSE(card->accept);
  logReader.acquire();
  EXPECT_TRUE(card->accept);
  card->push();
  EXPECT_EQ(texture.acquire().image, card->latest.image);

  // Pixels, of the codes as they were sent.
  const auto pixels = logReader.acquire().image;
  ASSERT_TRUE(pixels);
  ASSERT_EQ(pixels->format(), PhPixelFormat::RGBA8);
  EXPECT_FALSE(pixels->lightCurve());
  EXPECT_NEAR(pixels->data()[1], shownFor(Card::kLuma / 255.0f), 1.0f);
  EXPECT_EQ(logReader.acquire().image, pixels) << "converted once";

  // Another reader comes and has the card convert; the log is back at once.
  reader.setSource(std::static_pointer_cast<PhResource>(plain));
  reader.setActive(true);
  EXPECT_FALSE(card->accept);
  logReader.acquire();
  EXPECT_TRUE(card->accept);

  // Without the log it is as it was before.
  log->setColorSpace("");
  log->setLevels(PhVideoLevels::Auto);
  log->edited();
  logReader.acquire();
  EXPECT_FALSE(card->accept);
  for (PhMediaPlayback *one : {&texture, &reader, &logReader})
    one->setActive(false);
}

// RGB that somebody made of the codes: a webcam's, NDI's.
TEST_F(PhMovieColorSpaceTest, AnInputOfRgbIsReadToo) {
  const auto input = std::make_shared<SensorInput>();
  input->setColorSpace("Log");
  PhMediaPlayback playback;
  playback.setAcceptCompressedVideo(false);
  playback.setSource(std::static_pointer_cast<PhResource>(input));
  playback.setActive(true);
  constexpr float kCode = 110.0f;
  const uint8_t spread =
      static_cast<uint8_t>(std::lround((kCode - 16.0f) / 219.0f * 255.0f));
  const auto sent = std::make_shared<PhImage>(4, 2, PhPixelFormat::RGBA8);
  std::fill_n(sent->data(), sent->totalBytes(), spread);
  PhCameraFrame frame;
  frame.image = sent;
  input->color->publish(std::move(frame));

  auto shown = playback.acquire().image;
  ASSERT_TRUE(shown);
  EXPECT_NEAR(shown->data()[1], shownFor(spread / 255.0f), 1.0f);
  input->setLevels(PhVideoLevels::Full);
  shown = playback.acquire().image;
  EXPECT_NEAR(shown->data()[1], shownFor(kCode / 255.0f), 1.0f);
  // Whoever reads the sensor has it as it came.
  EXPECT_EQ(input->color->latest()->image, sent);
  EXPECT_FALSE(sent->lightCurve());
  playback.setActive(false);
}