#include <PhCanvasComponent2d.hpp>
#include <PhEngine.hpp>
#include <PhNode2d.hpp>
#include <PhOutputComponent2d.hpp>
#include <PhRendererComponent2d.hpp>
#include <PhScene2d.hpp>
#include <gtest/gtest.h>
#include <memory>

// Adding a component should leave the node at a size worth starting from. The
// alternative is what it used to be: everything arrives 100x100 and the first
// thing anyone does to any new node is fix its size.
//
// The rule this rests on is that a preference only ever fills in a size nobody
// has chosen, so none of this can overrule an author or a restored scene.
namespace {

class PhNodeSizingTest : public ::testing::Test {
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
      GTEST_SKIP() << "engine init failed";
  }
};

bool PhNodeSizingTest::_engineReady = false;

} // namespace

// Content has to be authored at some resolution, and the one nobody has to
// explain is the one everything else already is.
TEST_F(PhNodeSizingTest, ANewCanvasIs1080p) {
  PhScene2d scene;
  auto *node = new PhNode2d("Canvas");
  scene.getRootNode()->addChild(node);
  node->addComponent(std::make_shared<PhCanvasComponent2d>());

  EXPECT_FLOAT_EQ(node->size().x(), 1920.0f);
  EXPECT_FLOAT_EQ(node->size().y(), 1080.0f);
}

// An output starts at whatever its target type runs at, so the common case
// needs no typing.
TEST_F(PhNodeSizingTest, ANewOutputTakesItsTargetTypesSize) {
  PhScene2d scene;
  auto *node = new PhNode2d("Projector L");
  scene.getRootNode()->addChild(node);
  node->addComponent(std::make_shared<PhOutputComponent2d>());

  // The built-in window target: small enough not to cover the editor it was
  // rigged from.
  EXPECT_FLOAT_EQ(node->size().x(), 1280.0f);
  EXPECT_FLOAT_EQ(node->size().y(), 720.0f);
}

// A layer exists to put something on the surface it is on, so it starts by
// covering it.
TEST_F(PhNodeSizingTest, ANewLayerFillsItsParent) {
  PhScene2d scene;
  auto *canvas = new PhNode2d("Canvas");
  scene.getRootNode()->addChild(canvas);
  canvas->addComponent(std::make_shared<PhCanvasComponent2d>());

  auto *layer = new PhNode2d("Layer");
  canvas->addChild(layer);
  layer->addComponent(std::make_shared<PhRendererComponent2d>());

  EXPECT_FLOAT_EQ(layer->size().x(), 1920.0f);
  EXPECT_FLOAT_EQ(layer->size().y(), 1080.0f);
}

// The way the editor actually builds a node: make it, fill it, then put it
// somewhere. A preference that depends on the parent cannot be answered until
// that last step, so asking only when the component is added means a layer
// added this way never learns what it joined -- which is what happened.
TEST_F(PhNodeSizingTest, ALayerFitsWhenItIsParentedAfterwards) {
  PhScene2d scene;
  auto *canvas = new PhNode2d("Canvas");
  scene.getRootNode()->addChild(canvas);
  canvas->addComponent(std::make_shared<PhCanvasComponent2d>());

  // Built and filled with no parent, exactly as the preset path does.
  auto *layer = new PhNode2d("Media Player");
  layer->addComponent(std::make_shared<PhRendererComponent2d>());
  EXPECT_FALSE(layer->hasAuthoredSize()) << "nothing to fit to yet";

  canvas->insertChild(layer, 0);
  EXPECT_FLOAT_EQ(layer->size().x(), 1920.0f);
  EXPECT_FLOAT_EQ(layer->size().y(), 1080.0f);
}

// An output is rigged before it is used. Adding one should not put anything on
// a wall before it has been pointed anywhere.
TEST_F(PhNodeSizingTest, ANewOutputStartsSwitchedOff) {
  PhScene2d scene;
  auto *node = new PhNode2d("Projector L");
  scene.getRootNode()->addChild(node);
  auto output = std::make_shared<PhOutputComponent2d>();
  auto *raw = output.get();
  node->addComponent(std::move(output));

  EXPECT_FALSE(raw->isOutputEnabled());
}

// The load path sets a node's size either side of adding its components, so
// the rule has to be "fill in", never "correct". A restored scene that came
// back at the component's default instead of its own size would be a silent
// edit to someone's work.
TEST_F(PhNodeSizingTest, AChosenSizeIsNeverOverruled) {
  PhScene2d scene;

  // Chosen first, as a load that applies properties before components does.
  auto *before = new PhNode2d("Before");
  scene.getRootNode()->addChild(before);
  before->setSize({640.0f, 480.0f});
  before->addComponent(std::make_shared<PhCanvasComponent2d>());
  EXPECT_FLOAT_EQ(before->size().x(), 640.0f);
  EXPECT_FLOAT_EQ(before->size().y(), 480.0f);

  // Chosen after, as a load that applies them the other way round does.
  auto *after = new PhNode2d("After");
  scene.getRootNode()->addChild(after);
  after->addComponent(std::make_shared<PhCanvasComponent2d>());
  after->setSize({640.0f, 480.0f});
  EXPECT_FLOAT_EQ(after->size().x(), 640.0f);
  EXPECT_FLOAT_EQ(after->size().y(), 480.0f);
}

// A node saved at exactly the bare default is still a node whose size someone
// chose. Marking the choice rather than comparing against the default is what
// keeps that true.
TEST_F(PhNodeSizingTest, ChoosingTheDefaultSizeStillCounts) {
  PhScene2d scene;
  auto *node = new PhNode2d("Node");
  scene.getRootNode()->addChild(node);
  ASSERT_FALSE(node->hasAuthoredSize());

  node->setSize(node->size()); // the same value it already had
  EXPECT_TRUE(node->hasAuthoredSize());

  node->addComponent(std::make_shared<PhCanvasComponent2d>());
  EXPECT_FLOAT_EQ(node->size().x(), 100.0f) << "the default was chosen";
}

// The output's resolution is the node's size under another name, not a second
// copy of it: two numbers for one thing is two numbers that can disagree.
TEST_F(PhNodeSizingTest, ResolutionAndNodeSizeAreOneValue) {
  PhScene2d scene;
  auto *node = new PhNode2d("Projector L");
  scene.getRootNode()->addChild(node);
  auto output = std::make_shared<PhOutputComponent2d>();
  auto *raw = output.get();
  node->addComponent(std::move(output));

  raw->setResolution({3840, 2160});
  EXPECT_FLOAT_EQ(node->size().x(), 3840.0f);
  EXPECT_FLOAT_EQ(node->size().y(), 2160.0f);

  node->setSize({1280.0f, 800.0f});
  EXPECT_EQ(raw->getResolution().x(), 1280);
  EXPECT_EQ(raw->getResolution().y(), 800);

  // A surface dragged to very nearly a whole pixel is one someone meant to be
  // that pixel; reporting the number below it would just look wrong.
  node->setSize({1919.6f, 1079.7f});
  EXPECT_EQ(raw->getResolution().x(), 1920);
  EXPECT_EQ(raw->getResolution().y(), 1080);
}
