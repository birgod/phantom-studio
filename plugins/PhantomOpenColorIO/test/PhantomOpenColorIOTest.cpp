#include <codec/PhCodecs.hpp>
#include <core/PhColorSpace.hpp>
#include <core/PhLightCurve.hpp>
#include <os/PhFilePath.hpp>
#include <render/PhColorLut.hpp>
#include <render/PhPictureColorSpace.hpp>
#include "PhOpenColorIOLutCodec.hpp"
#include "PhOpenColorIOProvider.hpp"
#include "PhOpenColorIOSettings.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace OCIO = OCIO_NAMESPACE;

namespace {

constexpr const char *kSdr = "Gamma 2.2 Rec.709 - Display";
constexpr const char *kHdr = "Rec.2100-PQ - Display";

// A colour configuration of a project's own: its light is Rec.709, said only by
// the roles that tell configurations' colours apart, and it names a table by
// its search path.
constexpr const char *kOwnConfig = R"(ocio_profile_version: 2
search_path: luts
roles:
  default: Light
  scene_linear: Light
  aces_interchange: Aces
  cie_xyz_d65_interchange: Xyz
displays:
  Office:
    - !<View> {name: Halved, colorspace: Halved}
    - !<View> {name: Plain, colorspace: Light, looks: Dark}
looks:
  - !<Look>
    name: Dark
    process_space: Light
    transform: !<CDLTransform> {slope: [0.5, 0.5, 0.5]}
  - !<Look>
    name: Red
    process_space: Light
    transform: !<CDLTransform> {slope: [1, 0, 0]}
display_colorspaces:
  - !<ColorSpace>
    name: Xyz
colorspaces:
  - !<ColorSpace>
    name: Aces
  - !<ColorSpace>
    name: Light
    encoding: scene-linear
    to_scene_reference: !<MatrixTransform> {matrix: [0.439632981919491, 0.382988698151554, 0.177378319928955, 0, 0.0897764429588424, 0.813439428748981, 0.0967841282921771, 0, 0.0175411703831727, 0.111546553302387, 0.87091227631444, 0, 0, 0, 0, 1]}
  - !<ColorSpace>
    name: Halved
    from_scene_reference: !<GroupTransform>
      children:
        - !<ColorSpaceTransform> {src: Aces, dst: Light}
        - !<FileTransform> {src: half.cube}
)";

std::string cube(int size, float scale) {
  std::string text = "LUT_3D_SIZE " + std::to_string(size) + "\n";
  const float step = scale / static_cast<float>(size - 1);
  for (int b = 0; b < size; ++b)
    for (int g = 0; g < size; ++g)
      for (int r = 0; r < size; ++r)
        text += std::to_string(r * step) + " " + std::to_string(g * step) +
                " " + std::to_string(b * step) + "\n";
  return text;
}

void write(const std::filesystem::path &path, const std::string &text) {
  std::filesystem::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
}

// A folder with a name that is not ASCII, as a user's may be.
class OwnConfig : public ::testing::Test {
protected:
  std::filesystem::path dir =
      std::filesystem::temp_directory_path() / u8"PhantomOpenColorIO 色の設定";
  std::filesystem::path file = dir / u8"見た目.ocio";
  void SetUp() override {
    std::filesystem::remove_all(dir);
    write(file, kOwnConfig);
    write(dir / "luts" / "half.cube", cube(2, 0.5f));
  }
  void TearDown() override {
    std::error_code ignored;
    std::filesystem::remove_all(dir, ignored);
  }
};

PhBakedViewTransform bake(PhOpenColorIOProvider &provider,
                          const PhViewTransformRequest &request) {
  PhBakedViewTransform baked;
  std::string error;
  EXPECT_TRUE(provider.bakeView(request, baked, error)) << error;
  return baked;
}

PhColor grey(float light) { return PhColor(light, light, light); }

bool decode(const std::string &text, std::string_view ext, PhColorLut &out,
            std::string &error) {
  return PhOpenColorIOLutCodec().decode(
      reinterpret_cast<const uint8_t *>(text.data()), text.size(), ext, out,
      error);
}

} // namespace

// ── Views
// ─────────────────────────────────────────────────────────────────────

