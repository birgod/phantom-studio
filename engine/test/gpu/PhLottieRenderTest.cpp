#include <PhEngine.hpp>
#include <animation/PhLottie.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhByteArray.hpp>
#include <core/PhImage.hpp>
#include <font/PhFontSystem.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <os/PhFile.hpp>
#include <render/PhVectorCanvas2d.hpp>
#include <render/PhVectorRenderer2d.hpp>
#include <serialization/PhArchive.hpp>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <webp/encode.h>

// Lottie files as they are seen: shapes, pictures, texts and effects.
namespace {

using Texel = std::array<int, 4>;
constexpr Texel kNothing = {0, 0, 0, 0};
constexpr int kSize = 64;

::testing::AssertionResult near(const Texel &is, const Texel &expected,
                                int off = 2) {
  for (size_t i = 0; i < 4; ++i)
    if (std::abs(is[i] - expected[i]) > off)
      return ::testing::AssertionFailure()
             << "(" << is[0] << ", " << is[1] << ", " << is[2] << ", " << is[3]
             << ") instead of (" << expected[0] << ", " << expected[1] << ", "
             << expected[2] << ", " << expected[3] << ")";
  return ::testing::AssertionSuccess();
}

struct Picture {
  std::vector<uint8_t> pixels;
  Texel at(int x, int y) const {
    const uint8_t *p = &pixels[(static_cast<size_t>(y) * kSize + x) * 4];
    return {p[0], p[1], p[2], p[3]};
  }
  // How many whole pixels are covered from column `x0` up to `x1`.
  double covered(int x0 = 0, int x1 = kSize) const {
    double sum = 0.0;
    for (int y = 0; y < kSize; ++y)
      for (int x = x0; x < x1; ++x)
        sum += at(x, y)[3] / 255.0;
    return sum;
  }
};

// Of 64 x 64, one second long.
std::string file(const std::string &layers, const std::string &more = "") {
  return R"({"v":"5.7.0","fr":30,"ip":0,"op":30,"w":64,"h":64,)" + more +
         R"("layers":[)" + layers + "]}";
}

std::string layer(int type, const std::string &with) {
  return R"({"ty":)" + std::to_string(type) +
         R"(,"nm":"a","ip":0,"op":30,"st":0,"sr":1,"ks":{},)" + with + "}";
}

std::string value(const std::string &k) { return R"({"a":0,"k":)" + k + "}"; }

// Rectangles from x to y = 16..48, of these colours: "[x, width, r, g, b]".
struct Bar {
  int x, width;
  const char *color;
};
std::string bars(const std::vector<Bar> &all, const std::string &effects = "") {
  std::string shapes;
  for (const Bar &bar : all) {
    if (!shapes.empty())
      shapes += ",";
    shapes += R"({"ty":"gr","it":[{"ty":"rc","d":1,"s":)" +
              value("[" + std::to_string(bar.width) + ",32]") + R"(,"p":)" +
              value("[" + std::to_string(bar.x + bar.width / 2) + ",32]") +
              R"(,"r":)" + value("0") + R"(},{"ty":"fl","c":)" +
              value(bar.color) + R"(,"o":)" + value("100") +
              R"(},{"ty":"tr"}]})";
  }
  return layer(4, (effects.empty() ? "" : R"("ef":[)" + effects + "],") +
                      R"("shapes":[)" + shapes + "]");
}

std::string effect(int type, const std::vector<std::string> &values) {
  std::string all;
  for (const std::string &each : values)
    all += (all.empty() ? "" : ",") + (R"({"v":)" + value(each) + "}");
  return R"({"ty":)" + std::to_string(type) + R"(,"en":1,"ef":[)" + all + "]}";
}

std::string text(const std::string &said, const std::string &font,
                 const std::string &color = "[1,0,0]") {
  return layer(5, R"("t":{"d":{"k":[{"t":0,"s":{"s":24,"f":")" + font +
                      R"(","t":")" + said + R"(","j":0,"fc":)" + color +
                      R"(}}]},"a":[]})");
}

template <typename Bytes> std::string base64(const Bytes &bytes) {
  static constexpr char kLetters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                     "abcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  for (size_t i = 0; i < bytes.size(); i += 3) {
    uint32_t three = 0;
    for (size_t k = 0; k < 3; ++k)
      three = three << 8 | (i + k < bytes.size() ? bytes.data()[i + k] : 0u);
    for (size_t k = 0; k < 4; ++k)
      out += i + k > bytes.size() ? '=' : kLetters[three >> (18 - 6 * k) & 63];
  }
  return out;
}

