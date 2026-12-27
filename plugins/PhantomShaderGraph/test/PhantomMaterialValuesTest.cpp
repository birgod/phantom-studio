#include <animation/PhAnimationClip.hpp>
#include <animation/PhTimeline.hpp>
#include <scene/3d/components/PhMaterialValuesComponent3d.hpp>
#include <scene/3d/components/PhTimelineComponent3d.hpp>
#include "PhShaderInputNodes.hpp"
#include "PhShaderSceneTesting.hpp"
#include "PhShaderVectorNodes.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// Values of a graph's material set for one node (PhMaterialValuesComponent3d).
// What is drawn is held against the same thing with a material of its own that
// has those values.
namespace {

using Members = std::map<std::string, PhVariant>;
using List = std::vector<PhVariant>;

PhVariant numbers(List list) {
  return PhVariant(std::make_shared<List>(std::move(list)));
}

class PhMaterialValues : public PhShaderSceneTest {
protected:
  PhMaterialValues() { smoothEdges = false; }

  // Its `tint`, lifted by its `lift`, so that a value is in the shadow, too.
  void SetUp() override {
    PhShaderSceneTest::SetUp();
    if (IsSkipped())
      return;
    Drawing drawing;
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    surface->setMaxOffset(1.0f);
    auto *tint = drawing.add<PhShaderColorNode>();
    tint->setParameter("tint");
    drawing.wire(tint, "color", surface, "baseColor");
    auto *lift = drawing.add<PhShaderFloatNode>();
    lift->setParameter("lift");
    auto *up = drawing.add<PhShaderCombineNode>();
    drawing.wire(lift, "out", up, "y");
    drawing.wire(up, "xyz", surface, "offset");
    compile(drawing);
    material->setValue("tint", numbers({0.2, 0.7, 0.3, 1.0}));
    material->setValue("lift", PhVariant(0.1));
    ball = resource(PhPrimitiveMesh3d::makeSphereGeometry(0.4f, 48, 32));
  }

  std::shared_ptr<PhMesh3dResource> ball;

  PhNode3d *put(PhNode3d *in, float x,
                std::shared_ptr<PhMaterial3dResource> m) {
    auto *node = in->addChild(std::make_unique<PhNode3d>("Ball"));
    node->transform().setPosition({x, 0.4f, 0.0f});
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(ball));
    node->addComponent(std::move(shape));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterials({std::move(m)});
    node->addComponent(std::move(renderer));
    return node;
  }
  static std::shared_ptr<PhMaterialValuesComponent3d> set(PhNode3d *node) {
    auto values = std::make_shared<PhMaterialValuesComponent3d>();
    node->addComponent(values);
    return values;
  }
  // Another material with the same graph.
  std::shared_ptr<PhGraphMaterial3dResource> with(PhVariant tint, double lift) {
    auto other = std::make_shared<PhGraphMaterial3dResource>();
    other->setGraph(PhRef<PhShaderGraphResource>(graph));
    other->setValue("tint", tint);
    other->setValue("lift", PhVariant(lift));
    return other;
  }

  PhImage now() {
    scene.advanceContent(0.0);
    return picture();
  }
  // As it is with `materials` on the balls instead, nothing over them.
  PhImage
  reference(const std::vector<PhNode3d *> &balls,
            std::vector<std::shared_ptr<PhMaterial3dResource>> materials) {
    const auto enable = [&](bool enabled) {
      for (PhNode3d *each : balls)
        for (auto *values : each->getComponents<PhMaterialValuesComponent3d>())
          values->setEnabled(enabled);
    };
    enable(false);
    for (size_t i = 0; i < balls.size(); ++i)
      renderer(balls[i])->setMaterials({materials[i]});
    PhImage drawn = picture();
    for (PhNode3d *each : balls)
      renderer(each)->setMaterials({material});
    enable(true);
    return drawn;
  }
  static PhMeshRendererComponent3d *renderer(PhNode3d *node) {
    return node->getComponent<PhMeshRendererComponent3d>();
  }
  const PhVariant red = numbers({0.9, 0.1, 0.1, 1.0});
  const PhVariant green = numbers({0.2, 0.7, 0.3, 1.0}); // the material's
};

} // namespace

