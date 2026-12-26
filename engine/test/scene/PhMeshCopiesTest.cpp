// Where the copies of a mesh stand and what each has of its own, and the node
// that says so from a graph.

#include <core/PhMesh3d.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <graph/PhChannels.hpp>
#include <math/PhSplinePath3d.hpp>
#include <ml/PhTensor.hpp>
#include <render/PhMeshCopySettings.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCopyEffectorComponent3d.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scene/graph/nodes/scene/PhPlaceCopiesNode.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhGraphAssetsTest.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace {

using Copies = std::vector<PhMeshCopy>;
using Layout = PhMeshCopyLayout;

Copies all(const PhMeshCopySettings &settings,
           const PhMeshCopyData &data = {}) {
  return settings.place(settings.copies(0, data.count()), data);
}

PhVector3f placeOf(const PhMeshCopy &copy) {
  return {copy.rows[3], copy.rows[7], copy.rows[11]};
}
// Where the mesh's own axis went.
PhVector3f axisOf(const PhMeshCopy &copy, int axis) {
  return {copy.rows[axis], copy.rows[4 + axis], copy.rows[8 + axis]};
}
bool near(const PhVector3f &a, const PhVector3f &b, float by = 1e-4f) {
  return (a - b).norm() <= by;
}
bool isShown(const PhMeshCopy &copy) {
  return axisOf(copy, 0).norm() + axisOf(copy, 1).norm() +
             axisOf(copy, 2).norm() >
         0.0f;
}

} // namespace

TEST(PhMeshCopySettings, AGridIsFilledRowByRowAboutTheMiddle) {
  PhMeshCopySettings s;
  s.gridCount = PhVector3i(3, 2, 2);
  s.spacing = PhVector3f(1.0f, 10.0f, 4.0f);
  const Copies copies = all(s);
  ASSERT_EQ(copies.size(), 12u);
  EXPECT_TRUE(near(placeOf(copies[0]), {-1.0f, -5.0f, -2.0f}));
  EXPECT_TRUE(near(placeOf(copies[1]), {0.0f, -5.0f, -2.0f}));
  EXPECT_TRUE(near(placeOf(copies[3]), {-1.0f, -5.0f, 2.0f}));
  EXPECT_TRUE(near(placeOf(copies[6]), {-1.0f, 5.0f, -2.0f}));
  EXPECT_TRUE(near(placeOf(copies[11]), {1.0f, 5.0f, 2.0f}));
  s.gridCount = PhVector3i(3, 0, 2);
  EXPECT_TRUE(all(s).empty());
  s.gridCount = PhVector3i(-3, 2, 2);
  EXPECT_TRUE(all(s).empty());
}

TEST(PhMeshCopySettings, ACircleMeetsItselfAndAnArcHasBothEnds) {
  PhMeshCopySettings s;
  s.layout = Layout::Circle;
  s.count = 4;
  s.radius = 2.0f;
  Copies copies = all(s);
  ASSERT_EQ(copies.size(), 4u);
  const PhVector3f round[] = {{0.0f, 0.0f, 2.0f},
                              {2.0f, 0.0f, 0.0f},
                              {0.0f, 0.0f, -2.0f},
                              {-2.0f, 0.0f, 0.0f}};
  for (int i = 0; i < 4; ++i) {
    EXPECT_TRUE(near(placeOf(copies[i]), round[i])) << i;
    EXPECT_TRUE(near(axisOf(copies[i], 2), round[i] * 0.5f)) << i;
    EXPECT_TRUE(near(axisOf(copies[i], 1), {0.0f, 1.0f, 0.0f})) << i;
  }
  s.arc = 180.0f;
  s.count = 3;
  s.align = false;
  copies = all(s);
  for (int i = 0; i < 3; ++i) {
    EXPECT_TRUE(near(placeOf(copies[i]), round[i])) << i;
    EXPECT_TRUE(near(axisOf(copies[i], 2), {0.0f, 0.0f, 1.0f})) << i;
  }
  // One alone is at the start of either.
  s.count = 1;
  EXPECT_TRUE(near(placeOf(all(s)[0]), round[0]));
}

TEST(PhMeshCopySettings, ALineGoesFromTheNodeToItsEnd) {
  PhMeshCopySettings s;
  s.layout = Layout::Line;
  s.count = 5;
  for (const PhVector3f &end :
       {PhVector3f(4.0f, 0.0f, 0.0f), PhVector3f(0.0f, 8.0f, 0.0f),
        PhVector3f(0.0f, -8.0f, 0.0f), PhVector3f(1.0f, 2.0f, -3.0f)}) {
    s.lineEnd = end;
    const Copies copies = all(s);
    for (int i = 0; i < 5; ++i) {
      EXPECT_TRUE(near(placeOf(copies[i]), end * (float(i) / 4.0f)));
      EXPECT_TRUE(near(axisOf(copies[i], 2), end / end.norm()));
      // Turned, not mirrored.
      EXPECT_TRUE(near(axisOf(copies[i], 0).cross(axisOf(copies[i], 1)),
                       axisOf(copies[i], 2)));
    }
  }
  s.count = 1;
  EXPECT_TRUE(near(placeOf(all(s)[0]), {0.0f, 0.0f, 0.0f}));
}