// 8 x 8: green above and blue, half seen through, below.
PhImage twoColors() {
  PhImage image(8, 8, PhPixelFormat::RGBA8);
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 8; ++x)
      image.setPixel(x, y,
                     y < 4 ? PhColor(0.0f, 1.0f, 0.0f, 1.0f)
                           : PhColor(0.0f, 0.0f, 1.0f, 0.5f));
  return image;
}

// A layer that shows the asset "p", its corner at (16, 16), twice as large.
std::string pictureFile(const std::string &asset) {
  return file(
      R"({"ty":2,"nm":"p","refId":"p","ip":0,"op":30,"st":0,"sr":1,"ks":{"p":)" +
          value("[16,16]") + R"(,"s":)" + value("[200,200]") + "}}",
      R"("assets":[{"id":"p","w":16,"h":16,)" + asset + "}],");
}

class PhLottieRender : public ::testing::Test {
protected:
  static bool _engineReady;
  PhGpuDevice *_device = nullptr;
  PhVectorRenderer2d _renderer;
  PhLottie _lottie;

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
    auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
    ASSERT_NE(gs, nullptr);
    _device = gs->device();
    ASSERT_NE(_device, nullptr);
  }
  void TearDown() override { _renderer.release(); }

  Picture render(float frame = 0.0f) {
    PhVectorCanvas2d canvas(kSize, kSize);
    _lottie.draw(frame, canvas);
    Picture picture;
    picture.pixels.assign(kSize * kSize * 4, 0);
    auto target = _device->newTexture();
    target->setFormat(PhGpuTextureFormat::RGBA8);
    target->setSize(kSize, kSize);
    target->setUsage(PhGpuTextureUsage::ColorTarget |
                     PhGpuTextureUsage::Sampler);
    EXPECT_TRUE(target->create());
    auto commands = _device->acquireCommandBuffer();
    EXPECT_TRUE(_renderer.draw(*commands, canvas, *target));
    EXPECT_TRUE(target->download(*commands, picture.pixels.data()));
    return picture;
  }
  Picture render(const std::string &json, const std::string &folder = {}) {
    EXPECT_TRUE(_lottie.load(json, folder));
    return render();
  }
};

bool PhLottieRender::_engineReady = false;

const std::vector<Bar> kThree = {
    {0, 16, "[0,0,0]"}, {16, 16, "[0.5,0.5,0.5]"}, {32, 16, "[1,1,1]"}};

} // namespace

TEST_F(PhLottieRender, ShapesAreWhereTheFileHasThem) {
  const Picture picture =
      render(file(bars({{8, 16, "[1,0,0]"}, {40, 8, "[0,1,0]"}})));
  EXPECT_FLOAT_EQ(_lottie.width(), 64.0f);
  EXPECT_FLOAT_EQ(_lottie.frameRate(), 30.0f);
  EXPECT_FLOAT_EQ(_lottie.frameCount(), 30.0f);
  EXPECT_DOUBLE_EQ(_lottie.duration(), 1.0);
  EXPECT_TRUE(near(picture.at(8, 16), {255, 0, 0, 255}));
  EXPECT_TRUE(near(picture.at(23, 47), {255, 0, 0, 255}));
  EXPECT_TRUE(near(picture.at(44, 32), {0, 255, 0, 255}));
  EXPECT_NEAR(picture.covered(), 24.0 * 32.0, 0.5);
}

TEST_F(PhLottieRender, MovesFromFrameToFrameAndBack) {
  ASSERT_TRUE(_lottie.load(file(
      R"({"ty":4,"nm":"a","ip":0,"op":30,"st":0,"sr":1,"ks":{"p":{"a":1,"k":[)"
      R"({"t":0,"s":[0,0],"o":{"x":0,"y":0},"i":{"x":1,"y":1}},)"
      R"({"t":20,"s":[40,0]}]}},"shapes":[{"ty":"gr","it":[)"
      R"({"ty":"rc","s":{"a":0,"k":[16,64]},"p":{"a":0,"k":[8,32]},"r":{"a":0,"k":0}},)"
      R"({"ty":"fl","c":{"a":0,"k":[1,1,1]},"o":{"a":0,"k":100}},{"ty":"tr"}]}]})")));
  EXPECT_NEAR(render(10.0f).covered(20, 36), 1024.0, 1.0);
  EXPECT_NEAR(render(5.5f).covered(11, 27), 1024.0, 1.0);
  EXPECT_NEAR(render(1000.0f).covered(40, 56), 1024.0, 1.0);
  EXPECT_NEAR(render(-3.0f).covered(0, 16), 1024.0, 1.0);
}