TEST_F(PhMaterialValues, AreOfTheirNodeAlone) {
  auto *left = put(scene.rootNode(), -0.8f, material);
  auto *right = put(scene.rootNode(), 0.8f, material);
  const PhImage plainly = now();
  const PhImage tinted = reference({left, right}, {with(red, 0.1), material});
  const PhImage both = reference({left, right}, {with(red, 0.6), material});
  ASSERT_GT(between(plainly, tinted).far, 500);
  ASSERT_GT(between(tinted, both).far, 500);

  const auto program = graph->program();
  const auto values = set(left);
  EXPECT_EQ(between(plainly, now(), 0).far, 0) << "nothing is set yet";
  EXPECT_EQ(values->status().severity, PhSeverity::Ok);
  values->setValue("tint", red);
  EXPECT_EQ(between(tinted, now(), 0).far, 0);
  values->setValue("lift", PhVariant(0.6));
  EXPECT_EQ(between(both, now(), 0).far, 0);
  EXPECT_EQ(graph->program(), program) << "nothing is compiled for it";

  const auto own = material->values().getAs<Members>();
  ASSERT_TRUE(own && own->contains("lift"));
  EXPECT_DOUBLE_EQ(own->at("lift").toDouble(), 0.1) << "the material's stay";
  EXPECT_EQ(renderer(left)->getMaterialAt(0), material);

  values->setValue("lift", PhVariant());
  EXPECT_EQ(between(tinted, now(), 0).far, 0);
  values->setEnabled(false);
  EXPECT_EQ(between(plainly, now(), 0).far, 0);
  values->setEnabled(true);
  EXPECT_EQ(between(tinted, now(), 0).far, 0);
  left->removeComponent(values.get());
  EXPECT_EQ(between(plainly, now(), 0).far, 0);
}

// What is changed on the material is seen, but where a value is over it.
TEST_F(PhMaterialValues, TheRestIsTheMaterials) {
  auto *node = put(scene.rootNode(), 0.0f, material);
  const auto values = set(node);
  values->setValue("tint", red);
  now();
  const auto lifted = with(red, 0.5);
  const PhImage expected = reference({node}, {lifted});
  material->setValue("lift", PhVariant(0.5));
  material->setValue("tint", numbers({0.1, 0.1, 0.9, 1.0}));
  EXPECT_EQ(between(expected, now(), 0).far, 0);

  lifted->setAdditive(true);
  const PhImage glowing = reference({node}, {lifted});
  ASSERT_GT(between(expected, glowing).far, 500);
  material->setAdditive(true);
  EXPECT_EQ(between(glowing, now(), 0).far, 0);
}

// All that is under the node, but for what has values of its own.
TEST_F(PhMaterialValues, ReachWhatIsUnderTheNode) {
  auto *model = add("Model");
  auto *one = put(model, -1.0f, material);
  auto *group = model->addChild(std::make_unique<PhNode3d>("Group"));
  auto *two = put(group, 0.0f, material);
  auto *three = put(group, 1.0f, material);
  const auto other = with(green, 0.1);
  const auto blue = with(numbers({0.1, 0.1, 0.9, 1.0}), 0.1);
  const std::vector<PhNode3d *> balls{one, two, three};
  const PhImage plainly = now();
  const PhImage all =
      reference(balls, {with(red, 0.1), with(red, 0.1), with(red, 0.1)});
  const PhImage apart =
      reference(balls, {with(red, 0.1), with(red, 0.1), blue});

  const auto values = set(model);
  values->setValue("tint", red);
  EXPECT_EQ(between(all, now(), 0).far, 0);
  const auto inner = set(three);
  inner->setValue("tint", numbers({0.1, 0.1, 0.9, 1.0}));
  EXPECT_EQ(between(apart, now(), 0).far, 0);
  three->removeComponent(inner.get());
  EXPECT_EQ(between(all, now(), 0).far, 0);

  // Another material's are not touched, until they are those meant.
  renderer(three)->setMaterials({other});
  const PhImage but = now();
  EXPECT_GT(between(all, but).far, 200);
  EXPECT_EQ(renderer(three)->getLiveMaterialAt(0), nullptr);
  values->setMaterial(PhRef<PhGraphMaterial3dResource>(other));
  now();
  EXPECT_EQ(renderer(one)->getLiveMaterialAt(0), nullptr);
  EXPECT_NE(renderer(three)->getLiveMaterialAt(0), nullptr);
  renderer(three)->setMaterials({material});
  EXPECT_EQ(between(plainly, now(), 0).far, 0);
  EXPECT_EQ(values->status().severity, PhSeverity::Error);
}

