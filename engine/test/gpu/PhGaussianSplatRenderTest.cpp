#include <PhEngine.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhGaussianSplats.hpp>
#include <core/PhImage.hpp>
#include <resource/3d/PhGaussianSplatResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhGaussianSplatRendererComponent3d.hpp>
#include <scene/PhSceneCapture.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// Gaussian splats drawn by the real renderer: where they are, as wide as
// they are, the nearer over the farther from either side, and coloured by
// the direction they are seen from.
namespace {

class PhGaussianSplatRender : public ::testing::Test {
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
bool PhGaussianSplatRender::_engineReady = false;

PhGaussianSplat splatAt(PhVector3f position, PhVector3f scale, PhColor color) {
  PhGaussianSplat splat;
  splat.position = position;
  splat.scale = scale;
  splat.color = color;
  return splat;
}

struct Shown {
  PhScene3d scene;
  std::shared_ptr<PhGaussianSplatResource> resource =
      std::make_shared<PhGaussianSplatResource>();
  std::shared_ptr<PhGaussianSplatRendererComponent3d> renderer =
      std::make_shared<PhGaussianSplatRendererComponent3d>();

  explicit Shown(PhGaussianSplats splats) {
    resource->setSplats(std::move(splats));
    auto *node =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Splats"));
    renderer->setSplats(PhRef<PhGaussianSplatResource>(resource));
    node->addComponent(renderer);
    renderer->loadNode();
    renderer->updateNodeContent();
  }
  ~Shown() { renderer->unloadNode(); }