TEST_F(PhLottieRender, ShowsAPictureInTheFile) {
  PhByteArray png;
  ASSERT_TRUE(PhEncodeImage(twoColors(), "png", png));
  const Picture picture = render(pictureFile(
      R"("u":"","e":1,"p":"data:image/png;base64,)" + base64(png) + '"'));
  EXPECT_TRUE(near(picture.at(20, 20), {0, 255, 0, 255}));
  EXPECT_TRUE(near(picture.at(44, 44), {0, 0, 128, 128}));
  EXPECT_NEAR(picture.covered(), 32.0 * 32.0 * 0.75, 4.0);
}

// ThorVG reads PNG and JPEG alone; the others are the engine's to read.
TEST_F(PhLottieRender, ShowsAWebpInTheFile) {
  const PhImage image = twoColors();
  uint8_t *made = nullptr;
  const size_t size = WebPEncodeLosslessRGBA(image.data(), 8, 8, 8 * 4, &made);
  const std::string webp = base64(std::vector<uint8_t>(made, made + size));
  WebPFree(made);
  PhByteArray png;
  ASSERT_TRUE(PhEncodeImage(image, "png", png));
  const auto expectShown = [&](const std::string &how) {
    const Picture picture = render();
    EXPECT_TRUE(near(picture.at(20, 20), {0, 255, 0, 255})) << how;
    EXPECT_TRUE(near(picture.at(44, 44), {0, 0, 128, 128})) << how;
    EXPECT_NEAR(picture.covered(), 32.0 * 32.0 * 0.75, 4.0) << how;
    EXPECT_TRUE(_lottie.missingPictures().empty()) << how;
  };
  for (const std::string &how :
       {R"("u":"","e":1,"p":"data:image/webp;base64,)" + webp,
        R"("e":1,"u":"images/","p":"data:image/webp;base64,)" + webp,
        R"("u":"","e":1,"p":"data:image\/webp;base64,)" + webp,
        R"("u":"","e":0,"p":"data:image/webp;base64,)" + webp,
        // What it is not.
        R"("u":"","e":1,"p":"data:image/png;base64,)" + webp,
        // One of ThorVG's that is not said to be in the file.
        R"("u":"","p":"data:image/png;base64,)" + base64(png)}) {
    ASSERT_TRUE(_lottie.load(pictureFile(how + '"'))) << how;
    expectShown(how);
  }

  // As the value of a slot, and as a theme's.
  const auto slot = [&](const std::string &data) {
    return R"({"logo":{"p":{"id":"l","w":16,"h":16,"u":"","e":1,"p":")" + data +
           "\"}}}";
  };
  const std::string data = "data:image/webp;base64," + webp;
  std::string file = pictureFile(R"("sid":"logo","u":"","e":0,"p":"no.png")");
  file.insert(1, R"("slots":)" + slot(data) + ",");
  ASSERT_TRUE(_lottie.load(file));
  expectShown("a slot");
  ASSERT_TRUE(
      _lottie.load(pictureFile(R"("sid":"logo","u":"","e":0,"p":"no.png")")));
  EXPECT_EQ(render().covered(), 0.0);
  EXPECT_TRUE(_lottie.setValues({}, PhArchive::fromJson(slot(data))));
  EXPECT_NEAR(render().covered(), 32.0 * 32.0 * 0.75, 4.0);
  EXPECT_TRUE(_lottie.setValues({}));
  EXPECT_EQ(render().covered(), 0.0);

  // One nobody reads is told by a name one can read.
  ASSERT_TRUE(_lottie.load(
      pictureFile(R"("u":"","e":1,"p":"data:image/avif;base64,AAAAAAAA")")));
  EXPECT_EQ(render().covered(), 0.0);
  EXPECT_EQ(_lottie.missingPictures(),
            std::vector<std::string>{"data:image/avif"});
}