TEST(PhOpenColorIOProviderTest, TheDefaultIsAcesOnWhatTheEngineDrawsIn) {
  PhOpenColorIOProvider provider;
  const auto displays = provider.displays();
  EXPECT_NE(std::ranges::find(displays, kSdr), displays.end());
  EXPECT_NE(std::ranges::find(displays, kHdr), displays.end());

  const auto sdr = bake(provider, {});
  EXPECT_EQ(sdr.display, kSdr);
  EXPECT_NE(sdr.view.find("ACES 2"), std::string::npos) << sdr.view;
  EXPECT_NE(sdr.view.find("SDR"), std::string::npos) << sdr.view;
  EXPECT_EQ(sdr.output, PhColorSpace{});
  EXPECT_EQ(sdr.lut.size(), 65);
  EXPECT_EQ(sdr.lut.input(), PhColorLutInput::Pq);
  EXPECT_EQ(provider.views("", false), provider.views(kSdr, false));

  const auto hdr = bake(provider, {.hdr = true});
  EXPECT_EQ(hdr.display, kHdr);
  EXPECT_NE(hdr.view.find("HDR"), std::string::npos) << hdr.view;
  EXPECT_EQ(hdr.output.transfer, PhColorTransfer::Pq);
  EXPECT_EQ(hdr.output.primaries, PhColorPrimaries::BT2020);
  EXPECT_EQ(provider.views("", true), provider.views(kHdr, true));
}

// The published behaviour of ACES 2: mid grey at 10 cd/m2 of SDR's 100, and
// about 15 of an HDR display's 1000.
TEST(PhOpenColorIOProviderTest, MidGreyIsWhereAcesPutsIt) {
  PhOpenColorIOProvider provider;
  const PhColor sdr = bake(provider, {}).lut.sample(grey(0.18f));
  EXPECT_NEAR(std::pow(sdr.r, 2.2f) * 100.0f, 10.0f, 0.3f);
  EXPECT_NEAR(sdr.r, sdr.g, 2e-3f);
  EXPECT_NEAR(sdr.g, sdr.b, 2e-3f);
  const PhColor hdr = bake(provider, {.hdr = true}).lut.sample(grey(0.18f));
  EXPECT_NEAR(phPqToNits(hdr.g), 15.0f, 1.0f);
}

// What a table costs in accuracy, against the library working out each colour.
TEST(PhOpenColorIOProviderTest, TheTableIsCloseToTheViewItself) {
  PhOpenColorIOProvider provider;
  const auto baked = bake(provider, {});
  const auto exact =
      OCIO::Config::CreateFromBuiltinConfig(
          PhOpenColorIOProvider::kDefaultConfig)
          ->getProcessor("lin_rec709_scene", baked.display.c_str(),
                         baked.view.c_str(), OCIO::TRANSFORM_DIR_FORWARD)
          ->getDefaultCPUProcessor();
  std::mt19937 random(1);
  std::uniform_real_distribution<float> any(0.0f, 1.0f);
  std::vector<float> errors;
  for (int i = 0; i < 20000; ++i) {
    const float bright = std::exp2(-9.0f + 13.0f * any(random));
    float rgb[3] = {bright * any(random), bright * any(random),
                    bright * any(random)};
    const PhColor got = baked.lut.sample(PhColor(rgb[0], rgb[1], rgb[2]));
    exact->applyRGB(rgb);
    errors.push_back(
        255.0f * std::max({std::abs(got.r - rgb[0]), std::abs(got.g - rgb[1]),
                           std::abs(got.b - rgb[2])}));
  }
  std::ranges::sort(errors);
  EXPECT_LT(errors[errors.size() / 2], 0.25f) << "in 8-bit steps";
  EXPECT_LT(errors[errors.size() * 99 / 100], 1.0f);
}

// Whichever HDR signal the display takes, the table's is PQ on BT.2020; the
// view on it is the same light.
TEST(PhOpenColorIOProviderTest, EveryHdrDisplayComesAsPq) {
  PhOpenColorIOProvider provider;
  const std::string view = "ACES 2.0 - HDR 1000 nits (P3 D65)";
  const PhColor want =
      bake(provider, {.display = kHdr, .view = view}).lut.sample(grey(0.5f));
  for (const char *display :
       {"Rec.2100-HLG - Display", "ST2084-P3-D65 - Display"}) {
    const auto views = provider.views(display, true);
    ASSERT_NE(std::ranges::find(views, view), views.end()) << display;
    const auto baked = bake(provider, {.display = display, .view = view});
    EXPECT_EQ(baked.output.transfer, PhColorTransfer::Pq) << display;
    const PhColor got = baked.lut.sample(grey(0.5f));
    EXPECT_NEAR(got.r, want.r, 2e-3f) << display;
    EXPECT_NEAR(got.g, want.g, 2e-3f) << display;
    EXPECT_NEAR(got.b, want.b, 2e-3f) << display;
  }
}

