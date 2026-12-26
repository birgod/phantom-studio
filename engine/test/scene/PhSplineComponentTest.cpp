// Splines in a scene: their points, and what goes along them, stands on them
// or is drawn round them.

#include <command/PhReflectedCommand.hpp>
#include <command/node/PhAddSplinePointCommand.hpp>
#include <core/PhMesh3d.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhFollowSplineComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhSplineComponent3d.hpp>
#include <scene/3d/components/PhTubeComponent3d.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

PhVector3f axisOf(const PhNode3d &node, int axis) {
  const PhMatrix4f world = node.worldMatrix();
  return {world(0, axis), world(1, axis), world(2, axis)};
}
PhVector3f placeOf(const PhNode3d &node) { return axisOf(node, 3); }
void expectNear(const PhVector3f &a, const PhVector3f &b, float by = 1e-3f) {
  EXPECT_LT((a - b).norm(), by) << a.x() << " " << a.y() << " " << a.z();
}
PhQuaternionf turned(float x, float y, float z) {
  return PhQuaternionf::fromEulerYXZ(PhVector3f(x, y, z));
}

struct Line {
  PhScene3d scene;
  PhNode3d *node = scene.rootNode()->createChild("Spline");
  std::shared_ptr<PhSplineComponent3d> spline =
      std::make_shared<PhSplineComponent3d>();

  Line() { node->addComponent(spline); }
  PhNode3d *point(const PhVector3f &at) {
    PhNode3d *made = node->createChild("Point");
    made->transform().setPosition(at);
    made->addComponent(std::make_shared<PhSplinePointComponent3d>());
    return made;
  }
  // On `parent`, or right in the scene.
  std::shared_ptr<PhFollowSplineComponent3d> follow(PhNode3d *parent = {}) {
    PhNode3d *made =
        (parent ? parent : scene.rootNode())->createChild("Follower");
    auto follower = std::make_shared<PhFollowSplineComponent3d>();
    follower->setSpline(PhRef<PhNode3d>(node));
    made->addComponent(follower);
    scene.rootNode()->loadNode();
    return follower;
  }
};

} // namespace

TEST(PhSplineComponent, GoesThroughThePointsRightUnderIt) {
  Line line;
  line.scene.advanceContent(0.0);
  EXPECT_FALSE(line.spline->path()->isValid());
  EXPECT_EQ(line.spline->status().severity, PhSeverity::Info);
  line.point({0, 0, 0});
  PhNode3d *middle = line.point({0, 4, 1});
  PhNode3d *last = line.point({0, 0, 2});
  // Something else under it is not on it.
  line.node->createChild("Lamp")->transform().setPosition({9, 9, 9});
  middle->setActive(false);
  EXPECT_NEAR(line.spline->length(), 2.0f, 1e-4f);
  const auto path = line.spline->path();
  EXPECT_EQ(line.spline->path(), path) << "the same while nothing moves";
  line.scene.advanceContent(0.1);
  EXPECT_EQ(line.spline->status().severity, PhSeverity::Ok);

  // In the world, as long and as large as the node makes it.
  line.node->transform().setPosition({1, 0, 0});
  line.node->transform().setScale({3, 3, 3});
  last->transform().setScale({2, 2, 2});
  EXPECT_NEAR(line.spline->length(), 6.0f, 1e-3f);
  const auto end = line.spline->path()->at(6.0f);
  expectNear(end.position, {1, 0, 6});
  EXPECT_NEAR(end.size, 6.0f, 1e-3f);
  EXPECT_NEAR(line.spline->shape(PhMatrix4f::Identity()).points[1].size, 2.0f,
              1e-4f);

  middle->setActive(true);
  EXPECT_GT(line.spline->length(), 20.0f);
  EXPECT_EQ(PhSplineComponent3d::on(line.node), line.spline.get());
  line.spline->setEnabled(false);
  EXPECT_EQ(PhSplineComponent3d::on(line.node), nullptr);
}

