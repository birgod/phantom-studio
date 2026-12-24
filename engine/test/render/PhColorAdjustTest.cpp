#include <asset/PhAssetTypeDesc.hpp>
#include <core/PhImage.hpp>
#include <render/PhColorAdjust.hpp>
#include <render/PhColorLut.hpp>
#include <resource/color/PhColorLutResource.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>

#include <gtest/gtest.h>

// The CPU form of the colour correction: the arithmetic the shader repeats,
// and the reading of a table file. What the GPU makes of the same settings is
// PhLayerColorAdjustRenderTest's business.
namespace {

constexpr float kExact = 1e-5f;

void expectColor(const PhColor &actual, const PhColor &expected, float within,
                 const char *what) {
  EXPECT_NEAR(actual.r, expected.r, within) << what;
  EXPECT_NEAR(actual.g, expected.g, within) << what;
  EXPECT_NEAR(actual.b, expected.b, within) << what;
}

} // namespace

TEST(PhColorAdjustTest, DefaultsChangeNothing) {
  const PhColorAdjust adjust;
  EXPECT_TRUE(adjust.isIdentity());
  const PhColor in(0.2f, 0.55f, 0.9f, 0.4f);
  const PhColor out = adjust.apply(in);
  expectColor(out, in, kExact, "neutral settings");
  EXPECT_FLOAT_EQ(out.a, in.a);
}

TEST(PhColorAdjustTest, AnyControlOffItsDefaultIsNotIdentity) {
  PhColorAdjust adjust;
  adjust.gain = PhColor(1.0f, 0.9f, 1.0f, 1.0f);
  EXPECT_FALSE(adjust.isIdentity());
  adjust = PhColorAdjust();
  adjust.hue = 360.0f;
  EXPECT_TRUE(adjust.isIdentity()) << "a whole turn is no turn";
  adjust.hue = 10.0f;
  EXPECT_FALSE(adjust.isIdentity());
}

TEST(PhColorAdjustTest, ContrastPivotsOnMidGrey) {
  PhColorAdjust adjust;
  adjust.contrast = 2.0f;
  expectColor(adjust.apply(PhColor(0.5f, 0.5f, 0.5f)),
              PhColor(0.5f, 0.5f, 0.5f), kExact, "mid grey stays put");
  expectColor(adjust.apply(PhColor(0.6f, 0.4f, 0.75f)),
              PhColor(0.7f, 0.3f, 1.0f), kExact, "twice as far from grey");
}

TEST(PhColorAdjustTest, SaturationZeroIsLuma) {
  PhColorAdjust adjust;
  adjust.saturation = 0.0f;
  const PhColor out = adjust.apply(PhColor(1.0f, 0.0f, 0.0f));
  expectColor(out, PhColor(0.2126f, 0.2126f, 0.2126f), kExact, "red as grey");
}

TEST(PhColorAdjustTest, HueTurnsColoursAndLeavesGreys) {
  PhColorAdjust adjust;
  adjust.hue = 120.0f;
  expectColor(adjust.apply(PhColor(0.3f, 0.3f, 0.3f)),
              PhColor(0.3f, 0.3f, 0.3f), kExact, "grey has no hue to turn");
  // A third of a turn about the grey axis carries each primary onto the next.
  expectColor(adjust.apply(PhColor(1.0f, 0.0f, 0.0f)),
              PhColor(0.0f, 1.0f, 0.0f), 1e-4f, "red a third of the way round");
}

TEST(PhColorAdjustTest, GammaAboveOneLiftsTheMiddle) {
  PhColorAdjust adjust;
  adjust.gamma = 2.0f;
  const PhColor out = adjust.apply(PhColor(0.25f, 0.0f, 1.0f));
  expectColor(out, PhColor(0.5f, 0.0f, 1.0f), kExact,
              "the ends stay, the middle rises");
}

// The order is part of the contract: a saved scene means these numbers.
TEST(PhColorAdjustTest, ControlsApplyInTheDocumentedOrder) {
  PhColorAdjust adjust;
  adjust.gain = PhColor(0.5f, 1.0f, 1.0f, 1.0f);
  adjust.brightness = 0.1f;
  adjust.contrast = 2.0f;
  // gain 0.8 -> 0.4, brightness -> 0.5, contrast about 0.5 -> 0.5.
  // Brightness before gain would give (0.8 + 0.1) * 0.5 = 0.45 -> 0.4.
  EXPECT_NEAR(adjust.apply(PhColor(0.8f, 0.4f, 0.4f)).r, 0.5f, kExact);
}

