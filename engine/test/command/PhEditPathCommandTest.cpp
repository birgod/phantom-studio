#include "command/property/PhEditPathCommand.hpp"

#include "PhEngine.hpp"
#include "animation/PhTimeline.hpp"
#include "command/PhCommandFollower.hpp"
#include "command/PhCommandServer.hpp"
#include "expression/PhObjectExpressions.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhShapeModifierLayerComponents.hpp"
#include "scene/composite/components/PhShapePartLayerComponents.hpp"
#include "scene/composite/components/PhTimelineLayerComponent.hpp"

#include <memory>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

// A layer goes along with its path, and nothing looks different for it.
namespace {

using Fill = PhShapeLayerComponent::Fill;

void expectNear(const PhVector2f &a, const PhVector2f &b, float eps = 2e-2f) {
  EXPECT_NEAR(a.x(), b.x(), eps);
  EXPECT_NEAR(a.y(), b.y(), eps);
}
void expectNear(const std::vector<PhVector2f> &a,
                const std::vector<PhVector2f> &b) {
  ASSERT_EQ(a.size(), b.size());
  for (size_t i = 0; i < a.size(); ++i)
    expectNear(a[i], b[i]);
}

PhVector2f inWorld(const PhLayer &layer, const PhVector2f &at) {
  const PhMatrix4f m = layer.renderMatrix();
  return {m(0, 0) * at.x() + m(0, 1) * at.y() + m(0, 3),
          m(1, 0) * at.x() + m(1, 1) * at.y() + m(1, 3)};
}

// A path that reaches to all sides of its layer, but for its top.
class PhEditPathCommandTest : public ::testing::Test {
protected:
  void SetUp() override {
    auto &engine = PhEngine::instance();
    if (!engine.findSubsystem<PhCommandServer>())
      engine.registerSubsystem(std::make_unique<PhCommandServer>());
    commands = engine.findSubsystem<PhCommandServer>();
    commands->clear();
    layer = scene.rootLayer()->createChild("Path");
    layer->setSize({400.0f, 200.0f});
    layer->setPosition({30.0f, -20.0f});
    layer->setRotation(25.0f);
    layer->setScale({1.5f, 0.75f});
    layer->addComponent(std::make_shared<PhRendererLayerComponent>());
    shape = std::make_shared<PhShapeLayerComponent>();
    shape->setKind(PhShapeLayerComponent::Kind::Path);
    PhVectorShape2d path;
    path.setPoints({{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 0.5f}, {0.0f, 0.5f}});
    shape->setVectorShape(path);
    layer->addComponent(shape);
  }
  void TearDown() override { commands->clear(); }

  // As the point editor does: there first, then told.
  void movePoint(int index, const PhVector2f &to, uint64_t mergeKey = 0) {
    const PhVectorShape2d before = shape->vectorShape();
    PhVectorShape2d after = before;
    after.setPoint(index, to);
    shape->setVectorShape(after);
    seen = whereItIs();
    commands->execute(
        std::make_unique<PhEditPathCommand>(*shape, before, mergeKey));
  }
  std::vector<PhVector2f> whereItIs() const {
    std::vector<PhVector2f> places;
    for (const PhVector2f &point : shape->vectorShape().points())
      places.push_back(inWorld(*layer, point));
    if (shape->hasGradient()) {
      places.push_back(inWorld(*layer, shape->gradientStart()));
      places.push_back(inWorld(*layer, shape->gradientEnd()));
    }
    return places;
  }
  void expectLeftAlone() {
    movePoint(2, {2.0f, 0.5f});
    expectNear(layer->size(), {400.0f, 200.0f});
    expectNear(layer->pivot(), {0.5f, 0.5f});
    expectNear(shape->vectorShape().point(2), {2.0f, 0.5f});
    commands->undo();
    EXPECT_FALSE(commands->canUndo());
    expectNear(shape->vectorShape().point(2), {1.0f, 0.5f});
  }

  PhCommandServer *commands = nullptr;
  PhSceneComposite scene;
  PhLayer *layer = nullptr;
  std::shared_ptr<PhShapeLayerComponent> shape;
  std::vector<PhVector2f> seen; // before the layer went along
};

} // namespace

