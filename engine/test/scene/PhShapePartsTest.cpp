#include "reflection/PhTypeRegistry.hpp"
#include "render/PhShape2d.hpp"
#include "render/PhVectorCanvas2d.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhShapePartLayerComponents.hpp"
#include "scene/composite/components/PhVectorShapeMaterial2d.hpp"

#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// The fills and lines a Shape has beside its own.
namespace {

using Fill = PhShapeLayerComponent::Fill;
using Kind = PhShapeLayerComponent::Kind;
const PhColor kRed(1.0f, 0.0f, 0.0f, 1.0f);
const PhColor kBlue(0.0f, 0.0f, 1.0f, 1.0f);

template <typename Component> std::shared_ptr<Component> add(PhLayer &layer) {
  auto made = std::make_shared<Component>();
  layer.addComponent(made);
  return made;
}

// A rectangle of 200 by 100 pixels.
struct Fixture {
  PhLayer layer{"Shape"};
  std::shared_ptr<PhShapeLayerComponent> shape;

  // `under` of them come before the shape.
  explicit Fixture(int under = 0) {
    layer.setSize({200.0f, 100.0f});
    for (int i = 0; i < under; ++i)
      add<PhShapeFillLayerComponent>(layer);
    shape = add<PhShapeLayerComponent>(layer);
  }

  std::vector<PhShapeProvider2d::Overlay> overlays() {
    shape->onUpdateContent();
    const auto all = shape->overlays();
    return {all.begin(), all.end()};
  }
  float covered(const PhShape2d &of) const {
    const size_t stride = of.floatsPerVertex();
    const auto at = [&](size_t i) {
      const size_t v = of.indices[i] * stride;
      return PhVector2f(of.vertices[v] * layer.size().x(),
                        of.vertices[v + 1] * layer.size().y());
    };
    float sum = 0.0f;
    for (size_t i = 0; i + 2 < of.indices.size(); i += 3) {
      const PhVector2f a = at(i), u(at(i + 1) - a), v(at(i + 2) - a);
      sum += std::abs(u.x() * v.y() - u.y() * v.x()) * 0.5f;
    }
    return sum;
  }
  size_t drawnAsPaths() {
    shape->onUpdateContent();
    PhVectorCanvas2d canvas(200, 100);
    shape->drawPaths(canvas, {200.0f, 0.0f, 0.0f, 100.0f, 0.0f, 0.0f}, {});
    return canvas.pass(0).ops.size();
  }
};

const PhVectorShapeMaterial2d &
materialOf(const PhShapeProvider2d::Overlay &overlay) {
  return dynamic_cast<const PhVectorShapeMaterial2d &>(*overlay.material);
}

} // namespace

TEST(PhShapePartsTest, LieAsTheyAreListed) {
  Fixture all(1);
  all.shape->setLineWidth(2.0f);
  auto fill = add<PhShapeFillLayerComponent>(all.layer);
  fill->setFill(Fill::Solid);
  fill->setFillColor(kRed);
  auto line = add<PhShapeLineLayerComponent>(all.layer);
  line->setLineWidth(10.0f);
  line->setLineColor(kBlue);

  const auto overlays = all.overlays();
  ASSERT_EQ(overlays.size(), 4u);
  EXPECT_TRUE(overlays[0].under);
  EXPECT_TRUE(materialOf(overlays[0]).hasGradient());
  EXPECT_FALSE(overlays[1].under) << "the shape's own line";
  EXPECT_NEAR(all.covered(*overlays[1].shape), 600.0f * 2.0f, 0.5f);
  EXPECT_FALSE(overlays[2].under);
  EXPECT_EQ(materialOf(overlays[2]).fillColor, kRed);
  EXPECT_NEAR(all.covered(*overlays[2].shape), 20000.0f, 0.5f);
  EXPECT_EQ(materialOf(overlays[3]).fillColor, kBlue);
  EXPECT_NEAR(all.covered(*overlays[3].shape), 600.0f * 10.0f, 0.5f);
  EXPECT_EQ(all.drawnAsPaths(), 5u);

  // One that is switched off, or has nothing to show, is not there.
  fill->setEnabled(false);
  EXPECT_EQ(all.overlays().size(), 3u);
  line->setPaint(Fill::None);
  EXPECT_EQ(all.overlays().size(), 2u);
  EXPECT_EQ(all.drawnAsPaths(), 3u);
  all.shape->setFill(Fill::None);
  EXPECT_TRUE(all.shape->shape()->empty());
  EXPECT_EQ(all.overlays().size(), 2u) << "the others stay";
}

