#include <PhCameraComponent2d.hpp>
#include <PhEngine.hpp>
#include <PhGpuServer.hpp>
#include <PhImage.hpp>
#include <PhImageTextureResource.hpp>
#include <PhNode2d.hpp>
#include <PhScene2d.hpp>
#include <PhScene2dRenderer.hpp>
#include <PhSpriteComponent2d.hpp>
#include <gtest/gtest.h>
#include <memory>

// A 2D scene seen through a camera, drawn for real and read back: sprites
// land where the camera's pixels say, in sorting order, and what is picked is
// what is drawn on top.
namespace {

constexpr int kWidth = 200;
constexpr int kHeight = 100;

class PhScene2dRender : public ::testing::Test {
protected:
  static bool _engineReady;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::getInstance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    auto *gs = PhEngine::getInstance().getSubsystem<PhGpuServer>();
    if (!gs || !gs->getDevice())
      GTEST_SKIP() << "no GPU";
  }
};

bool PhScene2dRender::_engineReady = false;

// A solid square of `pixels` a side.
std::shared_ptr<PhImageTextureResource> solid(int pixels,
                                              const PhColor &color) {
  PhImage image(pixels, pixels, PhPixelFormat::RGBA8);
  for (int y = 0; y < pixels; ++y)
    for (int x = 0; x < pixels; ++x)
      image.setPixel(x, y, color);
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setMinFilter(PhTextureFilter::Nearest);
  texture->setMagFilter(PhTextureFilter::Nearest);
  texture->pushImage(std::make_shared<PhImage>(std::move(image)));
  texture->update();
  return texture;
}

struct Fixture {
  PhScene2d scene;
  PhCameraComponent2d *camera = nullptr;
  std::shared_ptr<PhImageTextureResource> red =
      solid(50, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  std::shared_ptr<PhImageTextureResource> blue =
      solid(50, PhColor(0.0f, 0.0f, 1.0f, 1.0f));

  Fixture() {
    // Sees x in [-2, 2], y in [-1, 1]: 50 pixels a unit.
    auto *cameraNode = scene.createNode("Camera");
    auto component = std::make_shared<PhCameraComponent2d>();
    component->setSize(1.0f);
    component->setResolution({kWidth, kHeight});
    component->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    camera = component.get();
    cameraNode->addComponent(std::move(component));
  }

  PhSpriteComponent2d *addSprite(const char *name, const PhVector2f &at,
                                 std::shared_ptr<PhImageTextureResource> tex,
                                 int order = 0) {
    auto *node = scene.createNode(name);
    node->setPosition(at);
    auto sprite = std::make_shared<PhSpriteComponent2d>();
    // 50 pixels over 50 per unit: one unit square.
    sprite->setPixelsPerUnit(50.0f);
    sprite->setTexture(PhRef<PhTextureResource>(tex));
    sprite->setSortingOrder(order);
    auto *raw = sprite.get();
    node->addComponent(std::move(sprite));
    return raw;
  }

  PhScene2dRenderer renderer;

  // The camera's picture, kept by the renderer until the next render.
  const PhImage &render() {
    renderer.setSize(kWidth, kHeight);
    EXPECT_TRUE(renderer.render(scene, *camera));
    static const PhImage none;
    const PhImage *image = renderer.image();
    return image ? *image : none;
  }
};

} // namespace