TEST(PhOpenColorIOProviderTest, WhatIsNotThereIsSaid) {
  PhOpenColorIOProvider provider;
  PhBakedViewTransform baked;
  std::string error;
  EXPECT_FALSE(provider.bakeView({.display = "Cinema"}, baked, error));
  EXPECT_NE(error.find("Cinema"), std::string::npos) << error;
  EXPECT_FALSE(provider.bakeView({.view = "Sepia"}, baked, error));
  EXPECT_NE(error.find("Sepia"), std::string::npos) << error;
  EXPECT_FALSE(provider.bakeView({.look = "Faded"}, baked, error));
  EXPECT_NE(error.find("Faded"), std::string::npos) << error;

  const uint64_t before = provider.revision();
  provider.setConfiguration("", "C:/nowhere/at/all.ocio");
  EXPECT_NE(provider.revision(), before);
  EXPECT_TRUE(provider.displays().empty());
  EXPECT_FALSE(provider.bakeView({}, baked, error));
  EXPECT_NE(error.find("all.ocio"), std::string::npos) << error;

  provider.setConfiguration("cg-config-v2.2.0_aces-v1.3_ocio-v2.4", "");
  EXPECT_NE(bake(provider, {}).view.find("ACES 1.0"), std::string::npos);
}

TEST(PhOpenColorIOProviderTest, TheSettingsOfferEveryBuiltInConfiguration) {
  const auto configs = PhOpenColorIOProvider::builtinConfigs();
  EXPECT_NE(std::ranges::find(configs, PhOpenColorIOProvider::kDefaultConfig),
            configs.end());
  const std::string options = PhOpenColorIOSettings().builtinConfigOptions();
  EXPECT_TRUE(options.starts_with("\tDefault"));
  EXPECT_EQ(std::ranges::count(options, '\n'),
            static_cast<ptrdiff_t>(configs.size()));
}

TEST_F(OwnConfig, AProjectsOwnConfiguration) {
  PhOpenColorIOProvider provider;
  provider.setConfiguration("", PhFilePath::toUtf8(file));
  EXPECT_EQ(provider.displays(), std::vector<std::string>{"Office"});
  EXPECT_EQ(provider.views("", false),
            (std::vector<std::string>{"Halved", "Plain"}));
  EXPECT_EQ(provider.looks(), (std::vector<std::string>{"Dark", "Red"}));

  // Through the table beside it.
  const auto halved = bake(provider, {});
  EXPECT_EQ(halved.view, "Halved");
  PhColor got = halved.lut.sample(PhColor(0.8f, 0.4f, 0.1f));
  EXPECT_NEAR(got.r, 0.4f, 5e-3f);
  EXPECT_NEAR(got.g, 0.2f, 5e-3f);
  EXPECT_NEAR(got.b, 0.05f, 5e-3f);

  // A view's own look, and another in its place.
  got = bake(provider, {.view = "Plain"}).lut.sample(grey(0.6f));
  EXPECT_NEAR(got.r, 0.3f, 5e-3f);
  EXPECT_NEAR(got.g, 0.3f, 5e-3f);
  got = bake(provider, {.view = "Plain", .look = "Red"}).lut.sample(grey(0.6f));
  EXPECT_NEAR(got.r, 0.6f, 5e-3f);
  EXPECT_NEAR(got.g, 0.0f, 5e-3f);
}