TEST(PhColorLutTest, IdentityReturnsItsInput) {
  const PhColorLut lut = PhColorLut::identity(5);
  ASSERT_TRUE(lut.isValid());
  // Off the grid in every channel, and at both ends.
  for (const PhColor &in :
       {PhColor(0.13f, 0.61f, 0.87f), PhColor(0.0f, 0.0f, 0.0f),
        PhColor(1.0f, 1.0f, 1.0f), PhColor(0.5f, 0.99f, 0.01f)})
    expectColor(lut.sample(in), in, 1e-5f, "identity table");
}

// A table looked up by light: entries by PQ code, so what is dark has its share
// of them, and light far past white still has a place.
TEST(PhColorLutTest, ATableOverLightIsLookedUpByPqCode) {
  PhColorLut lut = PhColorLut::identity(65);
  lut.setInput(PhColorLutInput::Pq);
  EXPECT_FLOAT_EQ(lut.inputAt(0), 0.0f);
  EXPECT_NEAR(lut.inputAt(64), 10000.0f / 203.0f, 1e-2f);
  for (int i = 1; i < 65; ++i)
    EXPECT_GT(lut.inputAt(i), lut.inputAt(i - 1)) << i;

  // Entries that answer with the light's square root are met exactly on the
  // grid, and closely between: over plain light the first entry past black
  // would be at 0.77, and all of these but the last two below it.
  const auto root = [](float light) { return std::sqrt(light); };
  for (int b = 0; b < 65; ++b)
    for (int g = 0; g < 65; ++g)
      for (int r = 0; r < 65; ++r)
        lut.setEntry(r, g, b,
                     PhColor(root(lut.inputAt(r)), root(lut.inputAt(g)),
                             root(lut.inputAt(b)), 1.0f));
  const float on = lut.inputAt(30);
  EXPECT_NEAR(lut.sample(PhColor(on, on, on)).r, root(on), 1e-3f);
  for (const float light : {0.002f, 0.02f, 0.18f, 1.0f, 8.0f})
    EXPECT_NEAR(lut.sample(PhColor(light, 0.0f, 0.5f)).r, root(light),
                0.004f * root(light) + 0.001f)
        << light;
  // Past either end is the end.
  EXPECT_NEAR(lut.sample(PhColor(-1.0f, 0.0f, 0.0f)).r, 0.0f, 1e-5f);
  EXPECT_NEAR(lut.sample(PhColor(1000.0f, 0.0f, 0.0f)).r,
              root(10000.0f / 203.0f), 1e-2f);
}

TEST(PhColorLutTest, ReadsACubeFile) {
  // Red varies fastest. This table swaps red and blue.
  const std::string text = "# made by hand\r\n"
                           "TITLE \"Swap\"\r\n"
                           "LUT_3D_SIZE 2\r\n"
                           "\r\n"
                           "0 0 0\r\n"
                           "0 0 1\r\n"
                           "0 1 0\r\n"
                           "0 1 1\r\n"
                           "1.0 0.0 0.0\r\n"
                           "1 0 1\r\n"
                           "+1 1 0\r\n"
                           "1 1 1e0\r\n";
  PhColorLut lut;
  std::string error;
  ASSERT_TRUE(PhColorLut::parseCube(text, lut, &error)) << error;
  EXPECT_EQ(lut.size(), 2);
  EXPECT_EQ(lut.title(), "Swap");
  expectColor(lut.entry(1, 0, 0), PhColor(0.0f, 0.0f, 1.0f), kExact,
              "the second row is red = 1");
  expectColor(lut.sample(PhColor(0.25f, 0.5f, 0.75f)),
              PhColor(0.75f, 0.5f, 0.25f), kExact, "swapped");
}

