#include "math/PhViewSides.hpp"

#include "math/PhProjection3d.hpp"
#include "math/PhTransform.hpp"

#include <random>

#include <gtest/gtest.h>

namespace {

PhMatrix4f viewFrom(const PhVector3f &eye, const PhVector3f &at,
                    bool isStraight = false) {
  PhTransformf transform;
  transform.setPosition(eye);
  transform.lookAt(at);
  PhProjection3d projection;
  if (isStraight)
    projection.setOrthographic(-2.0f, 2.0f, -1.0f, 1.0f, 0.1f, 50.0f);
  else
    projection.setPerspective(60.0f, 1.5f, 0.1f, 50.0f);
  return projection.matrix() *
         PhProjection3d::getGpuViewMatrix(transform.toMatrix());
}

PhAABB boxAt(const PhVector3f &middle, float half) {
  PhAABB box;
  box.expand(middle - PhVector3f(half, half, half));
  box.expand(middle + PhVector3f(half, half, half));
  return box;
}

} // namespace

TEST(PhViewSidesTest, GoesWithoutWhatIsBesideOrBehind) {
  for (const bool isStraight : {false, true}) {
    SCOPED_TRACE(isStraight);
    const PhViewSides sides(viewFrom({0, 0, -10}, {0, 0, 0}, isStraight));
    EXPECT_TRUE(sides.mayShow(boxAt({0, 0, 0}, 0.5f)));
    EXPECT_FALSE(sides.mayShow(boxAt({20, 0, 0}, 0.5f)));
    EXPECT_FALSE(sides.mayShow(boxAt({-20, 0, 0}, 0.5f)));
    EXPECT_FALSE(sides.mayShow(boxAt({0, 20, 0}, 0.5f)));
    EXPECT_FALSE(sides.mayShow(boxAt({0, -20, 0}, 0.5f)));
    // Across a side, and round all of the view.
    EXPECT_TRUE(sides.mayShow(boxAt({20, 0, 0}, 19.0f)));
    EXPECT_TRUE(sides.mayShow(boxAt({0, 0, 0}, 500.0f)));
    // Nothing is cut off for being too far.
    EXPECT_TRUE(sides.mayShow(boxAt({0, 0, 900}, 0.5f)));
    // Of one of which nothing is known nothing is said.
    EXPECT_TRUE(sides.mayShow(PhAABB()));
  }
  const PhViewSides eye(viewFrom({0, 0, -10}, {0, 0, 0}));
  EXPECT_FALSE(eye.mayShow(boxAt({0, 0, -20}, 0.5f)));
  EXPECT_FALSE(eye.mayShow(boxAt({0, 0, -60}, 40.0f)));
}

// A map laid out flat has no such matrix.
TEST(PhViewSidesTest, OfNoViewKeepsAll) {
  const Eigen::Matrix4f nowhere = Eigen::Matrix4f::Zero();
  const PhViewSides none{PhMatrix4f(nowhere)};
  EXPECT_TRUE(none.mayShow(boxAt({5, 6, 7}, 0.5f)));
}

// Whatever has a point in the picture is in the view.
TEST(PhViewSidesTest, NeverGoesWithoutWhatIsSeen) {
  std::mt19937 random(7);
  std::uniform_real_distribution<float> place(-30.0f, 30.0f), part(0.0f, 1.0f);
  int seen = 0;
  int without = 0;
  for (int i = 0; i < 20000; ++i) {
    const auto somewhere = [&] {
      return PhVector3f(place(random), place(random), place(random));
    };
    const PhMatrix4f view = viewFrom(somewhere(), somewhere(), i % 2 == 0);
    PhAABB box;
    const PhVector3f corner = somewhere();
    box.expand(corner);
    box.expand(corner + somewhere() * 0.2f);
    const bool isShown = PhViewSides(view).mayShow(box);
    without += !isShown;
    for (int k = 0; k < 8; ++k) {
      PhVector3f at = box.min;
      for (int axis = 0; axis < 3; ++axis)
        at[axis] += part(random) * (box.max[axis] - box.min[axis]);
      const Eigen::Vector4f clip =
          view.toEigen() * Eigen::Vector4f(at.x(), at.y(), at.z(), 1.0f);
      if (clip.w() <= 0.0f || std::abs(clip.x()) > clip.w() ||
          std::abs(clip.y()) > clip.w())
        continue;
      ++seen;
      ASSERT_TRUE(isShown) << "case " << i;
    }
  }
  EXPECT_GT(seen, 1000);
  EXPECT_GT(without, 5000);
}