TEST_F(OwnConfig, AnArchiveOfOne) {
  const auto archive = dir / u8"まとめ.ocioz";
  const auto source = OCIO::Config::CreateFromBuiltinConfig(
                          "cg-config-v2.2.0_aces-v1.3_ocio-v2.4")
                          ->createEditableCopy();
  source->setWorkingDir(PhFilePath::toUtf8(dir).c_str());
  std::ofstream stream(archive, std::ios::binary);
  source->archive(stream);
  stream.close();
  ASSERT_GT(std::filesystem::file_size(archive), 0u);

  PhOpenColorIOProvider provider;
  provider.setConfiguration("", PhFilePath::toUtf8(archive));
  EXPECT_NE(bake(provider, {}).view.find("ACES 1.0"), std::string::npos);
}

// ── Lookup table files
// ─────────────────────────────────────────────────────────────────────

TEST(PhOpenColorIOLutCodecTest, A3dTableIsTakenEntryForEntry) {
  PhColorLut lut;
  std::string error;
  ASSERT_TRUE(decode(cube(5, 0.5f), "cube", lut, error)) << error;
  EXPECT_EQ(lut.size(), 5);
  EXPECT_EQ(lut.input(), PhColorLutInput::Signal);
  EXPECT_NEAR(lut.entry(4, 2, 0).r, 0.5f, 1e-5f);
  EXPECT_NEAR(lut.entry(4, 2, 0).g, 0.25f, 1e-5f);

  std::string spi = "SPILUT 1.0\n3 3\n2 2 2\n";
  for (int i = 0; i < 8; ++i) {
    const int r = i & 1, g = (i >> 1) & 1, b = (i >> 2) & 1;
    // Red and blue change places.
    spi += std::to_string(r) + " " + std::to_string(g) + " " +
           std::to_string(b) + " " + std::to_string(b) + " " +
           std::to_string(g) + " " + std::to_string(r) + "\n";
  }
  ASSERT_TRUE(decode(spi, "spi3d", lut, error)) << error;
  EXPECT_EQ(lut.size(), 2);
  EXPECT_NEAR(lut.sample(PhColor(1.0f, 0.5f, 0.0f)).b, 1.0f, 1e-5f);
  EXPECT_NEAR(lut.sample(PhColor(1.0f, 0.5f, 0.0f)).r, 0.0f, 1e-5f);
}

// The engine's own codec refuses these and hands them on.
TEST(PhOpenColorIOLutCodecTest, ACurveIsWorkedOutOnAGrid) {
  const std::string curve = "LUT_1D_SIZE 3\n0 0 0\n0.25 0.5 0.75\n1 1 1\n";
  PhColorLut lut;
  std::string error;
  auto *codec =
      PhDecodeColorLut(reinterpret_cast<const uint8_t *>(curve.data()),
                       curve.size(), lut, "cube", &error);
  ASSERT_NE(codec, nullptr) << error;
  EXPECT_STREQ(codec->name(), "opencolorio");
  EXPECT_EQ(lut.size(), 65);
  const PhColor got = lut.sample(grey(0.5f));
  EXPECT_NEAR(got.r, 0.25f, 1e-4f);
  EXPECT_NEAR(got.g, 0.5f, 1e-4f);
  EXPECT_NEAR(got.b, 0.75f, 1e-4f);
}

TEST(PhOpenColorIOLutCodecTest, ColourCorrections) {
  const std::string correction =
      "<ColorCorrection id=\"one\"><SOPNode><Slope>0.5 1 1</Slope>"
      "<Offset>0 0.1 0</Offset><Power>1 1 2</Power></SOPNode>"
      "<SatNode><Saturation>1</Saturation></SatNode></ColorCorrection>";
  PhColorLut lut;
  std::string error;
  for (const auto &[ext, text] :
       {std::pair<const char *, std::string>{
            "ccc", "<ColorCorrectionCollection>" + correction +
                       "</ColorCorrectionCollection>"},
        {"cdl", "<ColorDecisionList><ColorDecision>" + correction +
                    "</ColorDecision></ColorDecisionList>"}}) {
    ASSERT_TRUE(decode(text, ext, lut, error)) << ext << ": " << error;
    const PhColor got = lut.sample(grey(0.5f));
    EXPECT_NEAR(got.r, 0.25f, 1e-3f) << ext;
    EXPECT_NEAR(got.g, 0.6f, 1e-3f) << ext;
    EXPECT_NEAR(got.b, 0.25f, 1e-3f) << ext;
  }

  const std::string clf =
      "<?xml version=\"1.0\"?><ProcessList id=\"a\" "
      "compCLFversion=\"3\"><Matrix inBitDepth=\"32f\" outBitDepth=\"32f\">"
      "<Array dim=\"3 3\">0 0 1 0 1 0 1 0 0</Array></Matrix></ProcessList>";
  ASSERT_TRUE(decode(clf, "clf", lut, error)) << error;
  EXPECT_NEAR(lut.sample(PhColor(0.9f, 0.4f, 0.1f)).r, 0.1f, 1e-4f);
}