  // One step's content phase (the splats onto the GPU, the newest order in),
  // then the picture.
  std::shared_ptr<PhImage> from(PhVector3f position, PhVector3f target,
                                const char *name) {
    renderer->lateUpdateContent();
    PhSceneCaptureRequest request;
    request.position = position;
    request.target = target;
    request.fieldOfView = 60.0f;
    request.size = 160;
    auto result = PhSceneCapture::capture(scene, request, {});
    EXPECT_TRUE(result.image) << result.error;
    if (result.image)
      if (const char *dir = std::getenv("PH_SPLAT_SNAPSHOT_DIR"))
        PhWriteImage((std::filesystem::path(dir) / (std::string(name) + ".png"))
                         .string(),
                     *result.image);
    return result.image;
  }
};

const uint8_t *at(const PhImage &image, int x, int y) {
  return image.data() + (y * image.width() + x) * 4;
}

bool isBackground(const PhImage &image, int x, int y) {
  const uint8_t *p = at(image, x, y), *c = at(image, 1, 1);
  return std::abs(p[0] - c[0]) + std::abs(p[1] - c[1]) + std::abs(p[2] - c[2]) <
         10;
}

// Which of red, green or blue a pixel mostly is.
char hue(const PhImage &image, int x, int y) {
  const uint8_t *p = at(image, x, y);
  if (p[0] > p[1] + 40 && p[0] > p[2] + 40)
    return 'R';
  if (p[1] > p[0] + 40 && p[1] > p[2] + 40)
    return 'G';
  if (p[2] > p[0] + 40 && p[2] > p[1] + 40)
    return 'B';
  return 0;
}

} // namespace

// One round red splat ahead: red in the middle, fading out, nothing past
// three of its deviations.
TEST_F(PhGaussianSplatRender, ASplatIsDrawnWhereItIs) {
  PhGaussianSplats splats;
  splats.splats.push_back(splatAt(PhVector3f(0.0f, 0.0f, 2.0f),
                                  PhVector3f(0.1f, 0.1f, 0.1f),
                                  PhColor(0.9f, 0.1f, 0.1f, 0.95f)));
  Shown shown(std::move(splats));
  const auto image =
      shown.from(PhVector3f(0, 0, -0.5f), PhVector3f(0, 0, 2.0f), "one");
  ASSERT_TRUE(image);
  const int cx = image->width() / 2, cy = image->height() / 2;
  EXPECT_EQ(hue(*image, cx, cy), 'R');
  // 2.5 m away, 60 degrees across the height: a metre is height / 2.887
  // pixels; three deviations, 0.3 m, about a tenth of the height.
  const int edge = static_cast<int>(0.3f * image->height() / 2.887f);
  EXPECT_TRUE(isBackground(*image, cx + edge + 3, cy));
  EXPECT_TRUE(isBackground(*image, cx, cy + edge + 3));
  EXPECT_FALSE(isBackground(*image, cx + edge / 3, cy));
  // Brighter in the middle than a deviation out.
  EXPECT_GT(at(*image, cx, cy)[0], at(*image, cx + edge / 3, cy)[0]);
}

// Long along x, thin along y: it reaches sideways, not up.
TEST_F(PhGaussianSplatRender, ASplatIsAsLongAsItIs) {
  PhGaussianSplats splats;
  splats.splats.push_back(splatAt(PhVector3f(0.0f, 0.0f, 2.0f),
                                  PhVector3f(0.3f, 0.03f, 0.03f),
                                  PhColor(0.1f, 0.9f, 0.1f, 0.95f)));
  Shown shown(std::move(splats));
  const auto image =
      shown.from(PhVector3f(0, 0, -0.5f), PhVector3f(0, 0, 2.0f), "long");
  ASSERT_TRUE(image);
  const int cx = image->width() / 2, cy = image->height() / 2;
  const int metre = static_cast<int>(image->height() / 2.887f);
  EXPECT_EQ(hue(*image, cx + metre / 4, cy), 'G');
  EXPECT_EQ(hue(*image, cx - metre / 4, cy), 'G');
  EXPECT_TRUE(isBackground(*image, cx, cy + metre / 4));
}

// A blue splat in front of a red one, as seen from the front, and the red
// in front of the blue from behind: each view blends its own nearest last.
TEST_F(PhGaussianSplatRender, TheNearerIsOverTheFartherFromEitherSide) {
  PhGaussianSplats splats;
  splats.splats.push_back(splatAt(PhVector3f(0.0f, 0.0f, 1.5f),
                                  PhVector3f(0.1f, 0.1f, 0.1f),
                                  PhColor(0.1f, 0.1f, 0.9f, 0.99f)));
  splats.splats.push_back(splatAt(PhVector3f(0.0f, 0.0f, 2.5f),
                                  PhVector3f(0.1f, 0.1f, 0.1f),
                                  PhColor(0.9f, 0.1f, 0.1f, 0.99f)));
  Shown shown(std::move(splats));
  const auto front =
      shown.from(PhVector3f(0, 0, -0.5f), PhVector3f(0, 0, 2.0f), "front");
  ASSERT_TRUE(front);
  const int cx = front->width() / 2, cy = front->height() / 2;
  EXPECT_EQ(hue(*front, cx, cy), 'B');
  // From behind: the order was sorted for the front; the sorter's thread
  // answers for this side, and a step's content phase puts it in. Meanwhile
  // the renderer asks to be drawn again.
  std::shared_ptr<PhImage> back;
  for (int i = 0; i < 50 && (!back || hue(*back, cx, cy) != 'R'); ++i) {
    back = shown.from(PhVector3f(0, 0, 4.5f), PhVector3f(0, 0, 2.0f), "back");
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  ASSERT_TRUE(back);
  EXPECT_EQ(hue(*back, cx, cy), 'R');
  // Settled: nothing more on its way.
  shown.renderer->lateUpdateContent();
  EXPECT_FALSE(shown.renderer->hasLiveContent());
}

// A splat whose colour changes with direction (the z term of degree 1): one
// colour from the front, another from behind.
TEST_F(PhGaussianSplatRender, HarmonicsColourBySide) {
  PhGaussianSplats splats;
  splats.shDegree = 1;
  splats.splats.push_back(splatAt(PhVector3f(0.0f, 0.0f, 2.0f),
                                  PhVector3f(0.1f, 0.1f, 0.1f),
                                  PhColor(0.5f, 0.5f, 0.5f, 0.99f)));
  // Red rises along +z (seen from the front, the camera looks along +z),
  // blue along -z.
  splats.sh = {0.0f, 0.0f, 0.0f, 0.8f, 0.0f, -0.8f, 0.0f, 0.0f, 0.0f};
  Shown shown(std::move(splats));
  const auto front =
      shown.from(PhVector3f(0, 0, -0.5f), PhVector3f(0, 0, 2.0f), "sh_front");
  const auto back =
      shown.from(PhVector3f(0, 0, 4.5f), PhVector3f(0, 0, 2.0f), "sh_back");
  ASSERT_TRUE(front && back);
  const int cx = front->width() / 2, cy = front->height() / 2;
  EXPECT_EQ(hue(*front, cx, cy), 'R');
  EXPECT_EQ(hue(*back, cx, cy), 'B');

  // Without the harmonics, the same grey both ways.
  shown.renderer->setShDegree(0);
  const auto plain =
      shown.from(PhVector3f(0, 0, -0.5f), PhVector3f(0, 0, 2.0f), "sh_off");
  ASSERT_TRUE(plain);
  EXPECT_EQ(hue(*plain, cx, cy), 0);
}

// Real files drawn: PHANTOM_SPLAT_FILES, a folder with any of nike.splat,
// train.splat and lumix.ply. 3DGS scenes come with y down (COLMAP's
// cameras): the node is turned half round its z to stand them up. Each is
// seen from in front of the middle of its splats (the median), and timed.
// PH_SPLAT_SNAPSHOT_DIR for the pictures.
TEST_F(PhGaussianSplatRender, RealFilesAreDrawn) {
  const char *folder = std::getenv("PHANTOM_SPLAT_FILES");
  if (!folder)
    GTEST_SKIP() << "PHANTOM_SPLAT_FILES is not set";
  for (const char *name : {"nike.splat", "train.splat", "lumix.ply"}) {
    const auto path = std::filesystem::path(folder) / name;
    if (!std::filesystem::exists(path))
      continue;
    auto resource = std::make_shared<PhGaussianSplatResource>();
    ASSERT_TRUE(resource->loadSource(path.string())) << name;
    PhGaussianSplats splats = *resource->splats();
    // Turned half round z, then the middle and the spread of the splats.
    std::vector<float> xs, ys, zs;
    for (PhGaussianSplat &s : splats.splats) {
      xs.push_back(-s.position.x());
      ys.push_back(-s.position.y());
      zs.push_back(s.position.z());
    }
    const auto quantile = [](std::vector<float> v, float q) {
      std::nth_element(v.begin(), v.begin() + static_cast<long>(q * v.size()),
                       v.end());
      return v[static_cast<size_t>(q * v.size())];
    };
    const PhVector3f middle(quantile(xs, 0.5f), quantile(ys, 0.5f),
                            quantile(zs, 0.5f));
    const float spread = std::max({quantile(xs, 0.9f) - quantile(xs, 0.1f),
                                   quantile(ys, 0.9f) - quantile(ys, 0.1f),
                                   quantile(zs, 0.9f) - quantile(zs, 0.1f)});

    PhScene3d scene;
    auto *node =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Splats"));
    node->transform().setRotation(PhQuaternionf(0.0f, 0.0f, 0.0f, 1.0f));
    auto renderer = std::make_shared<PhGaussianSplatRendererComponent3d>();
    renderer->setSplats(PhRef<PhGaussianSplatResource>(resource));
    node->addComponent(renderer);
    renderer->loadNode();
    renderer->updateNodeContent();
    PhSceneCaptureRequest request;
    request.position =
        PhVector3f(middle.x(), middle.y(), middle.z() - 1.2f * spread);
    request.target = middle;
    request.fieldOfView = 60.0f;
    request.size = 640;
    PhSceneCaptureResult result;
    double slowest = 0.0, total = 0.0;
    constexpr int kFrames = 5;
    for (int i = 0; i < kFrames; ++i) {
      const auto began = std::chrono::steady_clock::now();
      renderer->lateUpdateContent();
      result = PhSceneCapture::capture(scene, request, {});
      const double ms = std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - began)
                            .count();
      slowest = std::max(slowest, ms);
      total += ms;
    }
    ASSERT_TRUE(result.image) << result.error;
    size_t lit = 0;
    for (int y = 0; y < result.image->height(); ++y)
      for (int x = 0; x < result.image->width(); ++x)
        lit += !isBackground(*result.image, x, y);
    std::printf("%s: %u splats, %.0f ms a picture (first %.0f), %.0f%% of "
                "it splats\n",
                name, resource->splatCount(), total / kFrames, slowest,
                100.0 * lit / (result.image->width() * result.image->height()));
    EXPECT_GT(lit, 0u) << name;
    if (const char *dir = std::getenv("PH_SPLAT_SNAPSHOT_DIR"))
      PhWriteImage((std::filesystem::path(dir) /
                    (std::filesystem::path(name).stem().string() + ".png"))
                       .string(),
                   *result.image);
    renderer->unloadNode();
  }
}
