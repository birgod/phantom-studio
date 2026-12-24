#include <PhEngine.hpp>
#include <asset/PhAsset.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhColorSpace.hpp>
#include <core/PhImage.hpp>
#include <core/PhProvided.hpp>
#include <math/PhHalf.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhProjectExport.hpp>
#include <render/PhPictureColorSpace.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <PhProject.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "../PhTestProviders.hpp"
#include <gtest/gtest.h>

// Pictures whose colour space is said by the person, not by the file.
namespace {

namespace fs = std::filesystem;

// Knows one space, "Swapped": red and blue the other way round, and `gain`
// times as bright.
class SwappedColor : public PhColorTransformProvider {
public:
  std::atomic<uint64_t> number{1};
  std::atomic<float> gain{2.0f};
  std::atomic<int> asked{0};

  std::string name() const override { return "Swapper"; }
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
  std::vector<std::string> colorSpaces() const override { return {"Swapped"}; }
  PhColorConversion toLight(const std::string &space,
                            std::string &error) override {
    ++asked;
    if (space != "Swapped") {
      error = "There is no " + space + ".";
      return {};
    }
    return [by = gain.load()](float *rgba, size_t pixels) {
      for (size_t i = 0; i < pixels; ++i, rgba += 4) {
        const float red = rgba[0];
        rgba[0] = rgba[2] * by;
        rgba[1] *= by;
        rgba[2] = red * by;
        rgba[3] = 99.0f; // said to be nobody's business
      }
    };
  }
};

std::array<float, 4> at(const PhImage &image, int x, int y) {
  std::array<uint16_t, 4> halves{};
  if (image.format() == PhPixelFormat::RGBA16F)
    std::memcpy(halves.data(),
                image.data() + (size_t(y) * image.width() + x) * 8, 8);
  return {phHalfToFloat(halves[0]), phHalfToFloat(halves[1]),
          phHalfToFloat(halves[2]), phHalfToFloat(halves[3])};
}

void expectNear(const std::array<float, 4> &pixel,
                const std::array<float, 4> &wanted, const std::string &what) {
  for (size_t c = 0; c < 4; ++c)
    EXPECT_NEAR(pixel[c], wanted[c], 1e-3f) << what << ", channel " << c;
}

class PhPictureColorSpaceTest : public ::testing::Test {
protected:
  fs::path dir = fs::temp_directory_path() / "PhPictureColorSpaceTest";
  std::shared_ptr<SwappedColor> color = std::make_shared<SwappedColor>();
  PhTestProviders providers;

  void SetUp() override {
    fs::remove_all(dir);
    fs::create_directories(dir);
    providers.add<PhColorTransformProvider>(color);
  }
  void TearDown() override {
    std::error_code ignored;
    fs::remove_all(dir, ignored);
  }

  // (1, 0.2, 0) all over.
  std::string png(const char *name = "picture.png") {
    const std::string path = PhFilePath::toUtf8(dir / name);
    EXPECT_TRUE(PhWriteImage(
        path, *PhImage::createSolid(6, 4, PhColor(1.0f, 0.2f, 0.0f, 1.0f))));
    return path;
  }
};

} // namespace

TEST_F(PhPictureColorSpaceTest, EveryPixelIsConvertedAndItsAlphaKept) {
  constexpr int kWidth = 701, kHeight = 611; // enough for several threads
  PhImage picture(kWidth, kHeight, PhPixelFormat::RGBA8);
  uint8_t *to = picture.data();
  for (int y = 0; y < kHeight; ++y)
    for (int x = 0; x < kWidth; ++x, to += 4) {
      to[0] = uint8_t(x);
      to[1] = uint8_t(y);
      to[2] = uint8_t(x + y);
      to[3] = uint8_t(x * 3);
    }
  std::string error;
  const auto light =
      phPictureToLight(picture, color->toLight("Swapped", error));
  ASSERT_TRUE(light);
  ASSERT_EQ(light->format(), PhPixelFormat::RGBA16F);
  EXPECT_EQ(light->colorSpace().transfer, PhColorTransfer::Linear);
  for (int y = 0; y < kHeight; ++y)
    for (int x = 0; x < kWidth; ++x) {
      const auto pixel = at(*light, x, y);
      ASSERT_NEAR(pixel[0], uint8_t(x + y) / 255.0f * 2.0f, 1e-3f) << x << y;
      ASSERT_NEAR(pixel[1], uint8_t(y) / 255.0f * 2.0f, 1e-3f) << x << y;
      ASSERT_NEAR(pixel[2], uint8_t(x) / 255.0f * 2.0f, 1e-3f) << x << y;
      ASSERT_NEAR(pixel[3], uint8_t(x * 3) / 255.0f, 1e-3f) << x << y;
    }
}

