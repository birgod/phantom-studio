#include <PhEngine.hpp>
#include <command/PhCommandServer.hpp>
#include <command/property/PhPropertyEditSession.hpp>
#include <resource/output/PhOutputResource.hpp>
#include <resource/output/PhWindowOutputResource.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/PhSceneCompositeArchive.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhGuideLayerComponent.hpp>
#include <scene/composite/components/PhOutputLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>

#include <memory>

#include <gtest/gtest.h>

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
  PhSceneComposite scene;
  auto *node =
      scene.getRootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
  node->addComponent(std::make_shared<PhCanvasLayerComponent>());

  EXPECT_FLOAT_EQ(node->size().x(), 1920.0f);
  EXPECT_FLOAT_EQ(node->size().y(), 1080.0f);
}

// The canvas is the resolution the content was authored at, so sending it out
// never resizes it -- even when nobody has chosen its size yet, and even when
// the device runs at something else. The compositor fits it instead.
TEST_F(PhNodeSizingTest, SendingACanvasOutLeavesItsSizeAlone) {
  PhSceneComposite scene;
  auto *node =
      scene.getRootLayer()->addChild(std::make_unique<PhLayer>("Main"));
  node->addComponent(std::make_shared<PhCanvasLayerComponent>());
  ASSERT_FALSE(node->hasAuthoredSize());

  auto output = std::make_shared<PhOutputLayerComponent>();
  auto *raw = output.get();
  node->addComponent(std::move(output));
  raw->setTarget(PhRef<PhOutputResource>(
      std::make_shared<PhWindowOutputResource>())); // a 1280x720 window

  EXPECT_FLOAT_EQ(node->size().x(), 1920.0f);
  EXPECT_FLOAT_EQ(node->size().y(), 1080.0f);
}

// A layer exists to put something on the surface it is on, so it starts by
// covering it.
TEST_F(PhNodeSizingTest, ANewLayerFillsItsParent) {
  PhSceneComposite scene;
  auto *canvas =
      scene.getRootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
  canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());

  auto *layer = canvas->addChild(std::make_unique<PhLayer>("Layer"));
  layer->addComponent(std::make_shared<PhRendererLayerComponent>());

  EXPECT_FLOAT_EQ(layer->size().x(), 1920.0f);
  EXPECT_FLOAT_EQ(layer->size().y(), 1080.0f);
}

// The way the editor actually builds a node: make it, fill it, then put it
// somewhere. A preference that depends on the parent cannot be answered until
// that last step, so asking only when the component is added means a layer
// added this way never learns what it joined -- which is what happened.
TEST_F(PhNodeSizingTest, ALayerFitsWhenItIsParentedAfterwards) {
  PhSceneComposite scene;
  auto *canvas =
      scene.getRootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
  canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());

  // Built and filled with no parent, exactly as the preset path does.
  auto layerOwned = std::make_unique<PhLayer>("Media Player");
  auto *layer = layerOwned.get();
  layer->addComponent(std::make_shared<PhRendererLayerComponent>());
  EXPECT_FALSE(layer->hasAuthoredSize()) << "nothing to fit to yet";

  canvas->insertChild(std::move(layerOwned), 0);
  EXPECT_FLOAT_EQ(layer->size().x(), 1920.0f);
  EXPECT_FLOAT_EQ(layer->size().y(), 1080.0f);
}

// An output is rigged before it is used. Adding one should not put anything on
// a wall before it has been pointed anywhere.
TEST_F(PhNodeSizingTest, ANewOutputStartsSwitchedOff) {
  PhSceneComposite scene;
  auto *node =
      scene.getRootLayer()->addChild(std::make_unique<PhLayer>("Projector L"));
  node->addComponent(std::make_shared<PhCanvasLayerComponent>());
  auto output = std::make_shared<PhOutputLayerComponent>();
  auto *raw = output.get();
  node->addComponent(std::move(output));

  EXPECT_FALSE(raw->isOutputEnabled());
}