TEST(PhShapePartsTest, FollowTheOutlineOfTheShape) {
  Fixture all;
  auto fill = add<PhShapeFillLayerComponent>(all.layer);
  EXPECT_NEAR(all.covered(*all.overlays().at(0).shape), 20000.0f, 0.5f);
  all.shape->setKind(Kind::Ellipse);
  EXPECT_NEAR(all.covered(*all.overlays().at(0).shape), 15708.0f, 5.0f);

  // Also if that was another one while it was switched off.
  fill->setEnabled(false);
  all.overlays();
  all.shape->setKind(Kind::Rectangle);
  all.overlays();
  fill->setEnabled(true);
  EXPECT_NEAR(all.covered(*all.overlays().at(0).shape), 20000.0f, 0.5f);

  // An open path has no inside.
  all.shape->setKind(Kind::Path);
  all.shape->setClosed(false);
  EXPECT_TRUE(all.overlays().empty());

  // One that comes from another shape is of this one.
  Fixture other;
  other.shape->setKind(Kind::Ellipse);
  other.overlays();
  other.layer.addComponent(all.layer.detachComponent(fill.get()));
  const auto seen = other.shape->overlays();
  EXPECT_TRUE(seen.empty()) << "not before it is up to date";
  EXPECT_NEAR(other.covered(*other.overlays().at(0).shape), 15708.0f, 5.0f);
}

TEST(PhShapePartsTest, EachLineIsItsOwn) {
  Fixture all;
  all.shape->setLineWidth(4.0f);
  auto line = add<PhShapeLineLayerComponent>(all.layer);
  line->setLineWidth(2.0f);
  line->setDash(10.0f);
  line->setGap(5.0f);
  line->setLineCap(PhShapeLayerComponent::Cap::Flat);
  auto overlays = all.overlays();
  ASSERT_EQ(overlays.size(), 2u);
  const uint64_t fill = all.shape->shape()->revision;
  const uint64_t own = overlays[0].shape->revision;
  const uint64_t extra = overlays[1].shape->revision;
  EXPECT_NEAR(all.covered(*overlays[1].shape), 600.0f / 1.5f * 2.0f, 1.0f);

  line->setLineEnd(0.5f);
  overlays = all.overlays();
  EXPECT_NEAR(all.covered(*overlays[1].shape), 200.0f * 2.0f, 11.0f);
  EXPECT_GT(overlays[1].shape->revision, extra);
  EXPECT_EQ(overlays[0].shape->revision, own) << "made anew for nothing";
  EXPECT_EQ(all.shape->shape()->revision, fill);

  line->setLineWidth(-3.0f);
  EXPECT_FLOAT_EQ(line->lineWidth(), 0.0f);
  line->setLineEnd(std::numeric_limits<float>::infinity());
  EXPECT_FLOAT_EQ(line->lineEnd(), 0.5f);
  EXPECT_EQ(all.overlays().size(), 1u);
}

// What changes is drawn as paths, whichever of them it is.
TEST(PhShapePartsTest, OneThatChangesHasAllDrawnAsPaths) {
  Fixture all;
  auto fill = add<PhShapeFillLayerComponent>(all.layer);
  auto line = add<PhShapeLineLayerComponent>(all.layer);
  EXPECT_TRUE(all.shape->isPaths());
  for (int i = 0; i < 100; ++i)
    all.shape->onUpdateContent();
  EXPECT_FALSE(all.shape->isPaths());
  fill->setGradientEnd({0.3f, 0.9f});
  all.shape->onUpdateContent();
  EXPECT_FALSE(all.shape->isPaths()) << "only another colour";
  line->setDashOffset(3.0f);
  all.shape->onUpdateContent();
  EXPECT_TRUE(all.shape->isPaths());
}

TEST(PhShapePartsTest, ASoftEdgeIsThatOfEveryFill) {
  Fixture all;
  all.shape->setFill(Fill::None);
  all.shape->setFadeWidth(0.1f);
  all.shape->setFadeGamma(2.0f);
  all.shape->onUpdateContent();
  EXPECT_TRUE(all.shape->isPaths()) << "nothing to be soft";

  auto fill = add<PhShapeFillLayerComponent>(all.layer);
  auto line = add<PhShapeLineLayerComponent>(all.layer);
  const auto overlays = all.overlays();
  EXPECT_FALSE(all.shape->isPaths());
  ASSERT_EQ(overlays.size(), 2u);
  EXPECT_TRUE(materialOf(overlays[0]).usesTexture());
  EXPECT_FLOAT_EQ(materialOf(overlays[0]).fadeGamma, 2.0f);
  EXPECT_EQ(overlays[0].shape->indexCount(), 6u) << "a rectangle";
  EXPECT_FALSE(materialOf(overlays[1]).usesTexture()) << "a line has none";
  all.shape->setFill(Fill::Solid);
  const auto both = all.overlays();
  EXPECT_EQ(both.at(0).shape, all.shape->shape()) << "the same edge for both";
  all.shape->setFadeWidth(0.0f);
  EXPECT_FALSE(materialOf(all.overlays().at(0)).usesTexture());
}