TEST_F(PhScene2dRender, ASpriteLandsWhereTheCameraSaysItIs) {
  Fixture f;
  f.addSprite("Red", {1.0f, 0.0f}, f.red);
  const PhImage &picture = f.render();
  ASSERT_TRUE(picture.isValid());

  // The square spans x 0.5..1.5, y -0.5..0.5: pixels 125..175, 25..75.
  const PhVector2f center = f.camera->worldToPixel({1.0f, 0.0f});
  EXPECT_NEAR(center.x(), 150.0f, 1e-3f);
  const PhColor inside = picture.getPixel(150, 50);
  EXPECT_GT(inside.r, 0.9f);
  EXPECT_LT(inside.b, 0.1f);
  EXPECT_LT(picture.getPixel(100, 50).r, 0.1f) << "the middle is background";
  EXPECT_LT(picture.getPixel(150, 10).r, 0.1f) << "above the square";
  EXPECT_GT(picture.getPixel(127, 27).r, 0.9f) << "just inside its corner";
  EXPECT_LT(picture.getPixel(122, 50).r, 0.1f) << "just outside its left edge";
}

TEST_F(PhScene2dRender, SortingOrderDecidesWhatIsOnTop) {
  Fixture f;
  // Added second, so in tree order the blue one would be on top.
  auto *red = f.addSprite("Red", {0.0f, 0.0f}, f.red, 1);
  f.addSprite("Blue", {0.0f, 0.0f}, f.blue, 0);
  EXPECT_GT(f.render().getPixel(100, 50).r, 0.9f) << "the higher order on top";
  EXPECT_EQ(f.scene.pickNode({0.0f, 0.0f}), red->getNode());

  red->setSortingOrder(0);
  EXPECT_GT(f.render().getPixel(100, 50).b, 0.9f)
      << "equal orders: the later in the tree on top";
  EXPECT_EQ(f.scene.pickNode({0.0f, 0.0f})->getName(), "Blue");
  EXPECT_EQ(f.scene.pickNode({1.5f, 0.0f}), nullptr);
}

TEST_F(PhScene2dRender, AnInactiveNodeIsNeitherDrawnNorPicked) {
  Fixture f;
  auto *red = f.addSprite("Red", {0.0f, 0.0f}, f.red);
  red->getNode()->setActive(false);
  const PhImage &picture = f.render();
  EXPECT_LT(picture.getPixel(100, 50).r, 0.1f);
  EXPECT_EQ(f.scene.pickNode({0.0f, 0.0f}), nullptr);
}

TEST_F(PhScene2dRender, ARectanglePicksWhatItTouches) {
  Fixture f;
  f.addSprite("Left", {-1.5f, 0.0f}, f.red);
  f.addSprite("Right", {1.5f, 0.0f}, f.blue);
  const auto picked = f.scene.pickNodesInRect({-1.2f, -0.2f}, {0.5f, 0.2f});
  ASSERT_EQ(picked.size(), 1u);
  EXPECT_EQ(picked[0]->getName(), "Left");
}

// The picture's top row is the sprite's top (y up in the world, row 0 at the
// top of the image), and a flip mirrors it.
TEST_F(PhScene2dRender, APictureIsTheRightWayUp) {
  Fixture f;
  PhImage image(50, 50, PhPixelFormat::RGBA8);
  for (int y = 0; y < 50; ++y)
    for (int x = 0; x < 50; ++x)
      image.setPixel(x, y,
                     y < 25 ? PhColor(0.0f, 1.0f, 0.0f, 1.0f)
                            : PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setMinFilter(PhTextureFilter::Nearest);
  texture->setMagFilter(PhTextureFilter::Nearest);
  texture->pushImage(std::make_shared<PhImage>(std::move(image)));
  texture->update();
  auto *sprite = f.addSprite("Split", {0.0f, 0.0f}, texture);

  // The square covers pixel rows 25..75; its upper half is rows 25..50.
  const PhImage &upright = f.render();
  EXPECT_GT(upright.getPixel(100, 35).g, 0.9f) << "the top of the picture";
  EXPECT_GT(upright.getPixel(100, 65).r, 0.9f) << "the bottom of the picture";

  sprite->setFlipY(true);
  const PhImage &flipped = f.render();
  EXPECT_GT(flipped.getPixel(100, 35).r, 0.9f);
  EXPECT_GT(flipped.getPixel(100, 65).g, 0.9f);
}