TEST_F(PhMaterialValues, StartFromTheMaterials) {
  auto *node = put(scene.rootNode(), 0.0f, material);
  const auto values = set(node);
  material->setValue("tint", numbers({0.25, 0.5}));
  now();
  std::vector<std::string> names;
  const auto declared = values->parameters().getAs<List>();
  ASSERT_TRUE(declared);
  for (const PhVariant &entry : *declared) {
    const auto fields = entry.getAs<Members>();
    ASSERT_TRUE(fields);
    names.push_back(fields->at("name").toString());
    if (names.back() == "lift") {
      EXPECT_DOUBLE_EQ(fields->at("default").toDouble(), 0.1);
      continue;
    }
    const auto tint = fields->at("default").getAs<List>();
    ASSERT_TRUE(tint);
    ASSERT_EQ(tint->size(), 4u) << "the graph's where the material has none";
    EXPECT_DOUBLE_EQ((*tint)[0].toDouble(), 0.25);
    EXPECT_DOUBLE_EQ((*tint)[1].toDouble(), 0.5);
  }
  std::ranges::sort(names);
  EXPECT_EQ(names, (std::vector<std::string>{"lift", "tint"}));

  int told = 0;
  values->propertyChanged().connect([&](const PhPropertyChangeEvent &event) {
    told += event.propertyPath == "parameters";
  });
  now();
  EXPECT_EQ(told, 0);
  material->setValue("lift", PhVariant(0.3));
  now();
  EXPECT_EQ(told, 1);
}

TEST_F(PhMaterialValues, ATimelineMovesThem) {
  auto *left = put(scene.rootNode(), -0.8f, material);
  auto *right = put(scene.rootNode(), 0.8f, material);
  const auto values = set(left);
  now();
  const auto moved = with(numbers({0.5, 0.25, 0.2, 1.0}), 0.35);
  const PhImage expected = reference({left, right}, {moved, material});

  auto timeline = std::make_shared<PhTimelineComponent3d>();
  timeline->setAutoPlay(false);
  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation, "Ball");
  track.target = values->id();
  PhTimelineClip clip;
  const auto key = [&](const char *path, const char *type,
                       std::vector<std::pair<double, double>> channels) {
    auto &keyed = clip.animation.track(path, type);
    keyed.ensureChannels(channels.size());
    for (size_t i = 0; i < channels.size(); ++i) {
      keyed.channel(i).insertKey({0.0, channels[i].first, PhKeyInterp::Linear});
      keyed.channel(i).insertKey(
          {2.0, channels[i].second, PhKeyInterp::Linear});
    }
  };
  key("values[tint]", "Color", {{1, 0}, {0, 0.5}, {0.2, 0.2}, {1, 1}});
  key("values[lift]", "float", {{0.0, 0.7}});
  track.clips.push_back(clip);
  timeline->setTimeline(tl);
  add("Timeline")->addComponent(timeline);
  timeline->setTime(1.0);
  timeline->evaluateNow();
  EXPECT_LE(between(expected, now(), 1).far, 0);
  EXPECT_DOUBLE_EQ(material->values().getAs<Members>()->at("lift").toDouble(),
                   0.1);
}