// The load path sets a node's size either side of adding its components, so
// the rule has to be "fill in", never "correct". A restored scene that came
// back at the component's default instead of its own size would be a silent
// edit to someone's work.
TEST_F(PhNodeSizingTest, AChosenSizeIsNeverOverruled) {
  PhSceneComposite scene;

  // Chosen first, as a load that applies properties before components does.
  auto *before =
      scene.getRootLayer()->addChild(std::make_unique<PhLayer>("Before"));
  before->setSize({640.0f, 480.0f});
  before->addComponent(std::make_shared<PhCanvasLayerComponent>());
  EXPECT_FLOAT_EQ(before->size().x(), 640.0f);
  EXPECT_FLOAT_EQ(before->size().y(), 480.0f);

  // Chosen after, as a load that applies them the other way round does.
  auto *after =
      scene.getRootLayer()->addChild(std::make_unique<PhLayer>("After"));
  after->addComponent(std::make_shared<PhCanvasLayerComponent>());
  after->setSize({640.0f, 480.0f});
  EXPECT_FLOAT_EQ(after->size().x(), 640.0f);
  EXPECT_FLOAT_EQ(after->size().y(), 480.0f);
}

// A node saved at exactly the bare default is still a node whose size someone
// chose. Marking the choice rather than comparing against the default is what
// keeps that true.
TEST_F(PhNodeSizingTest, ChoosingTheDefaultSizeStillCounts) {
  PhSceneComposite scene;
  auto *node =
      scene.getRootLayer()->addChild(std::make_unique<PhLayer>("Node"));
  ASSERT_FALSE(node->hasAuthoredSize());

  node->setSize(node->size()); // the same value it already had
  EXPECT_TRUE(node->hasAuthoredSize());

  node->addComponent(std::make_shared<PhCanvasLayerComponent>());
  EXPECT_FLOAT_EQ(node->size().x(), 100.0f) << "the default was chosen";
}

// Reported: a layer's size, written from MCP as exactly what the layer had
// proposed (its parent's size), was replaced by the movie's resolution when the
// movie arrived. A discrete edit to an unchanged value made no command and --
// unlike the same edit made as a gesture -- never reached the setter, so the
// size was never chosen.
TEST_F(PhNodeSizingTest, WritingTheProposedSizeChoosesIt) {
  PhSceneComposite scene;
  auto *canvas =
      scene.getRootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
  canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
  auto *layer = canvas->addChild(std::make_unique<PhLayer>("Sprite"));
  layer->addComponent(std::make_shared<PhRendererLayerComponent>());
  ASSERT_FALSE(layer->hasAuthoredSize());

  PhCommandServer commands;
  PhPropertyEditSession session;
  session.apply(&commands, layer, "size",
                PhVariant(std::make_shared<PhVector2f>(layer->size())));
  EXPECT_TRUE(layer->hasAuthoredSize());
  EXPECT_FALSE(commands.canUndo()) << "nothing changed, so nothing to undo";

  layer->setSizeIfUnauthored({1920.0f, 818.0f}); // the movie arrives
  EXPECT_FLOAT_EQ(layer->size().x(), 1920.0f);
  EXPECT_FLOAT_EQ(layer->size().y(), 1080.0f);
}

// Reported: a media player comes back at the wrong size after a save and
// reload. The fit ran when the media finally loaded -- a second after the file
// opened -- and overwrote the size the file had just restored.
//
// The distinction that fixes it: a restored size was *chosen*, so nothing may
// fill it in afterwards.
TEST_F(PhNodeSizingTest, ContentNeverResizesARestoredNode) {
  PhSceneComposite scene;
  auto *canvas =
      scene.getRootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
  canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());

  auto *layer = canvas->addChild(std::make_unique<PhLayer>("Media Player"));
  layer->addComponent(std::make_shared<PhRendererLayerComponent>());
  ASSERT_FALSE(layer->hasAuthoredSize()) << "the parent fit only filled it in";

  // What loading a scene does: apply the saved size.
  layer->setSize({480.0f, 270.0f});
  ASSERT_TRUE(layer->hasAuthoredSize());

  // What the media does when it finally arrives, a second later.
  layer->setSizeIfUnauthored({1920.0f, 1080.0f});
  EXPECT_FLOAT_EQ(layer->size().x(), 480.0f)
      << "the restored size was overwritten by the content";
  EXPECT_FLOAT_EQ(layer->size().y(), 270.0f);
}