// By whatever path the exporter gave it, and never from beside the archive.
TEST_F(PhLottieRender, ShowsAPictureOfItsArchive) {
  PhByteArray png;
  ASSERT_TRUE(PhEncodeImage(twoColors(), "png", png));
  const auto packed = std::make_shared<const PhLottie::Packed>(PhLottie::Packed{
      {"i/a.png",
       std::string(reinterpret_cast<const char *>(png.data()), png.size())},
      {"i/b.png", "none"}});
  for (const char *names :
       {R"("u":"/i/","e":0,"p":"a.png")", R"("u":"","e":0,"p":"i/a.png")",
        R"("u":"","e":0,"p":"a.png")", R"("u":"images/","e":0,"p":"a.png")"}) {
    ASSERT_TRUE(_lottie.load(pictureFile(names), "", packed)) << names;
    const Picture picture = render();
    EXPECT_TRUE(near(picture.at(20, 20), {0, 255, 0, 255})) << names;
    EXPECT_TRUE(near(picture.at(44, 44), {0, 0, 128, 128})) << names;
    EXPECT_TRUE(_lottie.missingPictures().empty()) << names;
  }
  for (const char *names :
       {R"("u":"/i/","e":0,"p":"b.png")", R"("u":"/i/","e":0,"p":"c.png")"}) {
    ASSERT_TRUE(_lottie.load(pictureFile(names), "", packed)) << names;
    EXPECT_EQ(render().covered(), 0.0) << names;
    EXPECT_EQ(_lottie.missingPictures().size(), 1u) << names;
  }
}

// Only what is in the file's folder: anything else might be anybody's.
TEST_F(PhLottieRender, ShowsAPictureBesideTheFileAndNoneFromElsewhere) {
  // A folder of a name only Unicode has.
  const auto root = std::filesystem::temp_directory_path() /
                    std::filesystem::path(u8"PhLottie試験");
  std::filesystem::create_directories(root / "in" / "images");
  const auto utf8 = [](const std::filesystem::path &path) {
    const auto name = path.generic_u8string();
    return std::string(name.begin(), name.end());
  };
  ASSERT_TRUE(
      PhWriteImage(utf8(root / "in" / "images" / "a.png"), twoColors()));
  ASSERT_TRUE(PhWriteImage(utf8(root / "b.png"), twoColors()));
  const std::string folder = utf8(root / "in");
  const Picture picture =
      render(pictureFile(R"("u":"images/","e":0,"p":"a.png")"), folder);
  EXPECT_TRUE(near(picture.at(20, 20), {0, 255, 0, 255}));
  EXPECT_TRUE(near(picture.at(44, 44), {0, 0, 128, 128}));
  for (const std::string &path :
       {std::string("../b.png"), std::string("images/../../b.png"),
        utf8(root / "b.png"), std::string("images/none.png"),
        std::string("https://localhost/b.png")})
    EXPECT_EQ(render(pictureFile(R"("u":"","e":0,"p":")" + path + '"'), folder)
                  .covered(),
              0.0)
        << path;
  EXPECT_EQ(render(pictureFile(R"("u":"images/","e":0,"p":"a.png")")).covered(),
            0.0)
      << "of no folder";
  _lottie.load("");
  std::filesystem::remove_all(root);
}

// In a font that has none of these letters, and in one that is not there.
TEST_F(PhLottieRender, JapaneseIsWrittenInAnyFont) {
  if (!PhFontSystem::findFor(U'\u6f22'))
    GTEST_SKIP() << "no font with Japanese on this computer";
  const std::string at = R"("ks":{"p":{"a":0,"k":[4,44]}})";
  for (const char *font : {"ArialMT", "Meiryo-Bold", "NoSuchFont-Regular"}) {
    std::string layer = text("A漢", font);
    layer.replace(layer.find(R"("ks":{})"), 7, at);
    const Picture picture = render(file(layer));
    EXPECT_GT(picture.covered(4, 20), 40.0) << font;
    EXPECT_GT(picture.covered(24, 44), 60.0) << font;
    // As dense as a letter with many strokes is, and no empty box.
    double inside = 0.0;
    for (int y = 28; y < 42; ++y)
      for (int x = 26; x < 38; ++x)
        inside += picture.at(x, y)[3] / 255.0;
    EXPECT_GT(inside, 30.0) << font;
    EXPECT_EQ(picture.covered(50, 64), 0.0) << font;
  }
}

TEST_F(PhLottieRender, TextFindsItsFontByFamilyAndStyle) {
  const std::string fonts =
      R"("fonts":{"list":[{"fName":"F1","fFamily":"Arial","fStyle":"Bold","ascent":70},)"
      R"({"fName":"F2","fFamily":"Arial","fStyle":"Regular","ascent":70}]},)";
  const auto info = PhFontSystem::find("", "Arial", "Bold");
  if (!info || info->family != "Arial" || info->weight < 600)
    GTEST_SKIP() << "no Arial Bold on this computer";
  const auto width = [&](const char *font) {
    std::string layer = text("HH", font);
    layer.replace(layer.find(R"("ks":{})"), 7,
                  R"("ks":{"p":{"a":0,"k":[4,44]}})");
    return render(file(layer, fonts)).covered();
  };
  EXPECT_GT(width("F1"), width("F2") * 1.2);
}

// ThorVG lets go of such a font only as the process ends: that this one ends as
// it should is what is tested here, too.
TEST_F(PhLottieRender, AFileMayBringItsFont) {
  const auto info = PhFontSystem::find("", "Arial", "Regular");
  if (!info)
    GTEST_SKIP() << "no Arial";
  PhFile font(info->file);
  ASSERT_TRUE(font.open(PhFile::ReadOnly));
  std::string layer = text("Hi", "Own");
  layer.replace(layer.find(R"("ks":{})"), 7,
                R"("ks":{"p":{"a":0,"k":[4,44]}})");
  const std::string json =
      file(layer, R"("fonts":{"list":[{"fName":"Own","fFamily":"Its Own",)"
                  R"("fStyle":"Regular","fPath":"data:font/ttf;base64,)" +
                      base64(font.readAllBytes()) + R"(","origin":3}]},)");
  EXPECT_GT(render(json).covered(), 40.0);
}