TEST(PhMeshCopySettings, AlongASplineTheyAreEvenlyApartAndGoRound) {
  PhMeshCopySettings s;
  s.layout = Layout::Spline;
  s.count = 5;
  PhSplineShape3d shape;
  shape.points = {
      {PhVector3f(0, 0, 0)}, {PhVector3f(1, 0, 0)}, {PhVector3f(8, 0, 0)}};
  shape.points[2].size = 3.0f;
  const PhSplinePath3d path(shape);
  PhMatrix4f stand = PhMatrix4f::Identity();
  stand(1, 1) = 2.0f;
  const auto along = [&](const PhSplinePath3d &on) {
    return s.place(s.copies(0, 0), {}, &on, stand);
  };
  Copies copies = along(path);
  ASSERT_EQ(copies.size(), 5u);
  for (int i = 0; i < 5; ++i) {
    EXPECT_TRUE(near(placeOf(copies[i]), {2.0f * i, 0, 0}, 1e-3f)) << i;
    // Its front along the line, as tall as the node says.
    EXPECT_NEAR(axisOf(copies[i], 2).normalized().x(), 1.0f, 1e-4f);
  }
  EXPECT_TRUE(near(axisOf(copies[0], 1), {0, 2, 0}));
  EXPECT_TRUE(near(axisOf(copies[4], 1), {0, 6, 0}, 1e-3f));

  // On its way from the end to the beginning one is not seen.
  s.slide = 0.5f;
  copies = along(path);
  EXPECT_TRUE(near(placeOf(copies[0]), {1, 0, 0}, 1e-3f));
  EXPECT_FALSE(isShown(copies[4]));
  s.slide = 1.0f;
  copies = along(path);
  EXPECT_TRUE(near(placeOf(copies[3]), {8, 0, 0}, 1e-3f));
  EXPECT_TRUE(near(placeOf(copies[4]), {0, 0, 0}, 1e-3f));
  s.slide = -1.0f;
  EXPECT_TRUE(near(placeOf(along(path)[0]), {8, 0, 0}, 1e-3f));
  s.align = false;
  EXPECT_TRUE(near(axisOf(along(path)[1], 0), {1, 0, 0}, 1e-3f));

  // A closed one has as many gaps as copies, and always all of them.
  s.slide = 0.25f;
  s.count = 4;
  shape.points = {{PhVector3f(0, 0, 0)},
                  {PhVector3f(4, 0, 0)},
                  {PhVector3f(4, 0, 4)},
                  {PhVector3f(0, 0, 4)}};
  for (auto &point : shape.points)
    point.corner = true;
  shape.closed = true;
  copies = along(PhSplinePath3d(shape));
  EXPECT_TRUE(near(placeOf(copies[0]), {1, 0, 0}));
  EXPECT_TRUE(near(placeOf(copies[1]), {4, 0, 1}));
  EXPECT_TRUE(near(placeOf(copies[3]), {0, 0, 3}));

  // None without one.
  for (const PhMeshCopy &copy : s.place(4, {}))
    EXPECT_FALSE(isShown(copy));
}

TEST(PhMeshCopySettings, InAVolumeThereIsOneAtEachPlace) {
  PhMeshCopySettings s;
  s.layout = Layout::Volume;
  const std::vector<PhVector3f> inside = {{1, 2, 3}, {4, 5, 6}};
  PhMatrix4f stand = PhMatrix4f::Identity();
  stand(0, 0) = 2.0f;
  PhMeshCopyData data;
  data.positions = {{1, 0, 0}};
  EXPECT_EQ(s.copies(inside.size(), data.count()), 2u);
  // One more than there are places is not shown.
  const Copies copies = s.place(3, data, nullptr, stand, &inside);
  ASSERT_EQ(copies.size(), 3u);
  EXPECT_TRUE(near(placeOf(copies[0]), {3, 2, 3}));
  EXPECT_TRUE(near(placeOf(copies[1]), {6, 5, 6}));
  EXPECT_TRUE(near(axisOf(copies[1], 0), {2, 0, 0}));
  EXPECT_FALSE(isShown(copies[2]));
  EXPECT_FALSE(isShown(s.place(1, data)[0]));
  s.maxCopies = 1;
  EXPECT_EQ(s.copies(inside.size(), 0), 1u);
}

