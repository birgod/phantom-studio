#include "math/PhBoxTree.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <random>
#include <vector>

#include <gtest/gtest.h>

// What a tree of boxes finds is what looking at all of them does, however they
// came to be in it.
namespace {

using Ids = std::vector<uint32_t>;

class PhBoxTreeTest : public ::testing::Test {
protected:
  float random(float low, float high) {
    return std::uniform_real_distribution<float>(low, high)(numbers);
  }
  PhVector3f somewhere(float reach) {
    return {random(-reach, reach), random(-reach, reach),
            random(-reach, reach)};
  }
  PhAABB someBox(float reach = 50.0f) {
    const PhVector3f middle = somewhere(reach);
    // Some of them are points, as what has no size is.
    const float size = random(0.0f, 1.0f) < 0.2f ? 0.0f : random(0.0f, 3.0f);
    const PhVector3f half(size, 0.5f * size, 2.0f * size);
    PhAABB box;
    box.expand(PhVector3f(middle - half));
    box.expand(PhVector3f(middle + half));
    return box;
  }
  static void shift(PhAABB &box, const PhVector3f &by) {
    box.min = box.min + by;
    box.max = box.max + by;
  }

  void expectFindsAll(const char *when) {
    SCOPED_TRACE(when);
    EXPECT_EQ(tree.size(), std::ranges::count_if(boxes, &PhAABB::isValid));
    // Of a balanced one 1.44 times the least there can be.
    if (tree.size() > 1)
      EXPECT_LE(tree.height(),
                1.5 * std::log2(static_cast<double>(tree.size())) + 2.0);
    for (int i = 0; i < 40; ++i) {
      const PhVector3f at = somewhere(60.0f);
      const PhVector3f along = PhVector3f(somewhere(1.0f)).normalized();
      const auto all = [&](const auto &is) {
        Ids ids;
        for (uint32_t id = 0; id < boxes.size(); ++id)
          if (boxes[id].isValid() && is(boxes[id]))
            ids.push_back(id);
        return ids;
      };
      const auto meets = [&](const PhAABB &box) {
        return PhBoxTree::meets(box, at, along);
      };
      Ids found;
      tree.alongRay(at, along, [&](uint32_t id) {
        if (meets(boxes[id]))
          found.push_back(id);
      });
      std::ranges::sort(found);
      EXPECT_EQ(found, all(meets));

      const float distance = random(0.0f, 30.0f);
      const auto isNear = [&](const PhAABB &box) {
        return std::sqrt(PhBoxTree::squaredDistance(box, at)) <= distance;
      };
      found.clear();
      tree.around(at, distance, [&](uint32_t id) {
        if (isNear(boxes[id]))
          found.push_back(id);
        return distance;
      });
      std::ranges::sort(found);
      EXPECT_EQ(found, all(isNear));

      // Ever closer, for the nearest.
      float nearest = std::numeric_limits<float>::infinity();
      for (const PhAABB &box : boxes)
        if (box.isValid())
          nearest =
              std::min(nearest, std::sqrt(PhBoxTree::squaredDistance(box, at)));
      float best = std::numeric_limits<float>::infinity();
      size_t looked = 0;
      tree.around(at, best, [&](uint32_t id) {
        ++looked;
        best = std::min(best,
                        std::sqrt(PhBoxTree::squaredDistance(boxes[id], at)));
        return best;
      });
      EXPECT_EQ(best, nearest);
      if (tree.size() > 500)
        EXPECT_LT(looked, tree.size() / 4);
    }
  }

  std::mt19937 numbers{5};
  std::vector<PhAABB> boxes;
  PhBoxTree tree;
};

} // namespace

TEST_F(PhBoxTreeTest, AnEmptyOneFindsNothing) {
  expectFindsAll("never built");
  tree.build(boxes);
  expectFindsAll("of none");
  boxes.resize(3); // none of them valid
  tree.build(boxes);
  expectFindsAll("of none that is valid");
  boxes[1] = someBox();
  tree.move(Ids{1}, boxes);
  expectFindsAll("with the first");
  boxes[1] = {};
  tree.move(Ids{1}, boxes);
  expectFindsAll("without it again");
  EXPECT_EQ(tree.height(), 0);
}

