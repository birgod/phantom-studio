#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuServer.hpp>
#include <os/PhFilePath.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhSpriteSheetResource.hpp>
#include <scene/2d/PhNode2d.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/2d/PhScene2dRenderer.hpp>
#include <scene/2d/components/PhCameraComponent2d.hpp>
#include <scene/2d/components/PhSpriteComponent2d.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>

#include <gtest/gtest.h>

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
    if (!gs || !gs->device())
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
  EXPECT_EQ(f.scene.pickNode({0.0f, 0.0f}), red->node());

  red->setSortingOrder(0);
  EXPECT_GT(f.render().getPixel(100, 50).b, 0.9f)
      << "equal orders: the later in the tree on top";
  EXPECT_EQ(f.scene.pickNode({0.0f, 0.0f})->name(), "Blue");
  EXPECT_EQ(f.scene.pickNode({1.5f, 0.0f}), nullptr);
}

TEST_F(PhScene2dRender, AnInactiveNodeIsNeitherDrawnNorPicked) {
  Fixture f;
  auto *red = f.addSprite("Red", {0.0f, 0.0f}, f.red);
  red->node()->setActive(false);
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
  EXPECT_EQ(picked[0]->name(), "Left");
}

// Only what a camera may see is drawn: what comes into view is there, however
// it got there, and what is half in it is not left out.
TEST_F(PhScene2dRender, WhatComesIntoViewIsDrawn) {
  Fixture f;
  auto *sprite = f.addSprite("Red", {5.0f, 0.0f}, f.red);
  PhNode2d *node = sprite->node();
  const auto isRed = [&](int x, int y) {
    return f.render().getPixel(x, y).r > 0.9f;
  };
  EXPECT_FALSE(isRed(198, 50));
  node->setPosition({2.4f, 0.0f});
  EXPECT_TRUE(isRed(198, 50)) << "a tenth of it is in view";
  EXPECT_FALSE(isRed(190, 50));

  // With what it is under.
  PhNode2d *group = f.scene.createNode("Group");
  group->setPosition({10.0f, 0.0f});
  node->moveTo(*group);
  EXPECT_FALSE(isRed(198, 50));
  group->setPosition({-1.4f, 0.0f});
  EXPECT_TRUE(isRed(150, 50));

  // As the camera turns: at the corner of what it sees.
  group->setPosition({0.0f, 0.0f});
  node->setPosition({0.0f, 2.3f});
  EXPECT_FALSE(isRed(100, 2));
  f.camera->node()->setRotation(90.0f);
  EXPECT_TRUE(isRed(195, 50));
  f.camera->node()->setRotation(0.0f);
  EXPECT_FALSE(isRed(195, 50));

  // And as the picture grows, which nobody tells of.
  auto texture = solid(50, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  sprite->setTexture(PhRef<PhTextureResource>(texture));
  node->setPosition({2.6f, 0.0f});
  EXPECT_FALSE(isRed(198, 50));
  PhImage larger(100, 100, PhPixelFormat::RGBA8);
  for (int y = 0; y < 100; ++y)
    for (int x = 0; x < 100; ++x)
      larger.setPixel(x, y, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  texture->pushImage(std::make_shared<PhImage>(std::move(larger)));
  texture->update();
  EXPECT_TRUE(isRed(198, 50));
  EXPECT_EQ(f.scene.pickNode({1.9f, 0.9f}), node);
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

// A sheet shows one of its pictures, and is as large as that.
TEST_F(PhScene2dRender, ASheetShowsOneOfItsPictures) {
  Fixture f;
  // Three beside one another, 50 pixels each.
  PhImage image(150, 50, PhPixelFormat::RGBA8);
  for (int y = 0; y < 50; ++y)
    for (int x = 0; x < 150; ++x)
      image.setPixel(x, y,
                     x < 50    ? PhColor(1.0f, 0.0f, 0.0f, 1.0f)
                     : x < 100 ? PhColor(0.0f, 1.0f, 0.0f, 1.0f)
                               : PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->pushImage(std::make_shared<PhImage>(std::move(image)));
  texture->update();
  auto *sprite = f.addSprite("Sheet", {0.0f, 0.0f}, texture);
  sprite->setColumns(3);
  sprite->setFrame(1);
  EXPECT_NEAR(sprite->size().x(), 1.0f, 1e-4f);
  EXPECT_NEAR(sprite->size().y(), 1.0f, 1e-4f);

  // The square covers pixel columns 75..125.
  const PhImage &picture = f.render();
  for (int x : {77, 100, 122}) {
    EXPECT_GT(picture.getPixel(x, 50).g, 0.9f) << x;
    EXPECT_LT(picture.getPixel(x, 50).r, 0.1f) << x;
    EXPECT_LT(picture.getPixel(x, 50).b, 0.1f) << x;
  }
  EXPECT_LT(picture.getPixel(70, 50).r, 0.1f) << "nothing beside it";

  // A pixel of the whole sheet is where that one is seen.
  const PhVector2f middle = sprite->pixelToWorld({75.0f, 25.0f});
  EXPECT_NEAR(middle.x(), 0.0f, 1e-4f);
  EXPECT_NEAR(middle.y(), 0.0f, 1e-4f);
  const PhVector2f pixel = sprite->worldToPixel({0.5f, 0.5f});
  EXPECT_NEAR(pixel.x(), 100.0f, 1e-2f);
  EXPECT_NEAR(pixel.y(), 0.0f, 1e-2f);
}

// Of a picture packed without its empty edges, what there is of it is where it
// was, and it is as large as before.
TEST_F(PhScene2dRender, ATrimmedPictureStaysInItsPlace) {
  Fixture f;
  // 50 by 50 pixels, of which 20 by 30 are in the sheet, 10 from the top left.
  const std::filesystem::path path =
      std::filesystem::temp_directory_path() / "ph-trimmed-sheet-2d.json";
  std::ofstream(path) << R"({"frames": {"a.png": {
    "frame": {"x": 5, "y": 5, "w": 20, "h": 30}, "trimmed": true,
    "spriteSourceSize": {"x": 10, "y": 10, "w": 20, "h": 30},
    "sourceSize": {"w": 50, "h": 50}}}, "meta": {"size": {"w": 50, "h": 50}}})";
  auto sheet = std::make_shared<PhSpriteSheetResource>();
  sheet->loadSource(PhFilePath::toUtf8(path));
  sheet->load();
  std::error_code error;
  std::filesystem::remove(path, error);
  ASSERT_EQ(sheet->frameCount(), 1) << sheet->status().message;
  auto *sprite = f.addSprite("Trimmed", {0.0f, 0.0f}, f.red);
  sprite->setSheet(PhRef<PhSpriteSheetResource>(sheet));
  EXPECT_NEAR(sprite->size().x(), 1.0f, 1e-4f);
  EXPECT_NEAR(sprite->size().y(), 1.0f, 1e-4f);

  // The square would cover 75..125 and 25..75.
  const auto covers = [&](int left, int top, int right, int bottom) {
    const PhImage &picture = f.render();
    for (const int x : {left + 1, right - 2})
      for (const int y : {top + 1, bottom - 2})
        EXPECT_GT(picture.getPixel(x, y).r, 0.9f) << x << "," << y;
    EXPECT_LT(picture.getPixel(left - 2, top + 5).r, 0.1f);
    EXPECT_LT(picture.getPixel(right + 1, top + 5).r, 0.1f);
    EXPECT_LT(picture.getPixel(left + 5, top - 2).r, 0.1f);
    EXPECT_LT(picture.getPixel(left + 5, bottom + 1).r, 0.1f);
  };
  covers(85, 35, 105, 65);
  sprite->setFlipX(true);
  covers(95, 35, 115, 65);
}