TEST_F(PhPictureColorSpaceTest, PixelsOfEveryPlainKindAreTaken) {
  std::string error;
  const auto swap = color->toLight("Swapped", error);
  PhImage grey(1, 1, PhPixelFormat::R8);
  grey.data()[0] = 51;
  auto light = phPictureToLight(grey, swap);
  ASSERT_TRUE(light);
  expectNear(at(*light, 0, 0), {0.4f, 0.4f, 0.4f, 1.0f}, "grey");

  PhImage exact(1, 1, PhPixelFormat::RGBA32F);
  // Beyond what a half holds, and no number at all.
  const float values[4] = {1e9f, std::numeric_limits<float>::quiet_NaN(), 0.25f,
                           0.5f};
  std::memcpy(exact.data(), values, sizeof(values));
  light = phPictureToLight(exact, swap);
  ASSERT_TRUE(light);
  EXPECT_EQ(at(*light, 0, 0), (std::array{0.5f, 0.0f, 65504.0f, 0.5f}));

  EXPECT_FALSE(phPictureToLight(PhImage(4, 4, PhPixelFormat::NV12), swap));
  EXPECT_FALSE(phPictureToLight(grey, {}));
}

TEST_F(PhPictureColorSpaceTest, ATextureHasTheLightItsFileStandsFor) {
  PhImageTextureResource texture;
  texture.setSourcePath(png());
  EXPECT_FALSE(texture.usesColorManagement());
  texture.load();
  ASSERT_TRUE(texture.image());
  EXPECT_EQ(texture.image()->format(), PhPixelFormat::RGBA8);
  EXPECT_EQ(color->asked, 0) << "nothing to convert";

  EXPECT_EQ(texture.colorSpaceOptions(), "\tAs the file says\nSwapped");
  texture.setColorSpace("Swapped");
  EXPECT_TRUE(texture.usesColorManagement());
  const auto before = texture.image();
  texture.edited();
  ASSERT_NE(texture.image(), before);
  ASSERT_EQ(texture.image()->format(), PhPixelFormat::RGBA16F);
  expectNear(at(*texture.image(), 5, 3), {0.0f, 0.4f, 2.0f, 1.0f}, "swapped");
  EXPECT_EQ(texture.status().severity, PhSeverity::Ok);
  EXPECT_NE(texture.status().message.find("Swapped"), std::string::npos);

  // An edit of something else leaves the picture there is.
  const auto light = texture.image();
  texture.setWrapU(PhTextureWrap::ClampToEdge);
  texture.edited();
  EXPECT_EQ(texture.image(), light);

  texture.setColorSpace("");
  texture.edited();
  EXPECT_EQ(texture.image()->format(), PhPixelFormat::RGBA8);
}

// Saying so, rather than showing nothing.
TEST_F(PhPictureColorSpaceTest, WithoutTheSpaceThePictureIsAsItsFileSays) {
  PhImageTextureResource texture;
  texture.setSourcePath(png());
  texture.setColorSpace("Unheard of");
  texture.load();
  ASSERT_TRUE(texture.image());
  EXPECT_EQ(texture.image()->format(), PhPixelFormat::RGBA8);
  EXPECT_EQ(texture.status().severity, PhSeverity::Warning);
  EXPECT_NE(texture.status().message.find("There is no Unheard of."),
            std::string::npos)
      << texture.status().message;

  providers.remove<PhColorTransformProvider>("Swapper");
  texture.setColorSpace("Swapped");
  texture.edited();
  EXPECT_EQ(texture.image()->format(), PhPixelFormat::RGBA8);
  EXPECT_EQ(texture.status().severity, PhSeverity::Warning);
  EXPECT_NE(texture.status().message.find("OpenColorIO"), std::string::npos);
  EXPECT_EQ(texture.colorSpaceOptions(), "\tAs the file says");

  texture.setSourcePath(PhFilePath::toUtf8(dir / "none.png"));
  texture.edited();
  EXPECT_EQ(texture.status().severity, PhSeverity::Error);
}