TEST(PhColorLutTest, SaysWhyAFileIsNotATable) {
  PhColorLut lut;
  std::string error;
  EXPECT_FALSE(PhColorLut::parseCube("LUT_3D_SIZE 2\n0 0 0\n", lut, &error));
  EXPECT_NE(error.find("expected 8"), std::string::npos) << error;

  error.clear();
  EXPECT_FALSE(PhColorLut::parseCube("LUT_1D_SIZE 4\n0 0 0\n", lut, &error));
  EXPECT_NE(error.find("1D"), std::string::npos) << error;

  error.clear();
  EXPECT_FALSE(PhColorLut::parseCube("0 0 0\n", lut, &error));
  EXPECT_FALSE(error.empty());

  error.clear();
  EXPECT_FALSE(PhColorLut::parseCube("LUT_3D_SIZE 2\n0 0 zero\n", lut, &error));
  EXPECT_FALSE(error.empty());
  EXPECT_FALSE(lut.isValid()) << "a refused file leaves nothing behind";
}

// A table declared over another input range is put onto 0..1 when read, so
// the shader never has a domain to apply.
TEST(PhColorLutTest, ADeclaredDomainIsResampledAway) {
  // An identity over 0..2: entry i answers for input 2 * i / (size - 1) with
  // that same value.
  std::string text = "LUT_3D_SIZE 3\nDOMAIN_MIN 0 0 0\nDOMAIN_MAX 2 2 2\n";
  for (int b = 0; b < 3; ++b)
    for (int g = 0; g < 3; ++g)
      for (int r = 0; r < 3; ++r)
        text += std::to_string(r) + " " + std::to_string(g) + " " +
                std::to_string(b) + "\n";
  PhColorLut lut;
  std::string error;
  ASSERT_TRUE(PhColorLut::parseCube(text, lut, &error)) << error;
  const PhColor in(0.3f, 0.6f, 0.9f);
  expectColor(lut.sample(in), in, 1e-5f, "identity over any range is identity");
}

TEST(PhColorLutTest, TilesAreLaidOutInAGrid) {
  const PhColorLut lut = PhColorLut::identity(33);
  const PhColorLut::Layout grid = lut.layout();
  EXPECT_EQ(grid.size, 33);
  EXPECT_EQ(grid.columns, 6);
  EXPECT_EQ(grid.rows, 6);
  EXPECT_GE(grid.columns * grid.rows, 33);

  const auto image = lut.toImage();
  ASSERT_NE(image, nullptr);
  EXPECT_EQ(image->width(), 6 * 33);
  EXPECT_EQ(image->height(), 6 * 33);
  EXPECT_EQ(image->format(), PhPixelFormat::RGBA16F);

  // The largest table still fits a texture every device has.
  const PhColorLut::Layout largest =
      PhColorLut::identity(PhColorLut::MaxSize).layout();
  EXPECT_LE(largest.width(), 4096);
  EXPECT_LE(largest.height(), 4096);
}

// The asset: a file on disk becomes a table, and a file that is not one
// becomes an empty resource rather than a failure to open the project.
TEST(PhColorLutResourceTest, LoadsACubeFileAndSurvivesABadOne) {
  const auto dir =
      std::filesystem::temp_directory_path() / "PhColorLutResourceTest";
  std::filesystem::create_directories(dir);
  const auto good = dir / "good.cube";
  const auto bad = dir / "bad.cube";
  {
    std::ofstream file(good);
    file << "TITLE \"Two\"\nLUT_3D_SIZE 2\n";
    for (int i = 0; i < 8; ++i)
      file << (i & 1) << " " << ((i >> 1) & 1) << " " << ((i >> 2) & 1) << "\n";
  }
  {
    std::ofstream file(bad);
    file << "LUT_3D_SIZE 3\n0 0 0\n";
  }

  PhColorLutResource resource;
  EXPECT_TRUE(resource.loadSource(good.string()));
  resource.load();
  const auto read = resource.table();
  EXPECT_TRUE(read->lut.isValid());
  EXPECT_EQ(resource.lutSize(), 2);
  EXPECT_EQ(resource.title(), "Two");
  EXPECT_NE(read->texture, nullptr);

  // A new file replaces the table whole; the one taken before is as it was.
  EXPECT_TRUE(resource.loadSource(bad.string()));
  EXPECT_FALSE(resource.table()->lut.isValid());
  EXPECT_EQ(resource.table()->texture, nullptr)
      << "no table, so nothing for a shader to be handed";
  EXPECT_TRUE(read->lut.isValid());
  EXPECT_NE(read->texture, nullptr);

  std::filesystem::remove_all(dir);
}

// The extension is all it takes for the asset browser to import one.
TEST(PhColorLutResourceTest, CubeFilesAreLookupTables) {
  EXPECT_EQ(PhAssetTypes::typeForExtension("cube"), "ColorLutResource");
}