// The editor's view is not black: it is cleared to its background with a grid
// of world units over it, the axes through the origin coloured; a camera's
// picture has none of it.
TEST_F(PhScene2dRender, TheEditorsViewHasAGridAndTheCamerasDoesNot) {
  Fixture f;
  f.scene.setViewCenter({0.0f, 0.0f});
  f.scene.setViewScale(50.0f); // a unit is 50 pixels: lines every unit
  f.renderer.setSize(kWidth, kHeight);
  ASSERT_TRUE(f.renderer.renderEditor(f.scene));
  const PhImage *view = f.renderer.image();
  ASSERT_NE(view, nullptr);

  const PhColor background = PhScene2dRenderer::editorBackground();
  const PhColor empty = view->getPixel(125, 25);
  EXPECT_NEAR(empty.r, background.r, 0.02f) << "between the lines";
  EXPECT_GT(empty.r, 0.1f) << "not black";

  // x = 1 falls on pixel column 150, between 149 and 150.
  const float line =
      std::max(view->getPixel(149, 25).r, view->getPixel(150, 25).r);
  EXPECT_GT(line, background.r + 0.03f) << "a line every unit";

  // The y axis (x = 0) on column 100 is green, the x axis (y = 0) on row 50
  // red.
  // A line on a pixel boundary covers the two pixels beside it.
  auto stronger = [&](int x0, int y0, int x1, int y1, auto channel) {
    const PhColor a = view->getPixel(x0, y0), b = view->getPixel(x1, y1);
    return channel(a) >= channel(b) ? a : b;
  };
  const PhColor yAxis =
      stronger(99, 25, 100, 25, [](const PhColor &c) { return c.g; });
  EXPECT_GT(yAxis.g, yAxis.r + 0.1f);
  const PhColor xAxis =
      stronger(125, 49, 125, 50, [](const PhColor &c) { return c.r; });
  EXPECT_GT(xAxis.r, xAxis.g + 0.1f);

  // Through the camera (cleared black, x = 1 on column 150 too): no grid.
  const PhImage &picture = f.render();
  EXPECT_LT(picture.getPixel(150, 25).r, 0.02f);
  EXPECT_LT(picture.getPixel(100, 25).g, 0.02f);
}