TEST(PhOpenColorIOLutCodecTest, WhatItCannotReadLeavesTheTable) {
  PhColorLut lut = PhColorLut::identity(4);
  std::string error;
  for (const char *ext : {"3dl", "clf", "spi3d", "cube"}) {
    error.clear();
    EXPECT_FALSE(decode("nothing of the kind", ext, lut, error)) << ext;
    EXPECT_FALSE(error.empty()) << ext;
    EXPECT_EQ(error.find('\n'), std::string::npos) << error;
  }
  EXPECT_EQ(lut.size(), 4);
}

// Asked again under another content, it is not the table read before.
TEST(PhOpenColorIOLutCodecTest, AFileThatChangedIsReadAnew) {
  PhColorLut lut;
  std::string error;
  ASSERT_TRUE(decode(cube(2, 1.0f), "cube", lut, error)) << error;
  EXPECT_NEAR(lut.entry(1, 1, 1).r, 1.0f, 1e-5f);
  ASSERT_TRUE(decode(cube(2, 0.25f), "cube", lut, error)) << error;
  EXPECT_NEAR(lut.entry(1, 1, 1).r, 0.25f, 1e-5f);
}

// ── Pictures
// ──────────────────────────────────────────────────────────────────

namespace {

using Pixel = std::array<float, 4>;

Pixel lightOf(PhOpenColorIOProvider &provider, const std::string &space,
              Pixel pixel) {
  std::string error;
  const auto convert = provider.toLight(space, error);
  EXPECT_TRUE(convert) << space << ": " << error;
  if (convert)
    convert(pixel.data(), 1);
  return pixel;
}

} // namespace

// Mid grey is where each camera's maker puts it, and white stays white.
TEST(PhOpenColorIOPictureTest, ACamerasLogBecomesLight) {
  PhOpenColorIOProvider provider;
  for (const auto &[space, code] : {std::pair{"ARRI LogC3 (EI800)", 0.391f},
                                    std::pair{"ARRI LogC4", 0.2784f},
                                    std::pair{"S-Log3 S-Gamut3.Cine", 0.4106f},
                                    std::pair{"V-Log V-Gamut", 0.4233f}}) {
    const Pixel grey = lightOf(provider, space, {code, code, code, 0.25f});
    for (int c = 0; c < 3; ++c)
      EXPECT_NEAR(grey[c], 0.18f, 1e-3f) << space;
  }
  const Pixel white = lightOf(provider, "ACEScg", {1, 1, 1, 1});
  for (int c = 0; c < 3; ++c)
    EXPECT_NEAR(white[c], 1.0f, 1e-4f);
}

// What a movie is played by is the conversion itself, for every camera there
// is, down to the saturated colours a 3D table gets wrong.
TEST(PhOpenColorIOPictureTest, EveryCamerasLogIsACurveAndAMatrix) {
  PhOpenColorIOProvider provider;
  std::mt19937 random(3);
  std::uniform_real_distribution<float> any(0.0f, 1.0f);
  std::vector<float> signals(20000 * 4);
  std::ranges::generate(signals, [&] { return any(random); });
  int cameras = 0;
  for (const auto &space : provider.colorSpaces()) {
    // "Apple Log 2", "ARRI LogC4", "V-Log V-Gamut", "Log3G10 REDWideGamutRGB".
    const bool log = space.find("Log") != std::string::npos ||
                     space.starts_with("BMDFilm") ||
                     space.starts_with("DaVinci Intermediate");
    if (!log)
      continue;
    ++cameras;
    std::string error;
    const auto exact = provider.toLight(space, error);
    ASSERT_TRUE(exact) << space << ": " << error;
    const auto curve = phLightCurveOf(exact, error);
    ASSERT_TRUE(curve) << space << ": " << error;
    std::vector<float> light = signals;
    exact(light.data(), light.size() / 4);
    float worst = 0.0f;
    for (size_t i = 0; i < light.size(); i += 4) {
      const PhRgbF got = (*curve)({signals[i], signals[i + 1], signals[i + 2]});
      const float bright = std::max({std::abs(light[i]), std::abs(light[i + 1]),
                                     std::abs(light[i + 2]), 0.05f});
      worst = std::max({worst, std::abs(got.r - light[i]) / bright,
                        std::abs(got.g - light[i + 1]) / bright,
                        std::abs(got.b - light[i + 2]) / bright});
    }
    // Apple Log's, below its black: there it starts as a square root, which
    // no straight line follows from the first code to the next.
    EXPECT_LT(worst, space.starts_with("Apple") ? 0.02f : 0.002f) << space;
  }
  EXPECT_GE(cameras, 14);

  std::string error;
  for (const char *space : {"ADX10", "Rec.2100-HLG - Display"})
    EXPECT_FALSE(phLightCurveOf(provider.toLight(space, error), error))
        << space;
}