TEST(PhMeshCopySettings, EachIsTheSameStepOnFromTheOneBefore) {
  PhMeshCopySettings s;
  s.layout = Layout::Steps;
  s.count = 4;
  s.stepMove = {0.0f, 0.0f, 2.0f};
  s.stepRotation = {0.0f, 90.0f, 0.0f};
  Copies copies = all(s);
  ASSERT_EQ(copies.size(), 4u);
  EXPECT_TRUE(near(placeOf(copies[0]), {0, 0, 0}));
  EXPECT_TRUE(near(axisOf(copies[0], 2), {0, 0, 1}));
  EXPECT_TRUE(near(placeOf(copies[1]), {0, 0, 2}));
  EXPECT_TRUE(near(axisOf(copies[1], 2), {1, 0, 0}));
  EXPECT_TRUE(near(placeOf(copies[2]), {2, 0, 2}));
  EXPECT_TRUE(near(placeOf(copies[3]), {2, 0, 0}));

  // Half as large, it goes half as far.
  s.stepScale = 0.5f;
  copies = all(s);
  EXPECT_TRUE(near(placeOf(copies[1]), {0, 0, 2}));
  EXPECT_TRUE(near(axisOf(copies[1], 2), {0.5f, 0, 0}));
  EXPECT_TRUE(near(placeOf(copies[2]), {1, 0, 2}));
  EXPECT_TRUE(near(placeOf(copies[3]), {1, 0, 1.5f}));

  // Not turned, they stand where they did.
  s.align = false;
  const Copies upright = all(s);
  for (size_t i = 0; i < 4; ++i)
    EXPECT_TRUE(near(placeOf(upright[i]), placeOf(copies[i])));
  EXPECT_TRUE(near(axisOf(upright[1], 2), {0, 0, 0.5f}));

  // One that is not shown is a step all the same.
  s.align = true;
  PhMeshCopyData data;
  data.shown = {1, 0, 1, 1};
  const Copies some = all(s, data);
  EXPECT_FALSE(isShown(some[1]));
  EXPECT_TRUE(near(placeOf(some[2]), placeOf(copies[2])));
}