TEST_F(PhBoxTreeTest, FindsWhatIsThereWhateverMoves) {
  for (int i = 0; i < 1000; ++i)
    boxes.push_back(someBox());
  boxes[17] = {};
  tree.build(boxes);
  expectFindsAll("built");

  Ids few;
  const auto some = [&](size_t count) {
    few.clear();
    while (few.size() < count) {
      const auto id =
          static_cast<uint32_t>(random(0.0f, float(boxes.size()) - 0.5f));
      if (std::ranges::find(few, id) == few.end())
        few.push_back(id);
    }
  };
  for (int round = 0; round < 60; ++round) {
    some(10);
    for (const uint32_t id : few)
      if (boxes[id].isValid())
        shift(boxes[id], somewhere(round % 2 ? 0.05f : 20.0f));
    tree.move(few, boxes);
  }
  expectFindsAll("a few moved, near and far");

  for (int round = 0; round < 40; ++round) {
    some(10);
    for (const uint32_t id : few)
      boxes[id] = random(0.0f, 1.0f) < 0.5f ? PhAABB{} : someBox();
    tree.move(few, boxes);
  }
  expectFindsAll("some went, some came");

  Ids added;
  for (int i = 0; i < 100; ++i) {
    added.push_back(static_cast<uint32_t>(boxes.size()));
    boxes.push_back(someBox());
  }
  tree.move(added, boxes);
  expectFindsAll("there are more of them");

  Ids all(boxes.size());
  std::iota(all.begin(), all.end(), 0u);
  for (int round = 0; round < 5; ++round) {
    for (PhAABB &box : boxes)
      if (box.isValid())
        shift(box, somewhere(0.5f));
    tree.move(all, boxes);
  }
  expectFindsAll("all moved a little");
  for (PhAABB &box : boxes)
    box = someBox();
  tree.move(all, boxes);
  expectFindsAll("all are elsewhere");
}

TEST_F(PhBoxTreeTest, EachMayGoByAnotherNumber) {
  for (int i = 0; i < 600; ++i)
    boxes.push_back(i % 7 ? someBox() : PhAABB{});
  tree.build(boxes);
  for (int round = 0; round < 40; ++round) {
    // Some go, and some come between those that stay.
    Ids now, come;
    std::vector<PhAABB> next;
    for (const PhAABB &box : boxes) {
      for (; random(0.0f, 1.0f) < 0.1f; next.push_back(someBox()))
        come.push_back(static_cast<uint32_t>(next.size()));
      const bool isKept = random(0.0f, 1.0f) < 0.9f;
      now.push_back(isKept ? static_cast<uint32_t>(next.size()) : ~0u);
      if (isKept)
        next.push_back(box);
    }
    boxes = std::move(next);
    tree.renumber(now, boxes.size());
    tree.move(come, boxes);
  }
  expectFindsAll("many times");
  const Ids gone(boxes.size(), ~0u);
  boxes.clear();
  tree.renumber(gone, 0);
  expectFindsAll("all of them went");
}

// One after the other along a line, the worst there is for a tree that is not
// kept in shape; and all in one place, where no order tells them apart.
TEST_F(PhBoxTreeTest, StaysLowHoweverItGrows) {
  boxes.resize(2000);
  const auto grow = [&](const auto &where) {
    tree.build({});
    for (uint32_t id = 0; id < boxes.size(); ++id) {
      boxes[id] = {};
      boxes[id].expand(where(id));
      tree.move(Ids{id}, std::span(boxes).first(id + 1));
    }
    EXPECT_EQ(tree.size(), boxes.size());
    EXPECT_LE(tree.height(), 18);
  };
  grow([](uint32_t id) { return PhVector3f(float(id), 0.0f, 0.0f); });
  grow([](uint32_t) { return PhVector3f(1.0f, 2.0f, 3.0f); });
  tree.build(boxes);
  EXPECT_LE(tree.height(), 11);
}

TEST(PhAABBTest, ABoxIsTurnedAsItsCornersAre) {
  std::mt19937 numbers(7);
  std::uniform_real_distribution<float> any(-3.0f, 3.0f);
  const auto anywhere = [&] {
    return PhVector3f(any(numbers), any(numbers), any(numbers));
  };
  EXPECT_FALSE(PhAABB().transformed(PhMatrix4f::Identity()).isValid());
  for (int i = 0; i < 200; ++i) {
    PhAABB box;
    box.expand(anywhere());
    box.expand(anywhere());
    // Turned, squeezed, mirrored and skewed, and some of it flat.
    PhMatrix4f matrix = PhMatrix4f::Identity();
    for (int row = 0; row < 3; ++row)
      for (int column = 0; column < 4; ++column)
        matrix(row, column) = numbers() % 5 ? any(numbers) : 0.0f;
    PhAABB corners;
    for (int corner = 0; corner < 8; ++corner) {
      const auto at =
          matrix * PhVector4f((corner & 1) ? box.max.x() : box.min.x(),
                              (corner & 2) ? box.max.y() : box.min.y(),
                              (corner & 4) ? box.max.z() : box.min.z(), 1.0f);
      corners.expand(PhVector3f(at(0), at(1), at(2)));
    }
    const PhAABB turned = box.transformed(matrix);
    ASSERT_TRUE(turned.isValid());
    for (int axis = 0; axis < 3; ++axis) {
      EXPECT_NEAR(turned.min[axis], corners.min[axis], 1e-5f);
      EXPECT_NEAR(turned.max[axis], corners.max[axis], 1e-5f);
    }
  }
}