// The same colours whether a file says it is ACEScg or a person does.
TEST(PhOpenColorIOPictureTest, AcesCgIsWhatTheEngineMakesOfItsPrimaries) {
  PhOpenColorIOProvider provider;
  const auto m = phPrimariesToBt709(
      {{0.713, 0.293}, {0.165, 0.830}, {0.128, 0.044}, {0.32168, 0.33767}});
  for (const Pixel &colour :
       {Pixel{1, 0, 0, 1}, Pixel{0, 1, 0, 1}, Pixel{0.2f, 0.4f, 3.0f, 1}}) {
    // An alias of the name is the name.
    const Pixel light = lightOf(provider, "acescg", colour);
    for (size_t c = 0; c < 3; ++c)
      EXPECT_NEAR(light[c],
                  m[c * 3] * colour[0] + m[c * 3 + 1] * colour[1] +
                      m[c * 3 + 2] * colour[2],
                  5e-3f);
  }
}

TEST(PhOpenColorIOPictureTest, TheSpacesPicturesComeInAreOffered) {
  PhOpenColorIOProvider provider;
  const auto spaces = provider.colorSpaces();
  for (const char *name : {"ACEScg", "ARRI LogC4", "S-Log3 S-Gamut3.Cine",
                           "sRGB Encoded Rec.709 (sRGB)"})
    EXPECT_NE(std::ranges::find(spaces, name), spaces.end()) << name;
  EXPECT_EQ(std::ranges::find(spaces, "Raw"), spaces.end())
      << "which is no colour";
  std::string error;
  EXPECT_FALSE(provider.toLight("LogZ", error));
  EXPECT_NE(error.find("LogZ"), std::string::npos) << error;
}

// One that has the engine's light only by its roles, and says of no space that
// files come in it.
TEST_F(OwnConfig, PicturesInItsOwnSpaces) {
  PhOpenColorIOProvider provider;
  provider.setConfiguration("", PhFilePath::toUtf8(file));
  const auto spaces = provider.colorSpaces();
  EXPECT_NE(std::ranges::find(spaces, "Aces"), spaces.end());
  EXPECT_NE(std::ranges::find(spaces, "Light"), spaces.end());
  const Pixel same = lightOf(provider, "Light", {0.5f, 0.2f, 4.0f, 1});
  EXPECT_NEAR(same[0], 0.5f, 2e-3f);
  EXPECT_NEAR(same[1], 0.2f, 2e-3f);
  EXPECT_NEAR(same[2], 4.0f, 4e-3f);
  // ACES2065-1 as the built-in configuration has it.
  PhOpenColorIOProvider builtin;
  const Pixel aces{0.3f, 0.5f, 0.1f, 1};
  const Pixel theirs = lightOf(provider, "Aces", aces);
  const Pixel ours = lightOf(builtin, "ACES2065-1", aces);
  for (int c = 0; c < 3; ++c)
    EXPECT_NEAR(theirs[c], ours[c], 1e-3f);

  provider.setConfiguration("", PhFilePath::toUtf8(dir / "none.ocio"));
  EXPECT_TRUE(provider.colorSpaces().empty());
  std::string error;
  EXPECT_FALSE(provider.toLight("Light", error));
  EXPECT_FALSE(error.empty());
}