TEST(PhSplineComponent, AreSavedAsTheyAreSet) {
  PhSplineComponent3d spline, spline2;
  spline.setClosed(true);
  spline.setUpright(false);
  PhReflectionArchive::load(
      &spline2, spline2.typeInfo(),
      PhReflectionArchive::save(&spline, spline.typeInfo()));
  EXPECT_TRUE(spline2.isClosed());
  EXPECT_FALSE(spline2.isUpright());

  PhSplinePointComponent3d point, point2;
  point.setCorner(true);
  PhReflectionArchive::load(
      &point2, point2.typeInfo(),
      PhReflectionArchive::save(&point, point.typeInfo()));
  EXPECT_TRUE(point2.isCorner());

  PhFollowSplineComponent3d follow, follow2;
  follow.setPosition(0.25);
  follow.setSpeed(-2.0);
  follow.setEnding(PhSplineEnding::Return);
  follow.setTurns(false);
  follow.setAxis({1, 0, 0});
  follow.setOffset({1, 2, 3});
  PhReflectionArchive::load(
      &follow2, follow2.typeInfo(),
      PhReflectionArchive::save(&follow, follow.typeInfo()));
  EXPECT_EQ(follow2.position(), 0.25);
  EXPECT_EQ(follow2.speed(), -2.0);
  EXPECT_EQ(follow2.ending(), PhSplineEnding::Return);
  EXPECT_FALSE(follow2.turns());
  EXPECT_EQ(follow2.axis(), PhVector3f(1, 0, 0));
  EXPECT_EQ(follow2.offset(), PhVector3f(1, 2, 3));

  PhTubeComponent3d tube, tube2;
  tube.setRadius(0.3f);
  tube.setSides(5);
  tube.setStep(0.7f);
  tube.setFrom(0.1f);
  tube.setTo(0.9f);
  tube.setCapped(false);
  PhReflectionArchive::load(&tube2, tube2.typeInfo(),
                            PhReflectionArchive::save(&tube, tube.typeInfo()));
  EXPECT_EQ(tube2.radius(), 0.3f);
  EXPECT_EQ(tube2.sides(), 5);
  EXPECT_EQ(tube2.step(), 0.7f);
  EXPECT_EQ(tube2.from(), 0.1f);
  EXPECT_EQ(tube2.to(), 0.9f);
  EXPECT_FALSE(tube2.isCapped());
}

// ── Going along ──────────────────────────────────────────────────────────────

TEST(PhFollowSpline, PutsItsNodeWhereItIsToldUnderAnyParent) {
  Line line;
  line.point({0, 0, 0});
  line.point({10, 0, 0});
  PhNode3d *cart = line.scene.rootNode()->createChild("Cart");
  cart->transform().setPosition({3, -2, 5});
  cart->transform().setRotation(turned(0.3f, 0.8f, -0.4f));
  cart->transform().setScale({2, 2, 2});
  auto follower = line.follow(cart);
  PhNode3d &node = *follower->node();
  follower->setPosition(0.3);
  line.scene.advanceContent(0.0);
  expectNear(placeOf(node), {3, 0, 0});
  expectNear(axisOf(node, 2), {2, 0, 0}); // its front the way it goes
  expectNear(axisOf(node, 1), {0, 2, 0});
  EXPECT_EQ(follower->status().severity, PhSeverity::Ok);

  follower->setOffset({1, 2, 0.5f});
  line.scene.advanceContent(0.0);
  expectNear(placeOf(node), {3.5f, 2, -1});

  // Another axis ahead, and still upright.
  follower->setOffset({0, 0, 0});
  for (const PhVector3f &axis :
       {PhVector3f(0, 0, -1), PhVector3f(1, 0, 0), PhVector3f(-1, 0, 0)}) {
    follower->setAxis(axis);
    line.scene.advanceContent(0.0);
    const PhVector3f ahead = axisOf(node, 0) * axis.x() +
                             axisOf(node, 1) * axis.y() +
                             axisOf(node, 2) * axis.z();
    expectNear(ahead, {2, 0, 0});
    expectNear(axisOf(node, 1), {0, 2, 0});
  }
}

TEST(PhFollowSpline, GoesOnByTheScenesTime) {
  Line line;
  line.point({0, 0, 0});
  line.point({0, 0, 1});
  line.point({0, 0, 10});
  auto follower = line.follow();
  const auto at = [&](double time) {
    line.scene.advanceContent(time);
    return placeOf(*follower->node()).z();
  };
  EXPECT_FALSE(follower->hasLiveContent());
  follower->setSpeed(2.0);
  EXPECT_TRUE(follower->hasLiveContent());
  follower->setPosition(0.1);
  EXPECT_NEAR(at(0.0), 1.0f, 1e-3f);
  EXPECT_NEAR(at(3.0), 7.0f, 1e-3f);
  EXPECT_NEAR(follower->progress(), 0.7, 1e-6);
  EXPECT_NEAR(at(5.0), 1.0f, 1e-3f); // from the beginning again
  EXPECT_NEAR(at(3.0), 7.0f, 1e-3f); // the same moment, the same place
  EXPECT_NEAR(at(36003.0), 7.0f, 1e-2f);
  follower->setEnding(PhSplineEnding::Return);
  EXPECT_NEAR(at(5.0), 9.0f, 1e-3f);
  EXPECT_NEAR(at(9.5), 0.0f, 1e-3f);
  EXPECT_NEAR(at(10.0), 1.0f, 1e-3f);
  follower->setEnding(PhSplineEnding::Stop);
  EXPECT_NEAR(at(5.0), 10.0f, 1e-3f);
  follower->setSpeed(-2.0);
  EXPECT_NEAR(at(5.0), 0.0f, 1e-3f);
  // The very end is the end, however it goes on.
  follower->setSpeed(0.0);
  follower->setPosition(1.0);
  follower->setEnding(PhSplineEnding::Repeat);
  EXPECT_NEAR(at(5.0), 10.0f, 1e-3f);
}