TEST_F(PhEditPathCommandTest, TheLayerGrowsAndEverythingStaysWhereItIs) {
  shape->setFill(Fill::Linear);
  shape->setGradientStart({0.1f, 0.2f});
  shape->setGradientEnd({0.9f, 0.4f});
  const auto before = whereItIs();
  const PhVector2f position = layer->position();

  movePoint(2, {1.5f, 1.25f});
  expectNear(layer->size(), {600.0f, 250.0f});
  expectNear(layer->pivot(), {0.5f, 0.5f});
  EXPECT_EQ(layer->rotation(), 25.0f);
  expectNear(whereItIs(), seen);
  expectNear(shape->vectorShape().point(2), {1.0f, 1.0f}, 1e-4f);
  // What is picked there is the layer.
  const PhVector2f by = inWorld(*layer, {0.98f, 0.98f});
  EXPECT_TRUE(layer->containsPoint(by));

  commands->undo();
  EXPECT_FALSE(commands->canUndo()) << "all of it is one step";
  expectNear(layer->size(), {400.0f, 200.0f});
  expectNear(layer->position(), position);
  expectNear(whereItIs(), before);
  commands->redo();
  expectNear(layer->size(), {600.0f, 250.0f});
  expectNear(whereItIs(), seen);
}

// Smaller again only where the path was at its side.
TEST_F(PhEditPathCommandTest, ASideThePathDoesNotReachToStays) {
  movePoint(2, {1.0f, 0.75f}); // the top is further up
  expectNear(layer->size(), {400.0f, 200.0f});
  movePoint(0, {0.0f, 0.25f});
  movePoint(1, {1.0f, 0.25f}); // now the lowest is at a quarter
  expectNear(layer->size(), {400.0f, 150.0f});
  expectNear(whereItIs(), seen);
}

TEST_F(PhEditPathCommandTest, HandlesGoAlong) {
  PhVectorShape2d round = shape->vectorShape();
  PhSpline2f outline = round.outline();
  outline.toBezier();
  outline.setSmooth(2, true);
  round.setOutline(outline);
  shape->setVectorShape(round);
  movePoint(1, {1.5f, -0.5f});
  const auto knot = shape->vectorShape().knots()[2];
  ASSERT_GT(knot.outTangent.norm(), 0.0f);
  const auto was = round.knots()[2];
  expectNear(PhVector2f(knot.outTangent.cwiseProduct(layer->size())),
             PhVector2f(was.outTangent.cwiseProduct(PhVector2f(400.f, 200.f))));
  expectNear(PhVector2f(knot.inTangent.cwiseProduct(layer->size())),
             PhVector2f(was.inTangent.cwiseProduct(PhVector2f(400.f, 200.f))));
}

TEST_F(PhEditPathCommandTest, FillsLinesAndCopiesGoAlong) {
  auto fill = std::make_shared<PhShapeFillLayerComponent>();
  fill->setFill(Fill::Radial);
  fill->setGradientStart({0.5f, 0.25f});
  fill->setGradientEnd({1.0f, 0.25f});
  layer->addComponent(fill);
  auto repeater = std::make_shared<PhShapeRepeaterLayerComponent>();
  repeater->setAnchor({0.25f, 0.75f});
  layer->addComponent(repeater);
  const PhVector2f start = inWorld(*layer, fill->gradientStart()),
                   end = inWorld(*layer, fill->gradientEnd()),
                   anchor = inWorld(*layer, repeater->anchor());
  movePoint(0, {-1.0f, -0.5f});
  expectNear(layer->size(), {800.0f, 300.0f});
  expectNear(inWorld(*layer, fill->gradientStart()), start);
  expectNear(inWorld(*layer, fill->gradientEnd()), end);
  expectNear(inWorld(*layer, repeater->anchor()), anchor);
  commands->undo();
  expectNear(repeater->anchor(), {0.25f, 0.75f}, 1e-4f);
}

// It turns about where it did, and what is under it is where it was.
TEST_F(PhEditPathCommandTest, WithLayersUnderItThePivotStays) {
  PhLayer *child = layer->createChild("Child");
  child->setPosition({10.0f, 20.0f});
  const PhVector2f was = inWorld(*child, {0.5f, 0.5f});
  const PhVector2f position = layer->position();
  movePoint(2, {1.5f, 1.25f});
  expectNear(layer->size(), {600.0f, 250.0f});
  EXPECT_EQ(layer->position(), position);
  expectNear(layer->pivot(), {1.0f / 3.0f, 0.4f}, 1e-4f);
  expectNear(whereItIs(), seen);
  expectNear(inWorld(*child, {0.5f, 0.5f}), was);
}

TEST_F(PhEditPathCommandTest, APivotThatWasPutSomewhereStaysThere) {
  layer->setPivot({0.0f, 1.0f});
  const PhVector2f was = inWorld(*layer, layer->pivot());
  movePoint(0, {-0.5f, -0.5f});
  expectNear(layer->size(), {600.0f, 300.0f});
  expectNear(inWorld(*layer, layer->pivot()), was);
  expectNear(whereItIs(), seen);
}

