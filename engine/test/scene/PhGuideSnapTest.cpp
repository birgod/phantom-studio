#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhGuideLayerComponent.hpp>

#include <algorithm>
#include <memory>

#include <gtest/gtest.h>

// A guide is only worth drawing if things land on it. These check the lines it
// publishes -- which is the whole of what snapping consumes, so it is the layer
// worth pinning: the drag then only has to pick the nearest one.
namespace {

constexpr float kSize = 1200.0f;

// A guide covering a 1200x600 rect centred on the origin, cut into `columns`
// by `rows`.
PhGuideLayerComponent *makeGuide(PhSceneComposite &scene, int columns,
                                 int rows) {
  auto *node =
      scene.getRootLayer()->addChild(std::make_unique<PhLayer>("Guide"));
  node->setSize({kSize, kSize / 2.0f});
  auto guide = std::make_shared<PhGuideLayerComponent>();
  guide->setColumns(columns);
  guide->setRows(rows);
  auto *raw = guide.get();
  node->addComponent(std::move(guide));
  return raw;
}

bool hasLine(const std::vector<float> &lines, float value) {
  return std::any_of(lines.begin(), lines.end(), [value](float line) {
    return std::abs(line - value) < 0.01f;
  });
}

} // namespace

// The lattice includes its own outer edges: the outside of a video wall is as
// much a line to land on as any seam inside it.
TEST(PhGuideSnapTest, TheLatticeIncludesItsOwnEdges) {
  PhSceneComposite scene;
  auto *guide = makeGuide(scene, 2, 1);

  std::vector<float> xs;
  std::vector<float> ys;
  guide->collectSnapLines(xs, ys);

  // Centred on the origin: x runs -600..600, y runs -300..300.
  EXPECT_EQ(xs.size(), 3u) << "two columns means three lines";
  EXPECT_TRUE(hasLine(xs, -600.0f));
  EXPECT_TRUE(hasLine(xs, 0.0f)) << "the seam between the two columns";
  EXPECT_TRUE(hasLine(xs, 600.0f));

  EXPECT_EQ(ys.size(), 2u);
  EXPECT_TRUE(hasLine(ys, -300.0f));
  EXPECT_TRUE(hasLine(ys, 300.0f));
}

// The lines follow the node, so moving the guide moves what things land on.
TEST(PhGuideSnapTest, LinesFollowTheNode) {
  PhSceneComposite scene;
  auto *guide = makeGuide(scene, 2, 1);
  guide->getLayer()->setPosition({100.0f, 0.0f});

  std::vector<float> xs;
  std::vector<float> ys;
  guide->collectSnapLines(xs, ys);
  EXPECT_TRUE(hasLine(xs, 100.0f)) << "the seam moved with the guide";
  EXPECT_TRUE(hasLine(xs, -500.0f));
}

// Switching the guide off stops it drawing and stops it pulling in one act.
// Two switches for what a person thinks of as one thing is how you end up with
// an invisible guide that still grabs.
TEST(PhGuideSnapTest, DisablingTheGuideStopsItPulling) {
  PhSceneComposite scene;
  auto *guide = makeGuide(scene, 4, 2);
  guide->setEnabled(false);

  std::vector<float> xs;
  std::vector<float> ys;
  guide->collectSnapLines(xs, ys);
  EXPECT_TRUE(xs.empty());
  EXPECT_TRUE(ys.empty());

  // And the node's own active flag does it too: hiding the node hides its
  // lines, which is what hiding it looks like it should do.
  guide->setEnabled(true);
  guide->getLayer()->setActive(false);
  guide->collectSnapLines(xs, ys);
  EXPECT_TRUE(xs.empty());
  EXPECT_TRUE(ys.empty());
}

// Every guide in the scene contributes, so a wall laid out against two lattices
// snaps to both.
TEST(PhGuideSnapTest, EveryGuideInTheSceneContributes) {
  PhSceneComposite scene;
  makeGuide(scene, 2, 1);
  auto *second = makeGuide(scene, 2, 1);
  second->getLayer()->setPosition({0.0f, 1000.0f});

  std::vector<float> xs;
  std::vector<float> ys;
  phCollectGuideLines(scene, xs, ys);
  EXPECT_TRUE(hasLine(ys, 300.0f)) << "the first guide's top edge";
  EXPECT_TRUE(hasLine(ys, 1300.0f)) << "the second guide's top edge";
}