// On an enlarged screen: the same part of the world, in more pixels, with the
// lines as wide as they were.
TEST_F(PhScene2dRender, AFinerPictureShowsTheSameView) {
  Fixture f;
  f.addSprite("Red", {1.0f, 0.0f}, f.red);
  f.scene.setViewCenter({0.0f, 0.0f});
  f.scene.setViewScale(50.0f);
  f.renderer.setSize(kWidth * 2, kHeight * 2, 2.0f);
  ASSERT_TRUE(f.renderer.renderEditor(f.scene));
  EXPECT_EQ(f.scene.viewportWidth(), kWidth);
  EXPECT_EQ(f.scene.viewportHeight(), kHeight);
  EXPECT_FLOAT_EQ(f.scene.viewScale(), 50.0f);
  const PhImage *view = f.renderer.image();
  ASSERT_NE(view, nullptr);

  // The square is over 125..175 and 25..75 of the view.
  EXPECT_GT(view->getPixel(252, 52).r, 0.9f);
  EXPECT_GT(view->getPixel(347, 147).r, 0.9f);
  EXPECT_LT(view->getPixel(247, 60).r, 0.4f);
  EXPECT_LT(view->getPixel(352, 60).r, 0.4f);

  // The y axis is 1.5 of the view's pixels wide: three of the picture's.
  float most = 0.0f, sum = 0.0f;
  for (int x = 194; x < 206; ++x) {
    const PhColor c = view->getPixel(x, 50);
    most = std::max(most, c.g - c.r);
    sum += std::max(c.g - c.r, 0.0f);
  }
  EXPECT_GT(most, 0.1f);
  EXPECT_NEAR(sum / most, 3.0f, 0.3f);
}
TEST_F(PhScene2dRender, AnAxisOutOfViewStaysOnTheEdgeTowardTheOrigin) {
  Fixture f;
  // The origin is far down and to the left: the x axis is below the bottom
  // edge, the y axis left of the left edge.
  f.scene.setViewCenter({1000.0f, 1000.0f});
  f.scene.setViewScale(50.0f);
  f.renderer.setSize(kWidth, kHeight);
  ASSERT_TRUE(f.renderer.renderEditor(f.scene));
  const PhImage *view = f.renderer.image();
  ASSERT_NE(view, nullptr);

  const PhColor bottom = view->getPixel(kWidth / 2 + 25, kHeight - 1);
  EXPECT_GT(bottom.r, bottom.g + 0.1f) << "the x axis on the bottom edge";
  const PhColor left = view->getPixel(0, kHeight / 2 + 25);
  EXPECT_GT(left.g, left.r + 0.1f) << "the y axis on the left edge";

  // The opposite edges show no axis.
  const PhColor top = view->getPixel(kWidth / 2 + 25, 0);
  EXPECT_LT(std::abs(top.r - top.g), 0.05f);
  const PhColor right = view->getPixel(kWidth - 1, kHeight / 2 + 25);
  EXPECT_LT(std::abs(right.r - right.g), 0.05f);
}