TEST_F(PhLottieRender, EffectsChangeALayersColours) {
  // Fill: mask, all masks, colour, invert, two feathers, opacity.
  Picture picture = render(file(
      bars(kThree, effect(21, {"0", "0", "[1,0,0,1]", "0", "0", "0", "0.5"}))));
  EXPECT_TRUE(near(picture.at(8, 32), {128, 0, 0, 128}));
  EXPECT_TRUE(near(picture.at(40, 32), {128, 0, 0, 128}));
  EXPECT_EQ(picture.at(56, 32), kNothing);

  // Tint: what black becomes, what white becomes, how much.
  picture =
      render(file(bars(kThree, effect(20, {"[1,0,0,1]", "[0,0,1,1]", "100"}))));
  EXPECT_TRUE(near(picture.at(8, 32), {255, 0, 0, 255}));
  EXPECT_TRUE(near(picture.at(24, 32), {128, 0, 128, 255}));
  EXPECT_TRUE(near(picture.at(40, 32), {0, 0, 255, 255}));

  // Tritone: bright, middle, dark, how much is left as it was.
  picture = render(file(
      bars(kThree, effect(23, {"[0,0,1,1]", "[0,1,0,1]", "[1,0,0,1]", "0"}))));
  EXPECT_TRUE(near(picture.at(8, 32), {255, 0, 0, 255}));
  EXPECT_TRUE(near(picture.at(24, 32), {0, 255, 0, 255}, 4));
  EXPECT_TRUE(near(picture.at(40, 32), {0, 0, 255, 255}));
}

TEST_F(PhLottieRender, AShadowLiesBesideAndUnderALayer) {
  // Colour, opacity (of 255), angle clockwise from upwards, distance, softness.
  const Bar bar{16, 16, "[1,1,1]"};
  const Picture picture = render(
      file(bars({bar}, effect(25, {"[1,0,0,1]", "127.5", "90", "16", "0"}))));
  EXPECT_TRUE(near(picture.at(24, 32), {255, 255, 255, 255}));
  EXPECT_TRUE(near(picture.at(40, 32), {127, 0, 0, 127}));
  EXPECT_EQ(picture.at(50, 32), kNothing);
  EXPECT_EQ(picture.at(14, 32), kNothing);

  // Effects come one after another: this shadow is painted over with its layer.
  const Picture both = render(file(bars(
      {bar}, effect(25, {"[1,0,0,1]", "255", "90", "16", "0"}) + "," +
                 effect(21, {"0", "0", "[0,1,0,1]", "0", "0", "0", "1"}))));
  EXPECT_TRUE(near(both.at(24, 32), {0, 255, 0, 255}));
  EXPECT_TRUE(near(both.at(40, 32), {0, 255, 0, 255}));
}