// Still on the spline as its node goes, with whoever holds the follower: with
// the node alone, and with a scene that was loaded.
TEST(PhFollowSpline, GoesWithItsNode) {
  std::shared_ptr<PhFollowSplineComponent3d> kept;
  {
    Line line;
    line.point({0, 0, 0});
    line.point({4, 0, 0});
    line.follow(line.scene.rootNode()->createChild("Cart"));
    line.scene.advanceContent(0.0);
  }
  {
    Line line;
    line.point({0, 0, 0});
    line.point({4, 0, 0});
    line.scene.load();
    line.scene.start();
    kept = line.follow();
    line.scene.advanceContent(0.0);
    EXPECT_EQ(kept->status().severity, PhSeverity::Ok);
  }
  EXPECT_EQ(kept->node(), nullptr);
}

TEST(PhFollowSpline, LeavesThePoseUnderItAsItWas) {
  Line line;
  line.point({5, 0, 0});
  PhNode3d *last = line.point({5, 0, 4});
  auto follower = line.follow();
  PhNode3d &node = *follower->node();
  node.transform().setPosition({1, 2, 3});
  const PhQuaternionf turn = turned(0.1f, 0.2f, 0.3f);
  node.transform().setRotation(turn);
  follower->setTurns(false);
  line.scene.advanceContent(0.0);
  expectNear(placeOf(node), {5, 0, 0});
  EXPECT_TRUE(node.transform().rotation().toEigen().isApprox(turn.toEigen()));
  ASSERT_TRUE(node.savedPose());
  expectNear(node.savedPose()->position(), {1, 2, 3});

  // Off it goes back, also where the spline is none any more.
  follower->setEnabled(false);
  expectNear(placeOf(node), {1, 2, 3});
  follower->setEnabled(true);
  line.scene.advanceContent(0.1);
  expectNear(placeOf(node), {5, 0, 0});
  last->setActive(false);
  line.scene.advanceContent(0.2);
  expectNear(placeOf(node), {1, 2, 3});
  EXPECT_EQ(follower->status().severity, PhSeverity::Warning);
  last->setActive(true);
  follower->setSpline({});
  line.scene.advanceContent(0.3);
  EXPECT_EQ(follower->status().severity, PhSeverity::Info);

  // One that would run away with its own spline.
  auto itself = std::make_shared<PhFollowSplineComponent3d>();
  itself->setSpline(PhRef<PhNode3d>(line.node));
  line.node->addComponent(itself);
  line.scene.advanceContent(0.4);
  EXPECT_EQ(itself->status().severity, PhSeverity::Error);
  expectNear(placeOf(*line.node), {0, 0, 0});
}

// ── Round it ─────────────────────────────────────────────────────────────────

TEST(PhTubeComponent, IsDrawnRoundItsOwnSplineOrAnothers) {
  Line line;
  line.point({0, 0, 0});
  PhNode3d *last = line.point({0, 0, 4});
  line.node->createNodeComponent("TubeComponent3d");
  auto *tube = line.node->getComponent<PhTubeComponent3d>();
  auto *mesh = line.node->getComponent<PhMeshComponent3d>();
  ASSERT_TRUE(tube);
  ASSERT_TRUE(mesh) << "it brings what draws it";
  EXPECT_TRUE(line.node->getComponent<PhMeshRendererComponent3d>());
  double now = 0.0;
  const auto drawn = [&](PhMeshComponent3d &of) {
    line.scene.advanceContent(now += 0.1);
    return of.drawnMesh() ? of.drawnMesh()->mesh() : nullptr;
  };
  tube->setRadius(0.5f);
  const auto first = drawn(*mesh);
  ASSERT_TRUE(first && first->isValid());
  EXPECT_NEAR(first->localBounds().max.z(), 4.0f, 1e-4f);
  EXPECT_NEAR(first->localBounds().max.y(), 0.5f, 1e-3f);
  // Nowhere else because the node is.
  line.node->transform().setPosition({7, 0, 0});
  EXPECT_EQ(drawn(*mesh), first);
  tube->setTo(0.5f);
  EXPECT_NEAR(drawn(*mesh)->localBounds().max.z(), 2.0f, 1e-3f);
  tube->setTo(1.0f);
  last->transform().setPosition({0, 0, 6});
  EXPECT_NEAR(drawn(*mesh)->localBounds().max.z(), 6.0f, 1e-3f);

  PhNode3d *other = line.scene.rootNode()->createChild("Other");
  other->createNodeComponent("TubeComponent3d");
  auto *there = other->getComponent<PhTubeComponent3d>();
  auto *thereMesh = other->getComponent<PhMeshComponent3d>();
  EXPECT_FALSE(drawn(*thereMesh) && drawn(*thereMesh)->isValid());
  EXPECT_EQ(there->status().severity, PhSeverity::Info);
  there->setSpline(PhRef<PhNode3d>(line.node));
  other->transform().setPosition({7, 0, 1});
  ASSERT_TRUE(drawn(*thereMesh) && drawn(*thereMesh)->isValid());
  EXPECT_NEAR(drawn(*thereMesh)->localBounds().max.z(), 5.0f, 1e-3f);
  EXPECT_NEAR(drawn(*thereMesh)->localBounds().max.x(), 0.1f, 1e-3f);

  last->setActive(false);
  EXPECT_FALSE(drawn(*mesh) && drawn(*mesh)->isValid());
}