// Another configuration, or a plugin turned on or off: read again by itself.
TEST_F(PhPictureColorSpaceTest, AnotherConfigurationHasItReadAgain) {
  PhResourceServer server;
  server.initialize();
  const auto make = [&](const std::string &id, const std::string &space) {
    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setSourcePath(png((id + ".png").c_str()));
    texture->setColorSpace(space);
    server.createInternal(id, [&] { return texture; });
    return texture;
  };
  const auto swapped = make("swapped", "Swapped");
  const auto plain = make("plain", "");
  ASSERT_TRUE(server.waitForLoads(std::chrono::seconds(10)));
  server.processQueuedReloads();
  const auto first = swapped->image();
  const auto untouched = plain->image();
  ASSERT_TRUE(first && untouched);
  expectNear(at(*first, 0, 0), {0.0f, 0.4f, 2.0f, 1.0f}, "at first");
  server.processQueuedReloads();
  EXPECT_EQ(swapped->image(), first);

  color->gain = 4.0f;
  ++color->number;
  server.processQueuedReloads();
  ASSERT_TRUE(server.waitForLoads(std::chrono::seconds(10)));
  expectNear(at(*swapped->image(), 0, 0), {0.0f, 0.8f, 4.0f, 1.0f}, "then");
  EXPECT_EQ(plain->image(), untouched);

  providers.remove<PhColorTransformProvider>("Swapper");
  server.processQueuedReloads();
  ASSERT_TRUE(server.waitForLoads(std::chrono::seconds(10)));
  EXPECT_EQ(swapped->image()->format(), PhPixelFormat::RGBA8);
  providers.add<PhColorTransformProvider>(color);
  server.processQueuedReloads();
  ASSERT_TRUE(server.waitForLoads(std::chrono::seconds(10)));
  EXPECT_EQ(swapped->image()->format(), PhPixelFormat::RGBA16F);
  server.finalize();
}

// The plugin that knows the colour space goes with the project.
TEST_F(PhPictureColorSpaceTest, AnExportNeedsWhoeverKnowsTheSpace) {
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize());
  {
    // As a plugin's initialize() adds one, and over a real one there may be.
    const PhProvided::Scope plugin("test.color");
    providers.add<PhColorTransformProvider>(color);
  }
  PhTestProviders::server().setDefault("color", "Swapper");
  ASSERT_TRUE(PhProject::create(PhFilePath::toUtf8(dir / "show"), "Show"));
  ASSERT_TRUE(
      engine.openProject(PhFilePath::toUtf8(dir / "show" / "phantom.toml")));
  const std::string source = png();
  const auto asset = [&](const char *name, const char *space) {
    PhAsset made;
    made.id = name;
    made.typeName = "ImageTextureResource";
    made.mode = PhAssetMode::Reference;
    made.source = source;
    made.overrides = PhArchive::object({{"colorSpace", space}});
    EXPECT_TRUE(made.save(PhFilePath::toUtf8(dir / "show" / "assets" /
                                             (std::string(name) + ".asset"))));
  };
  const auto said = [] {
    const PhExportReport report = phPlanExport();
    std::string all;
    for (const auto *lines : {&report.errors, &report.warnings})
      for (const auto &line : *lines)
        all += line + "\n";
    return all;
  };
  asset("Plain", "");
  EXPECT_EQ(said().find("test.color"), std::string::npos) << said();
  asset("Log", "Swapped");
  EXPECT_NE(said().find("test.color is needed"), std::string::npos) << said();
  EXPECT_NE(said().find("Log.asset"), std::string::npos) << said();
  engine.closeProject();
  engine.finalize();
}