TEST_F(PhLottieRender, ABlurGoesTheWayItIsTold) {
  const Bar bar{24, 16, "[1,1,1]"};
  for (int way = 1; way <= 3; ++way) { // both, across, down
    const Picture picture =
        render(file(bars({bar}, effect(29, {"10", std::to_string(way), "0"}))));
    EXPECT_NEAR(picture.covered(), 512.0, 4.0) << way;
    EXPECT_EQ(picture.at(22, 32)[3] > 20, way != 3) << way;
    EXPECT_EQ(picture.at(32, 14)[3] > 20, way != 2) << way;
  }
}

// Half as tall if it is turned by 60 degrees, and the same every time.
TEST_F(PhLottieRender, ALayerIsTurnedInSpace) {
  std::string layer = bars({{16, 32, "[1,0,0]"}});
  layer.replace(layer.find(R"("ks":{})"), 7,
                R"("ddd":1,"ks":{"rx":{"a":0,"k":60},"ry":{"a":0,"k":0},)"
                R"("rz":{"a":0,"k":0},"p":{"a":0,"k":[32,32,0]},)"
                R"("a":{"a":0,"k":[32,32,0]}})");
  for (int i = 0; i < 4; ++i)
    EXPECT_NEAR(render(file(layer)).covered(), 32.0 * 16.0, 1.0);
}

// A traced photograph has as many.
TEST_F(PhLottieRender, APathMayHaveManyPoints) {
  constexpr int kPoints = 30000;
  std::string places, handles;
  for (int i = 0; i < kPoints; ++i) {
    const double turn = 2.0 * std::numbers::pi * i / kPoints;
    places += (i ? ",[" : "[") + std::to_string(32.0 + 20.0 * std::cos(turn)) +
              "," + std::to_string(32.0 + 20.0 * std::sin(turn)) + "]";
    handles += i ? ",[0,0]" : "[0,0]";
  }
  const Picture picture = render(
      file(layer(4, R"("shapes":[{"ty":"gr","it":[{"ty":"sh","ks":)" +
                        value(R"({"i":[)" + handles + R"(],"o":[)" + handles +
                              R"(],"v":[)" + places + R"(],"c":true})") +
                        R"(},{"ty":"fl","c":)" + value("[1,1,1]") + R"(,"o":)" +
                        value("100") + R"(},{"ty":"tr"}]}])")));
  EXPECT_NEAR(picture.covered(), std::numbers::pi * 400.0, 3.0);
}

// More dashes than a byte can count, and more letters than anyone reads.
TEST_F(PhLottieRender, LongListsNeitherBreakNorStopIt) {
  std::string dashes;
  for (int i = 0; i < 600; ++i)
    dashes +=
        (i ? "," : "") + (R"({"n":"d","v":)" + value(i % 2 ? "4" : "12") + "}");
  const Picture picture = render(file(layer(
      4,
      R"("shapes":[{"ty":"gr","it":[{"ty":"sh","ks":)" +
          value(R"({"i":[[0,0],[0,0]],"o":[[0,0],[0,0]],"v":[[0,32],[64,32]],)"
                R"("c":false})") +
          R"(},{"ty":"st","c":)" + value("[1,1,1]") + R"(,"o":)" +
          value("100") + R"(,"w":)" + value("8") + R"(,"lc":1,"lj":1,"d":[)" +
          dashes + R"(]},{"ty":"tr"}]}])")));
  EXPECT_NEAR(picture.covered(), 4 * 12.0 * 8.0, 2.0);

  std::string letters;
  for (int i = 0; i < 200000; ++i)
    letters += "漢";
  PhVectorCanvas2d canvas(kSize, kSize);
  ASSERT_TRUE(_lottie.load(file(text(letters, "ArialMT"))));
  _lottie.draw(0.0f, canvas);
  EXPECT_LE(canvas.corners().size(), size_t{1} << 24);
}

TEST_F(PhLottieRender, WhatIsNoAnimationIsNotLoaded) {
  EXPECT_FALSE(_lottie.load(""));
  EXPECT_FALSE(_lottie.load("no json"));
  EXPECT_FALSE(_lottie.load(R"({"asset":{"version":"2.0"},"nodes":[]})"));
  EXPECT_FALSE(_lottie.load(R"({"layers":3})"));
  EXPECT_FALSE(_lottie.load(R"({"layers":[],"w":0,"h":0})"));
  EXPECT_FALSE(_lottie.open("project://there/is/none.json"));
  EXPECT_FALSE(_lottie.isLoaded());
  EXPECT_EQ(_lottie.frameCount(), 0.0f);
  EXPECT_EQ(render().covered(), 0.0);
}