TEST_F(PhEditPathCommandTest, NudgesAreOneStep) {
  movePoint(2, {1.1f, 0.5f}, 7);
  movePoint(2, {1.1f, 0.5f}, 7); // of the layer as it is by now
  movePoint(3, {0.5f, 0.5f}, 7); // the layer stays
  expectNear(whereItIs(), seen);
  const auto last = whereItIs();
  const PhVector2f size = layer->size();
  EXPECT_NEAR(size.x(), 484.0f, 0.05f);
  commands->undo();
  EXPECT_FALSE(commands->canUndo());
  expectNear(layer->size(), {400.0f, 200.0f});
  expectNear(layer->position(), {30.0f, -20.0f});
  expectNear(shape->vectorShape().point(2), {1.0f, 0.5f}, 1e-4f);
  commands->redo();
  expectNear(layer->size(), size);
  expectNear(whereItIs(), last);
}

// The first of them changed nothing but the path.
TEST_F(PhEditPathCommandTest, NudgesThatReachASideAreOneStepToo) {
  movePoint(2, {0.9f, 0.5f}, 7);
  movePoint(2, {1.5f, 0.5f}, 7);
  expectNear(layer->size(), {600.0f, 200.0f});
  commands->undo();
  EXPECT_FALSE(commands->canUndo());
  expectNear(layer->size(), {400.0f, 200.0f});
  expectNear(shape->vectorShape().point(2), {1.0f, 0.5f}, 1e-4f);
}

TEST_F(PhEditPathCommandTest, AFlatPathStillHasALayer) {
  PhVectorShape2d line;
  line.setClosed(false);
  line.setPoints({{0.0f, 0.0f}, {1.0f, 1.0f}});
  shape->setVectorShape(line);
  movePoint(1, {1.0f, 0.0f});
  expectNear(layer->size(), {400.0f, 1.0f});
  expectNear(whereItIs(), seen);
}

// ── Where something goes by the size ─────────────────────────────────────────

TEST_F(PhEditPathCommandTest, ASoftEdgeIsNotStretched) {
  shape->setFadeWidth(0.1f);
  expectLeftAlone();
}

TEST_F(PhEditPathCommandTest, ALayerWithSomethingElseOnItStays) {
  layer->addComponent(std::make_shared<PhCanvasLayerComponent>());
  expectLeftAlone();
}

TEST_F(PhEditPathCommandTest, AnExpressionOfTheSizeKeepsIt) {
  PhObjectExpressions::set(*layer, "size.x", "400");
  expectLeftAlone();
}

TEST_F(PhEditPathCommandTest, KeysOfThePathOrTheSizeKeepIt) {
  auto timeline = std::make_shared<PhTimelineLayerComponent>();
  scene.rootLayer()->createChild("Timeline")->addComponent(timeline);
  const auto key = [&](const PhObject &object, const char *property,
                       const char *type) {
    PhTimeline keyed;
    auto &track = keyed.addTrack(PhTimelineTrackKind::Animation);
    track.target = object.id();
    track.clips.emplace_back().animation.track(property, type);
    timeline->player().setTimeline(keyed);
  };
  key(*shape, "vectorShape", "VectorShape2d");
  expectLeftAlone();
  key(*layer, "size", "Vector2f");
  expectLeftAlone();

  // Where it is keyed only, its pivot stays where the keys take it.
  key(*layer, "position", "Vector2f");
  const PhVector2f position = layer->position();
  movePoint(2, {2.0f, 0.5f});
  expectNear(layer->size(), {800.0f, 200.0f});
  EXPECT_EQ(layer->position(), position);
  expectNear(layer->pivot(), {0.25f, 0.5f}, 1e-4f);
  expectNear(whereItIs(), seen);
}

// A path that this makes a key of is animated from then on: it does not take
// the layer along for once.
TEST_F(PhEditPathCommandTest, AnEditThatIsKeyedLeavesTheLayer) {
  struct Keys : PhCommandFollower {
    bool follows(PhObject &, std::string_view property) override {
      return property == "vectorShape";
    }
    std::unique_ptr<PhCommand> after(const PhCommand &) override {
      return nullptr;
    }
  };
  commands->setFollower(std::make_shared<Keys>());
  expectLeftAlone();
  commands->setFollower(nullptr);
  movePoint(2, {2.0f, 0.5f});
  expectNear(layer->size(), {800.0f, 200.0f});
}