// A fill fades by itself, one colour as well as a gradient.
TEST(PhShapePartsTest, AFillIsAsOpaqueAsItIsSetToBe) {
  Fixture all;
  all.shape->setFillColor(PhColor(1.0f, 0.0f, 0.0f, 0.5f));
  all.shape->setLineWidth(4.0f);
  auto fill = add<PhShapeFillLayerComponent>(all.layer);
  EXPECT_EQ(all.drawnAsPaths(), 3u);
  const auto alphaOf = [](const PhMaterial2d &material, size_t at) {
    const PhByteArray block =
        material.fragmentUniform(0.5f, false, PhColor(1.0f, 1.0f, 1.0f, 0.5f));
    float alpha = 0.0f;
    std::memcpy(&alpha, block.data() + at * sizeof(float), sizeof(float));
    return alpha;
  };
  EXPECT_FLOAT_EQ(alphaOf(*all.shape->material(), 3), 0.125f);
  all.shape->setFillOpacity(0.5f);
  EXPECT_FLOAT_EQ(alphaOf(*all.shape->material(), 3), 0.0625f);
  EXPECT_EQ(all.shape->fillColor(), PhColor(1.0f, 0.0f, 0.0f, 0.5f));

  fill->setFillOpacity(0.25f);
  const auto overlays = all.overlays();
  const PhVectorPaint faded =
      materialOf(overlays.at(1)).tinted(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  ASSERT_EQ(faded.stops.size(), 2u);
  for (const auto &stop : faded.stops)
    EXPECT_FLOAT_EQ(stop.color.a, 0.25f);
  EXPECT_FLOAT_EQ(materialOf(overlays.at(0)).opacity, 1.0f) << "the line";

  all.shape->setFillOpacity(-1.0f);
  fill->setFillOpacity(std::numeric_limits<float>::quiet_NaN());
  EXPECT_FLOAT_EQ(all.shape->fillOpacity(), 0.0f);
  EXPECT_FLOAT_EQ(fill->fillOpacity(), 0.25f);
  EXPECT_EQ(all.drawnAsPaths(), 2u) << "what is not seen is not drawn";
}

TEST(PhShapePartsTest, AreKeptInAFileInTheirOrder) {
  Fixture all(1);
  add<PhRendererLayerComponent>(all.layer);
  auto fill = add<PhShapeFillLayerComponent>(all.layer);
  fill->setFill(Fill::Radial);
  fill->setGradientEnd({0.75f, 0.25f});
  fill->setGradientFocus({0.25f, -0.5f});
  fill->setGradientAspect(0.5f);
  fill->setGradientSpread(PhShapeLayerComponent::Spread::Reflect);
  auto line = add<PhShapeLineLayerComponent>(all.layer);
  line->setPaint(Fill::Angular);
  line->setLineWidth(7.0f);
  const PhArchive saved =
      PhSceneNodeArchive::saveNode(all.layer, PhSceneNodeArchive::resolver());
  const auto node = PhSceneNodeArchive::instantiateNode(
      saved, [] { return std::make_unique<PhLayer>(); });
  ASSERT_NE(node, nullptr);
  auto &layer = static_cast<PhLayer &>(*node);
  const auto parts = layer.getComponents<PhShapePartLayerComponent>();
  ASSERT_EQ(parts.size(), 3u);
  EXPECT_EQ(layer.allComponents().front(), parts[0]) << "under the shape";
  auto *second = dynamic_cast<PhShapeFillLayerComponent *>(parts[1]);
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(second->fill(), Fill::Radial);
  EXPECT_FLOAT_EQ(second->gradientEnd().x(), 0.75f);
  EXPECT_EQ(second->gradientFocus(), PhVector2f(0.25f, -0.5f));
  EXPECT_FLOAT_EQ(second->gradientAspect(), 0.5f);
  EXPECT_EQ(second->gradientSpread(), PhShapeLayerComponent::Spread::Reflect);
  auto *third = dynamic_cast<PhShapeLineLayerComponent *>(parts[2]);
  ASSERT_NE(third, nullptr);
  EXPECT_EQ(third->paint(), Fill::Angular);
  EXPECT_FLOAT_EQ(third->lineWidth(), 7.0f);
}

TEST(PhShapePartsTest, AreForALayerWithAShape) {
  for (const char *name :
       {"ShapeFillLayerComponent", "ShapeLineLayerComponent"}) {
    auto *type = PhTypeRegistry::findType(name);
    ASSERT_NE(type, nullptr);
    PhLayer empty("Empty");
    EXPECT_EQ(
        phComponentMissingRequirement(type, phPresentComponentTypes(empty)),
        "ShapeLayerComponent");
    Fixture all;
    ASSERT_NE(all.layer.createComponent<>(name), nullptr);
    EXPECT_NE(all.layer.createComponent<>(name), nullptr) << "and any number";
    EXPECT_EQ(
        phComponentMissingRequirement(type, phPresentComponentTypes(all.layer)),
        "");
  }
}