TEST(PhMeshCopySettings, StepsGoOnAsTheyBeganHoweverManyThereAre) {
  // Every step is the one before times the same step.
  PhMeshCopySettings s;
  s.layout = Layout::Steps;
  s.count = 50;
  s.stepMove = {0.3f, 0.2f, 0.5f};
  s.stepRotation = {20.0f, 35.0f, -50.0f};
  s.stepScale = 1.05f;
  const Copies copies = all(s);
  ASSERT_EQ(copies.size(), 50u);
  Eigen::Affine3f step = Eigen::Affine3f::Identity();
  step.translate(s.stepMove.toEigen());
  step.rotate(PhQuaternionf::fromEulerYXZ(
                  PhVector3f(s.stepRotation * (std::acos(-1.0f) / 180.0f)))
                  .toEigen());
  step.scale(s.stepScale);
  Eigen::Affine3f at = Eigen::Affine3f::Identity();
  for (const PhMeshCopy &copy : copies) {
    const PhVector3f place(Eigen::Vector3f(at.translation()));
    const PhVector3f front(Eigen::Vector3f(at.linear().col(2)));
    EXPECT_TRUE(near(placeOf(copy), place, 1e-2f));
    EXPECT_TRUE(near(axisOf(copy, 2), front, 1e-2f));
    at = at * step;
  }

  // Round and round a circle, the last is where it was long before.
  s.count = 360'001;
  s.stepMove = {1.0f, 0.0f, 0.0f};
  s.stepRotation = {0.0f, 1.0f, 0.0f};
  s.stepScale = 1.0f;
  const Copies round = all(s);
  ASSERT_EQ(round.size(), 360'001u);
  EXPECT_TRUE(near(placeOf(round[360'000]), {0, 0, 0}, 1e-3f));
  EXPECT_TRUE(near(axisOf(round[360'000], 0), {1, 0, 0}, 1e-3f));
}

TEST(PhMeshCopySettings, StepsEndBeforeThereIsNothingToSee) {
  PhMeshCopySettings s;
  s.layout = Layout::Steps;
  s.count = 1000;
  EXPECT_EQ(s.copies(0, 0), 1000u);
  for (const float scale : {10.0f, 0.1f, 1.5f, 0.9f}) {
    s.stepScale = scale;
    const Copies copies = all(s);
    EXPECT_LT(copies.size(), 1000u);
    EXPECT_GT(copies.size(), 5u);
    for (const PhMeshCopy &copy : copies)
      EXPECT_TRUE(isShown(copy));
    const float last = axisOf(copies.back(), 0).norm();
    EXPECT_LE(std::abs(std::log10(last)), 6.01f);
    EXPECT_GT(std::abs(std::log10(last * scale)), 5.99f);
  }
  for (const float none : {0.0f, -1.0f, std::nanf("")}) {
    s.stepScale = none;
    EXPECT_EQ(s.copies(0, 0), 1u);
  }
  s.count = -1;
  EXPECT_EQ(s.copies(0, 0), 0u);
}

TEST(PhMeshCopySettings, EachDrawsItsOwnSizeAndTurnFromTheSeed) {
  PhMeshCopySettings s;
  s.gridCount = PhVector3i(20, 1, 20);
  s.sizeRange = PhVector2f(0.5f, 2.0f);
  s.randomRotation = PhVector3f(0.0f, 90.0f, 0.0f);
  const Copies copies = all(s);
  float least = 10.0f, most = 0.0f, left = 0.0f, right = 0.0f;
  for (const PhMeshCopy &copy : copies) {
    const float size = axisOf(copy, 0).norm();
    least = std::min(least, size);
    most = std::max(most, size);
    EXPECT_NEAR(axisOf(copy, 1).norm(), size, 1e-4f);
    // About Y alone, no further than asked.
    EXPECT_TRUE(near(axisOf(copy, 1) / size, {0.0f, 1.0f, 0.0f}));
    const PhVector3f front = axisOf(copy, 2) / size;
    EXPECT_GE(front.z(), -1e-4f);
    left = std::min(left, front.x());
    right = std::max(right, front.x());
  }
  EXPECT_GE(least, 0.5f);
  EXPECT_LT(least, 0.55f);
  EXPECT_LE(most, 2.0f);
  EXPECT_GT(most, 1.95f);
  EXPECT_LT(left, -0.95f);
  EXPECT_GT(right, 0.95f);
  const auto sizes = [](const Copies &of) {
    std::vector<float> each;
    for (const PhMeshCopy &copy : of)
      each.push_back(axisOf(copy, 0).norm());
    return each;
  };
  EXPECT_EQ(sizes(all(s)), sizes(copies));
  s.seed = 1;
  EXPECT_NE(sizes(all(s)), sizes(copies));
}

TEST(PhMeshCopySettings, DataMovesEachAlongItsOwnAxesAndGoesRoundAgain) {
  PhMeshCopySettings s;
  s.layout = Layout::Circle;
  s.count = 4;
  s.radius = 2.0f;
  s.tint = PhColor(1.0f, 1.0f, 1.0f, 0.5f);
  PhMeshCopyData data;
  data.positions = {{0.0f, 0.0f, 1.0f}, {0.0f, 3.0f, 0.0f}};
  data.scales = {{1.0f, 2.0f, 3.0f}, {-1.0f, 1.0f, 1.0f}};
  data.colors = {PhColor(1.0f, 0.5f, 0.0f, 1.0f)};
  data.shown = {1, 1, 0, 1};
  const Copies copies = all(s, data);
  ASSERT_EQ(copies.size(), 4u);
  // Outwards, which is +X for the second.
  EXPECT_TRUE(near(placeOf(copies[0]), {0.0f, 0.0f, 3.0f}));
  EXPECT_TRUE(near(placeOf(copies[1]), {2.0f, 3.0f, 0.0f}));
  EXPECT_TRUE(near(placeOf(copies[3]), {-2.0f, 3.0f, 0.0f}));
  EXPECT_FALSE(isShown(copies[2]));
  EXPECT_NEAR(axisOf(copies[0], 1).norm(), 2.0f, 1e-4f);
  EXPECT_NEAR(axisOf(copies[0], 2).norm(), 3.0f, 1e-4f);
  // Not turned inside out.
  EXPECT_NEAR(axisOf(copies[1], 0).norm(), 0.0f, 1e-6f);
  EXPECT_NEAR(copies[0].color[0], 1.0f, 1e-5f);
  EXPECT_NEAR(copies[0].color[1], std::pow(0.5f, 2.2f), 1e-5f);
  EXPECT_NEAR(copies[0].color[2], 0.0f, 1e-5f);
  EXPECT_NEAR(copies[0].color[3], 0.5f, 1e-5f);
}

TEST(PhMeshCopySettings, EachIsOneOfTheShapes) {
  PhMeshCopySettings s;
  PhMeshCopyData data;
  for (uint32_t i = 0; i < 10; ++i) {
    EXPECT_EQ(s.shapeOf(i, 0, data), 0u);
    EXPECT_EQ(s.shapeOf(i, 1, data), 0u);
    EXPECT_EQ(s.shapeOf(i, 3, data), i % 3);
  }
  s.choice = PhMeshCopyChoice::Random;
  std::vector<int> times(4);
  int alike = 0, asSized = 0;
  PhMeshCopySettings other = s;
  other.seed = 1;
  s.sizeRange = PhVector2f(0.0f, 4.0f);
  const auto placed = s.place(4000, data);
  for (uint32_t i = 0; i < 4000; ++i) {
    const uint32_t shape = s.shapeOf(i, 4, data);
    ASSERT_LT(shape, 4u);
    ++times[shape];
    alike += shape == other.shapeOf(i, 4, data);
    // Nor does it follow from how large it is.
    asSized += shape == static_cast<uint32_t>(placed[i].rows[0]);
  }
  for (const int each : times)
    EXPECT_NEAR(each, 1000, 120);
  EXPECT_NEAR(alike, 1000, 120);
  EXPECT_NEAR(asSized, 1000, 120);
  // Data goes before that, and round where there are fewer shapes.
  data.shapes = {2, 5, -1};
  EXPECT_EQ(data.count(), 3u);
  const uint32_t expected[] = {2, 1, 3, 2, 1, 3};
  for (uint32_t i = 0; i < 6; ++i)
    EXPECT_EQ(s.shapeOf(i, 4, data), expected[i]) << i;
}

TEST(PhMeshCopySettings, WhatIsNoNumberIsNotShown) {
  const float none = std::numeric_limits<float>::quiet_NaN();
  PhMeshCopySettings s;
  s.layout = Layout::Given;
  PhMeshCopyData data;
  data.positions = {{1.0f, 0.0f, 0.0f}, {none, 0.0f, 0.0f}};
  data.colors = {PhColor(none, 1.0f, 1.0f, none)};
  const Copies copies = all(s, data);
  ASSERT_EQ(copies.size(), 2u);
  EXPECT_TRUE(isShown(copies[0]));
  EXPECT_FALSE(isShown(copies[1]));
  for (const PhMeshCopy &copy : copies) {
    EXPECT_TRUE(std::ranges::all_of(copy.rows,
                                    [](float x) { return std::isfinite(x); }));
    EXPECT_TRUE(std::ranges::all_of(copy.color,
                                    [](float x) { return std::isfinite(x); }));
  }
}

TEST(PhMeshCopySettings, ThereAreNeverMoreThanThereIsRoomFor) {
  PhMeshCopySettings s;
  s.gridCount = PhVector3i(2000000000, 2000000000, 2000000000);
  EXPECT_EQ(s.copies(0, 0), uint32_t(PhMeshCopySettings::MostCopies));
  s.layout = Layout::Circle;
  s.count = 2000000000;
  EXPECT_EQ(s.copies(0, 0), uint32_t(PhMeshCopySettings::MostCopies));
  s.count = -5;
  EXPECT_EQ(s.copies(0, 0), 0u);
  s.layout = Layout::Points;
  s.maxCopies = 100;
  EXPECT_EQ(s.copies(0, 0), 0u);
  EXPECT_EQ(s.copies(100, 0), 100u);
  EXPECT_EQ(s.pointStride(100), 1u);
  // Over all of the cloud, not its first hundred.
  EXPECT_EQ(s.copies(101, 0), 51u);
  EXPECT_EQ(s.pointStride(1000), 10u);
  EXPECT_EQ(s.copies(1000, 0), 100u);
}

TEST(PhMeshCopiesComponent, EveryLayoutIsSaved) {
  for (const Layout layout :
       {Layout::Grid, Layout::Circle, Layout::Line, Layout::Surface,
        Layout::Points, Layout::Given, Layout::Spline, Layout::Particles,
        Layout::Volume, Layout::Steps, Layout::Pieces}) {
    PhMeshCopiesComponent3d saved, loaded;
    saved.change(&PhMeshCopySettings::layout, layout, "layout");
    // One that is not the one there is.
    loaded.change(&PhMeshCopySettings::layout,
                  layout == Layout::Line ? Layout::Grid : Layout::Line,
                  "layout");
    PhReflectionArchive::load(
        &loaded, loaded.typeInfo(),
        PhReflectionArchive::save(&saved, saved.typeInfo()));
    EXPECT_EQ(loaded.settings().layout, layout) << int(layout);
  }
}

TEST(PhMeshCopiesComponent, IsSavedAsItIsSetAndNotWhatAGraphSaid) {
  using S = PhMeshCopySettings;
  PhMeshCopiesComponent3d copies;
  const auto save = [](PhMeshCopiesComponent3d &of) {
    return PhReflectionArchive::save(&of, of.typeInfo());
  };
  S wanted;
  wanted.layout = Layout::Points;
  wanted.gridCount = PhVector3i(2, 3, 4);
  wanted.spacing = PhVector3f(0.5f, 0.6f, 0.7f);
  wanted.count = 33;
  wanted.radius = 1.25f;
  wanted.arc = -90.0f;
  wanted.lineEnd = PhVector3f(1.0f, 2.0f, 3.0f);
  wanted.maxCopies = 77;
  wanted.align = false;
  wanted.sizeRange = PhVector2f(0.25f, 0.75f);
  wanted.randomRotation = PhVector3f(10.0f, 20.0f, 30.0f);
  wanted.seed = 9;
  wanted.choice = PhMeshCopyChoice::Random;
  wanted.tint = PhColor(0.5f, 0.25f, 1.0f, 0.75f);
  auto *type = copies.typeInfo();
  const auto set = [&](const char *name, auto member) {
    ASSERT_TRUE(type->findProperty(name)) << name;
    copies.change(member, wanted.*member, name);
  };
  set("layout", &S::layout);
  set("gridCount", &S::gridCount);
  set("spacing", &S::spacing);
  set("count", &S::count);
  set("radius", &S::radius);
  set("arc", &S::arc);
  set("lineEnd", &S::lineEnd);
  set("maxCopies", &S::maxCopies);
  set("align", &S::align);
  set("sizeRange", &S::sizeRange);
  set("randomRotation", &S::randomRotation);
  set("seed", &S::seed);
  set("choice", &S::choice);
  set("tint", &S::tint);
  // One left out above, or not saved, is not as it was set below.
  EXPECT_EQ(copies.settings(), wanted);
  copies.setCastShadows(false);
  copies.setSourceColor(false);
  copies.setEffectorMask(6);
  const PhArchive before = save(copies);
  auto data = std::make_shared<PhMeshCopyData>();
  data->positions.resize(3);
  copies.setData(data);
  EXPECT_EQ(save(copies), before);

  PhMeshCopiesComponent3d read;
  PhReflectionArchive::load(&read, read.typeInfo(), before);
  EXPECT_EQ(read.settings(), wanted);
  EXPECT_FALSE(read.castShadows());
  EXPECT_FALSE(read.sourceColor());
  EXPECT_EQ(read.effectorMask(), 6u);
  EXPECT_FALSE(read.data());
}

TEST(PhCopyEffectorComponent, IsSavedAsItIsSet) {
  using E = PhCopyEffector;
  PhCopyEffectorComponent3d effector;
  auto *type = effector.typeInfo();
  const auto set = [&](const char *name, auto member, auto value) {
    ASSERT_TRUE(type->findProperty(name)) << name;
    ASSERT_NE(effector.effector().*member, value) << name;
    effector.change(member, value, name);
  };
  set("kind", &E::kind, PhCopyEffectorKind::Wave);
  set("area", &E::area, PhFalloffArea::Box);
  set("strength", &E::strength, -0.75f);
  set("falloff", &E::falloff, 0.25f);
  set("outside", &E::outside, true);
  set("direction", &E::direction, PhFalloffAxis::Y);
  PhAnimationChannel curve;
  curve.insertKey({0.0, 0.5});
  curve.insertKey({1.0, 0.75, PhKeyInterp::Linear});
  effector.setFalloffCurve(curve);
  effector.setLength(6.0f);
  set("offset", &E::offset, PhVector3f(1.0f, 2.0f, 3.0f));
  set("rotation", &E::rotation, PhVector3f(4.0f, 5.0f, 6.0f));
  set("scale", &E::scale, PhVector3f(0.5f, 2.0f, 3.0f));
  set("color", &E::color, PhColor(0.5f, 0.25f, 1.0f, 0.75f));
  set("colorAmount", &E::colorAmount, 0.5f);
  set("size", &E::size, 3.5f);
  set("speed", &E::speed, 0.125f);
  set("rings", &E::rings, false);
  set("seed", &E::seed, 9);
  set("along", &E::along, PhCopyEffectorAlong::Direction);
  set("pictureSize", &E::pictureSize, PhVector2f(2.0f, 1.5f));
  set("moveStep", &E::moveStep, PhVector3f(0.5f, 0.0f, 2.0f));
  set("turnStep", &E::turnStep, PhVector3f(0.0f, 15.0f, 90.0f));
  set("sizeStep", &E::sizeStep, 0.25f);
  set("springStrength", &E::springStrength, 12.0f);
  set("springDamping", &E::springDamping, 0.75f);
  set("neighbors", &E::neighbors, 9);
  using H = PhCopyEffectorHearing;
  const auto hear = [&](const char *name, auto member, auto value) {
    ASSERT_TRUE(type->findProperty(name)) << name;
    ASSERT_NE(effector.hearing().*member, value) << name;
    effector.hear(member, value, name);
  };
  hear("bus", &H::bus, std::string("Desk"));
  hear("sound", &H::sound, PhCopyEffectorSound::Wave);
  hear("bands", &H::bands, 17);
  hear("lowest", &H::lowest, 55.0f);
  hear("highest", &H::highest, 7000.0f);
  hear("quietest", &H::quietest, -48.0f);
  hear("loudest", &H::loudest, -3.0f);
  hear("falls", &H::falls, 12.0f);
  hear("seconds", &H::seconds, 0.05f);
  effector.setRadius(3.0f);
  effector.setBoxSize(PhVector3f(1.0f, 2.0f, 3.0f));
  effector.setGroup(5);

  PhCopyEffectorComponent3d read;
  PhReflectionArchive::load(&read, read.typeInfo(),
                            PhReflectionArchive::save(&effector, type));
  const E &a = effector.effector(), &b = read.effector();
  EXPECT_EQ(b.kind, a.kind);
  EXPECT_EQ(b.area, a.area);
  EXPECT_EQ(b.strength, a.strength);
  EXPECT_EQ(b.falloff, a.falloff);
  EXPECT_EQ(b.outside, a.outside);
  EXPECT_EQ(b.direction, a.direction);
  EXPECT_TRUE(b.hasCurve(curve));
  EXPECT_EQ(read.length(), 6.0f);
  EXPECT_EQ(b.offset, a.offset);
  EXPECT_EQ(b.rotation, a.rotation);
  EXPECT_EQ(b.scale, a.scale);
  EXPECT_EQ(b.color, a.color);
  EXPECT_EQ(b.colorAmount, a.colorAmount);
  EXPECT_EQ(b.size, a.size);
  EXPECT_EQ(b.speed, a.speed);
  EXPECT_EQ(b.rings, a.rings);
  EXPECT_EQ(b.seed, a.seed);
  EXPECT_EQ(b.along, a.along);
  EXPECT_EQ(b.pictureSize, a.pictureSize);
  EXPECT_EQ(b.moveStep, a.moveStep);
  EXPECT_EQ(b.turnStep, a.turnStep);
  EXPECT_EQ(b.sizeStep, a.sizeStep);
  EXPECT_EQ(b.springStrength, a.springStrength);
  EXPECT_EQ(b.springDamping, a.springDamping);
  EXPECT_EQ(b.neighbors, a.neighbors);
  const H &c = effector.hearing(), &d = read.hearing();
  EXPECT_EQ(d.bus, c.bus);
  EXPECT_EQ(d.sound, c.sound);
  EXPECT_EQ(d.bands, c.bands);
  EXPECT_EQ(d.lowest, c.lowest);
  EXPECT_EQ(d.highest, c.highest);
  EXPECT_EQ(d.quietest, c.quietest);
  EXPECT_EQ(d.loudest, c.loudest);
  EXPECT_EQ(d.falls, c.falls);
  EXPECT_EQ(d.seconds, c.seconds);
  // Every kind there is.
  for (int kind = 0; kind <= int(PhCopyEffectorKind::Smooth); ++kind) {
    PhCopyEffectorComponent3d one, other;
    one.change(&E::kind, PhCopyEffectorKind(kind), "kind");
    other.change(&E::kind, PhCopyEffectorKind(kind == 0 ? 1 : 0), "kind");
    PhReflectionArchive::load(&other, other.typeInfo(),
                              PhReflectionArchive::save(&one, type));
    EXPECT_EQ(other.effector().kind, one.effector().kind) << kind;
  }
  EXPECT_EQ(read.radius(), 3.0f);
  EXPECT_EQ(read.boxSize(), effector.boxSize());
  EXPECT_EQ(read.group(), 5u);
}

// The node

namespace {

class PhPlaceCopiesNodeTest : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    auto *holder =
        stage.rootNode()->addChild(std::make_unique<PhNode3d>("Copies"));
    copies = std::make_shared<PhMeshCopiesComponent3d>();
    holder->addComponent(copies);
    node = add<PhPlaceCopiesNode>(graph);
    node->setTargetId(copies->id());
    graph.start();
  }
  void give(const char *input, PhVariant value) {
    node->findInput(input)->setValue(std::move(value));
  }
  void step() { graph.update(1.0 / 60.0); }
  std::string error() const {
    return node->findOutput("error")->value().toString();
  }
  static PhVariant channels(std::vector<double> values) {
    return PhVariant(std::make_shared<PhChannels>(
        PhChannels::numbered(values.size()), values));
  }
  static PhVariant tensor(std::vector<int64_t> shape,
                          std::vector<float> values) {
    return PhVariant(PhTensor::fromFloats(std::move(shape), values.data()));
  }

  PhScene3d stage;
  PhGraphScene graph;
  std::shared_ptr<PhMeshCopiesComponent3d> copies;
  PhPlaceCopiesNode *node = nullptr;
};

} // namespace

TEST_F(PhPlaceCopiesNodeTest, GivesEachCopyItsOwnNumber) {
  give("positions", tensor({2, 3}, {1, 2, 3, 4, 5, 6}));
  give("y", channels({10, 20, 30, 40}));
  give("scales", channels({1, 2, 3, 4}));
  give("turn", channels({90, 0}));
  give("colors", tensor({1, 3}, {1.0f, 0.5f, 0.25f}));
  give("shown", channels({1, 0}));
  give("shapes", channels({2, 0.4, 1.9}));
  step();
  EXPECT_EQ(error(), "");
  EXPECT_EQ(node->findOutput("count")->value().toInt32(), 4);
  const auto data = copies->data();
  ASSERT_TRUE(data);
  ASSERT_EQ(data->positions.size(), 4u);
  EXPECT_TRUE(near(data->positions[0], {1.0f, 12.0f, 3.0f}));
  EXPECT_TRUE(near(data->positions[3], {4.0f, 45.0f, 6.0f}));
  ASSERT_EQ(data->scales.size(), 4u);
  EXPECT_TRUE(near(data->scales[2], {3.0f, 3.0f, 3.0f}));
  ASSERT_EQ(data->rotations.size(), 2u);
  EXPECT_TRUE(near(data->rotations[0] * PhVector3f(0.0f, 0.0f, 1.0f),
                   {1.0f, 0.0f, 0.0f}));
  ASSERT_EQ(data->colors.size(), 1u);
  EXPECT_NEAR(data->colors[0].b, 0.25f, 1e-6f);
  EXPECT_NEAR(data->colors[0].a, 1.0f, 1e-6f);
  EXPECT_EQ(data->shown, (std::vector<uint8_t>{1, 0}));
  EXPECT_EQ(data->shapes, (std::vector<int32_t>{2, 0, 1}));
  // The same is not given again as something else.
  step();
  EXPECT_EQ(copies->data(), data);
  give("x", PhVariant(1.0));
  step();
  EXPECT_NE(copies->data(), data);
}

TEST_F(PhPlaceCopiesNodeTest, ReadsATurnAsDegreesOrAsAQuaternion) {
  const PhVector3f front(0.0f, 0.0f, 1.0f);
  give("rotations", channels({0, 90, 0, 90, 0, 0}));
  step();
  ASSERT_EQ(copies->data()->rotations.size(), 2u);
  EXPECT_TRUE(near(copies->data()->rotations[0] * front, {1.0f, 0.0f, 0.0f}));
  EXPECT_TRUE(near(copies->data()->rotations[1] * front, {0.0f, -1.0f, 0.0f}));
  const float half = std::sqrt(0.5f);
  give("rotations", tensor({1, 4}, {0.0f, half, 0.0f, half}));
  step();
  ASSERT_EQ(copies->data()->rotations.size(), 1u);
  EXPECT_TRUE(near(copies->data()->rotations[0] * front, {1.0f, 0.0f, 0.0f}));
}

TEST_F(PhPlaceCopiesNodeTest, SaysWhatItCannotRead) {
  give("positions", channels({1, 2, 3, 4}));
  step();
  EXPECT_NE(error().find("positions"), std::string::npos) << error();
  give("positions", PhVariant());
  give("rotations", tensor({2, 2}, {1, 2, 3, 4}));
  step();
  EXPECT_NE(error().find("rotations"), std::string::npos) << error();
  give("rotations", PhVariant());
  step();
  EXPECT_EQ(error(), "");
  node->setTargetId(stage.rootNode()->id());
  step();
  EXPECT_NE(error(), "");
}

TEST_F(PhPlaceCopiesNodeTest, TakesBackWhatItGaveWhenTheGraphStops) {
  give("x", channels({1, 2, 3}));
  step();
  ASSERT_TRUE(copies->data());
  graph.stop();
  EXPECT_FALSE(copies->data());
  graph.start();
  step();
  EXPECT_TRUE(copies->data());
  // And from one it is not for any more.
  node->setTargetId("");
  EXPECT_FALSE(copies->data());
}

// The same component, chosen by the node it is on.
TEST_F(PhPlaceCopiesNodeTest, TakesTheNodeForItsCopies) {
  node->setTargetId(copies->node()->id());
  give("x", channels({1, 2, 3}));
  step();
  ASSERT_TRUE(copies->data());
  EXPECT_EQ(copies->data()->count(), 3u);
}

// In a scene with a thread of its own, which alone touches the component.
TEST_F(PhPlaceCopiesNodeTest, ReachesIntoAnotherScene) {
  auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
  auto other = std::make_shared<PhScene3d>();
  auto far = std::make_shared<PhMeshCopiesComponent3d>();
  other->createNode("Copies")->addComponent(far);
  ASSERT_TRUE(scenes.registerScene("copies-far", other));
  auto runtime = scenes.findRuntimeForSceneId(other->id());
  runtime->setThreaded(true);
  const auto count = [&] {
    size_t now = 0;
    runtime->runTaskSync([&](PhScene &) {
      const auto data = far->data();
      now = data ? data->count() : 0;
    });
    return now;
  };
  const auto becomes = [&](size_t wanted) {
    for (int i = 0; i < 400; ++i) {
      if (graph.isRunning())
        step();
      if (count() == wanted)
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
  };
  node->setTargetId(far->id());
  give("x", channels({1, 2, 3}));
  EXPECT_TRUE(becomes(3));
  EXPECT_EQ(error(), "");
  give("x", channels({1, 2, 3, 4, 5}));
  EXPECT_TRUE(becomes(5));
  // It forgot, as one does that was stopped and started: it is told again.
  runtime->runTaskSync([&](PhScene &) { far->setData(nullptr); });
  EXPECT_TRUE(becomes(5));
  graph.stop();
  EXPECT_TRUE(becomes(0));
  runtime->setThreaded(false);
  scenes.unregisterScene("copies-far");
}