// The other half: while nobody has chosen, content may keep sizing the node --
// that is what makes a newly dropped movie appear at its own resolution, and
// what lets swapping the source resize it again.
TEST_F(PhNodeSizingTest, ContentKeepsSizingAnUnchosenNode) {
  PhSceneComposite scene;
  auto *canvas =
      scene.getRootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
  canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());

  auto *layer = canvas->addChild(std::make_unique<PhLayer>("Media Player"));
  layer->addComponent(std::make_shared<PhRendererLayerComponent>());
  EXPECT_FLOAT_EQ(layer->size().x(), 1920.0f) << "filled in from the parent";

  layer->setSizeIfUnauthored({640.0f, 480.0f}); // first movie
  EXPECT_FLOAT_EQ(layer->size().x(), 640.0f);

  layer->setSizeIfUnauthored({320.0f, 240.0f}); // a different one
  EXPECT_FLOAT_EQ(layer->size().x(), 320.0f);

  layer->setSize({100.0f, 100.0f}); // and then a person
  layer->setSizeIfUnauthored({320.0f, 240.0f});
  EXPECT_FLOAT_EQ(layer->size().x(), 100.0f) << "the fit fought the author";
}

// Reported: a guide added to a mapping surface stayed 100x100. A lattice is
// only useful over the whole surface.
TEST_F(PhNodeSizingTest, AGuideCoversWhatItGuides) {
  PhSceneComposite scene;
  auto *surface =
      scene.getRootLayer()->addChild(std::make_unique<PhLayer>("Projector L"));
  surface->setSize({1280.0f, 800.0f});
  surface->addComponent(std::make_shared<PhCanvasLayerComponent>());

  // Built, filled, then parented -- the way the editor does it.
  auto guideOwned = std::make_unique<PhLayer>("Guide");
  auto *guide = guideOwned.get();
  guide->addComponent(std::make_shared<PhGuideLayerComponent>());
  surface->insertChild(std::move(guideOwned), 0);

  EXPECT_FLOAT_EQ(guide->size().x(), 1280.0f);
  EXPECT_FLOAT_EQ(guide->size().y(), 800.0f);
}

// The same thing through the real archive, because that is where it bit: a
// simulated restore is not a restore. A size that survives the file has to
// survive the media loading a moment later too.
TEST_F(PhNodeSizingTest, ASavedSizeSurvivesTheReloadAndTheMedia) {
  PhArchive saved;
  {
    PhSceneComposite scene;
    auto *canvas =
        scene.getRootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());

    auto *layer = canvas->addChild(std::make_unique<PhLayer>("Media Player"));
    layer->addComponent(std::make_shared<PhRendererLayerComponent>());
    layer->setSize({480.0f, 270.0f}); // scaled down by hand
    saved = PhSceneCompositeArchive::saveScene(scene);
  }

  PhSceneComposite restored;
  ASSERT_TRUE(PhSceneCompositeArchive::loadScene(restored, saved));

  PhLayer *layer = nullptr;
  for (auto *canvas : restored.getCanvases())
    for (size_t i = 0; i < canvas->getChildCount(); ++i)
      if (canvas->getChild(i)->getName() == "Media Player")
        layer = canvas->getChild(i);
  ASSERT_NE(layer, nullptr) << "the layer did not come back at all";
  EXPECT_FLOAT_EQ(layer->size().x(), 480.0f) << "the file did not restore it";

  // And the media, arriving after the file opened, leaves it alone.
  layer->setSizeIfUnauthored({1920.0f, 1080.0f});
  EXPECT_FLOAT_EQ(layer->size().x(), 480.0f)
      << "the content overwrote what the file restored";
}