// ── In the editor ────────────────────────────────────────────────────────────

TEST(PhAddSplinePointCommand, AddsOneAfterTheLastOrTheOneItIsAskedOf) {
  Line line;
  const auto add = [&](PhObject *of) {
    PhAddSplinePointCommand command(of);
    EXPECT_EQ(command.whyNot(), "");
    command.execute();
    return command.createdNode();
  };
  PhNode3d *first = add(line.spline.get());
  ASSERT_TRUE(first);
  EXPECT_EQ(first->parent(), line.node);
  PhNode3d *second = add(line.spline.get());
  expectNear(second->transform().position(), {0, 0, 1});
  second->transform().setPosition({2, 0, 0});
  PhNode3d *third = add(line.spline.get());
  expectNear(third->transform().position(), {4, 0, 0});

  auto *point = first->getComponent<PhSplinePointComponent3d>();
  PhAddSplinePointCommand command(point);
  command.execute();
  PhNode3d *between = command.createdNode();
  expectNear(between->transform().position(), {1, 0, 0});
  const auto expectOrder = [&](std::vector<PhNode3d *> order) {
    EXPECT_EQ(line.spline->points(), order);
  };
  expectOrder({first, between, second, third});
  command.undo();
  expectOrder({first, second, third});
  command.execute();
  EXPECT_EQ(command.createdNode(), between);
  expectOrder({first, between, second, third});

  // Round a closed one, between the last and the first.
  line.spline->setClosed(true);
  expectNear(add(line.spline.get())->transform().position(), {2, 0, 0});

  // By name, as the card's menu makes it.
  std::string why;
  auto named = phCreateCommand(
      "AddSplinePointCommand",
      PhArchive::object({{"args", PhArchive::array({line.spline->id()})}}),
      &why);
  ASSERT_NE(named, nullptr) << why;
  named->execute();
  EXPECT_EQ(line.spline->points().size(), 6u);

  // A point that is on no spline has no next.
  PhNode3d *lost = line.scene.rootNode()->createChild("Lost");
  auto alone = std::make_shared<PhSplinePointComponent3d>();
  lost->addComponent(alone);
  EXPECT_NE(PhAddSplinePointCommand(alone.get()).whyNot(), "");
}

TEST(PhSplineComponent, IsClickedOnItsLineAndItsPointsThemselves) {
  Line line;
  PhNode3d *first = line.point({-2, 0, 0});
  line.point({2, 0, 0});
  PhNode3d *eye = line.scene.rootNode()->createChild("Eye");
  eye->transform().setPosition({0, 0, -10});
  auto camera = std::make_shared<PhCameraComponent3d>();
  eye->addComponent(camera);
  const uint32_t side = 400;
  const auto screen = [&](const PhVector3f &at) {
    const auto clip = camera->viewProjectionMatrix() *
                      PhVector4f(at.x(), at.y(), at.z(), 1.0f);
    return PhVector2f((clip(0) / clip(3) * 0.5f + 0.5f) * side,
                      (0.5f - clip(1) / clip(3) * 0.5f) * side);
  };
  const auto pick = [&](const PhVector2f &at) {
    return line.scene.pickNode(at.x(), at.y(), *camera, side, side, 0);
  };
  const PhVector2f middle = screen({0.3f, 0, 0});
  EXPECT_EQ(pick(middle), line.node);
  EXPECT_EQ(pick(middle + PhVector2f(0, 4)), line.node);
  EXPECT_EQ(pick(middle + PhVector2f(0, 12)), nullptr);
  EXPECT_EQ(pick(screen({-2, 0, 0})), first);
  const auto inRect = line.scene.pickNodesInRect(middle - PhVector2f(3, 3),
                                                 middle + PhVector2f(3, 3),
                                                 *camera, side, side, 0);
  EXPECT_EQ(inRect, std::vector<PhNode3d *>{line.node});
}
