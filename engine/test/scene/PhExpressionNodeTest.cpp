// The Expression node: its inputs follow its formula, and keep their wires
// while it is being typed.

#include <command/graph/PhPropertyPinCommand.hpp>
#include <graph/PhGraphArchive.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/nodes/math/PhExpressionNode.hpp>
#include <graph/nodes/math/PhValueNode.hpp>
#include <graph/nodes/math/PhVec3Node.hpp>
#include <graph/nodes/text/PhFormatTextNode.hpp>
#include <graph/nodes/text/PhTextNode.hpp>
#include <math/PhVector.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include "PhGraphAssetsTest.hpp"

namespace {

std::vector<std::string> inputsOf(const PhGraphNode &node) {
  std::vector<std::string> names;
  for (const auto *port : node.inputs())
    names.push_back(port->name());
  return names;
}

using Names = std::vector<std::string>;

double outOf(const PhGraphNode &node) {
  return node.findOutput("out")->value().toReal();
}

PhValueNode *number(PhGraphScene &scene, double value) {
  auto *node = add<PhValueNode>(scene);
  node->setValue(value);
  return node;
}

void wireInto(PhGraphScene &scene, PhGraphNode *from, PhGraphNode *to,
              const char *input) {
  ASSERT_NE(scene.graph().connect(from->outputs()[0], to->findInput(input)),
            nullptr);
}

class PhExpressionNodeTest : public PhGraphAssetsTest {
protected:
  PhGraphScene scene;
};

} // namespace

TEST_F(PhExpressionNodeTest, ItsNamesAreItsInputs) {
  auto *node = add<PhExpressionNode>(scene);
  EXPECT_EQ(inputsOf(*node), (Names{"a", "b"}));
  node->setExpression("speed * sin(time) + offset.x + speed + frame");
  EXPECT_EQ(inputsOf(*node), (Names{"speed", "offset"}));
  node->setExpression("pi");
  EXPECT_TRUE(inputsOf(*node).empty());
}

TEST_F(PhExpressionNodeTest, WorksOutWhatArrives) {
  auto *node = add<PhExpressionNode>(scene);
  node->setExpression("a * 2 + b");
  wireInto(scene, number(scene, 3.0), node, "a");
  scene.graph().process();
  EXPECT_DOUBLE_EQ(outOf(*node), 6.0) << "nothing wired in is 0";
  wireInto(scene, number(scene, 0.5), node, "b");
  scene.graph().process();
  EXPECT_DOUBLE_EQ(outOf(*node), 6.5);
  EXPECT_EQ(node->status().severity, PhSeverity::Ok);

  // Of a comparison, a truth value.
  node->setExpression("a > b");
  scene.graph().process();
  EXPECT_TRUE(node->findOutput("out")->value().isBool());
  EXPECT_TRUE(node->findOutput("out")->value().toBool());
}

TEST_F(PhExpressionNodeTest, WorksOutVectors) {
  auto *vector = add<PhVec3Node>(scene);
  wireInto(scene, number(scene, 2.0), vector, "y");
  auto *node = add<PhExpressionNode>(scene);
  node->setExpression("v * 10 + vec3(1, 0, 0)");
  wireInto(scene, vector, node, "v");
  scene.graph().process();
  const auto out = node->findOutput("out")->value().getAs<PhVector3f>();
  ASSERT_TRUE(out);
  EXPECT_FLOAT_EQ(out->x(), 1.0f);
  EXPECT_FLOAT_EQ(out->y(), 20.0f);
}

// Between two formulas there are many that cannot be read, or ask for less.
TEST_F(PhExpressionNodeTest, KeepsItsWiresWhileItIsTyped) {
  auto *node = add<PhExpressionNode>(scene);
  auto *a = number(scene, 3.0);
  auto *b = number(scene, 4.0);
  wireInto(scene, a, node, "a");
  wireInto(scene, b, node, "b");
  scene.graph().process();
  EXPECT_DOUBLE_EQ(outOf(*node), 7.0);
  const std::string id = node->findInput("b")->id();

  node->setExpression("a * (b +");
  EXPECT_EQ(inputsOf(*node), (Names{"a", "b"}));
  EXPECT_EQ(node->status().severity, PhSeverity::Error);
  scene.graph().process();
  EXPECT_DOUBLE_EQ(outOf(*node), 7.0) << "the last there was";

  node->setExpression("a");
  EXPECT_EQ(inputsOf(*node), (Names{"a"}));
  scene.graph().process();
  EXPECT_DOUBLE_EQ(outOf(*node), 3.0);

  node->setExpression("b - a");
  EXPECT_EQ(inputsOf(*node), (Names{"b", "a"}));
  EXPECT_EQ(node->findInput("b")->id(), id);
  scene.graph().process();
  EXPECT_DOUBLE_EQ(outOf(*node), 1.0) << "wired as before";
}

TEST_F(PhExpressionNodeTest, SaysWhatItCannotWorkWithAndGoesOnAfter) {
  auto *text = add<PhTextNode>(scene);
  text->setText("hello");
  auto *node = add<PhExpressionNode>(scene);
  node->setExpression("a + 1");
  wireInto(scene, text, node, "a");
  scene.graph().process();
  EXPECT_EQ(node->status().severity, PhSeverity::Error);
  EXPECT_NE(node->status().message.find("a is not a number"),
            std::string::npos);
  text->setText("41");
  scene.graph().process();
  EXPECT_EQ(node->status().severity, PhSeverity::Ok);
  EXPECT_DOUBLE_EQ(outOf(*node), 42.0);
}

TEST_F(PhExpressionNodeTest, GoesByTheTimeOfTheScene) {
  auto *node = add<PhExpressionNode>(scene);
  node->setExpression("vec3(time, deltaTime, frame)");
  EXPECT_EQ(node->executionPolicy(), PhGraphExecutionPolicy::EveryFrame);
  scene.load();
  scene.start();
  for (int i = 0; i < 4; ++i)
    scene.update(0.25);
  auto out = node->findOutput("out")->value().getAs<PhVector3f>();
  ASSERT_TRUE(out);
  EXPECT_FLOAT_EQ(out->x(), 1.0f);
  EXPECT_FLOAT_EQ(out->y(), 0.25f);
  EXPECT_FLOAT_EQ(out->z(), 4.0f);
  // Over again from the start.
  scene.stop();
  scene.start();
  scene.update(0.5);
  out = node->findOutput("out")->value().getAs<PhVector3f>();
  EXPECT_FLOAT_EQ(out->x(), 0.5f);
  EXPECT_FLOAT_EQ(out->z(), 1.0f);
  scene.stop();

  node->setExpression("a");
  EXPECT_EQ(node->executionPolicy(), PhGraphExecutionPolicy::OnInputChanged);
}

TEST_F(PhExpressionNodeTest, ComesBackFromAFileWiredAsItWas) {
  for (const std::string formula : {"gain * 2", "gain * (2"}) {
    PhGraphScene written;
    auto *node = add<PhExpressionNode>(written);
    node->setExpression("gain * 2");
    wireInto(written, number(written, 5.0), node, "gain");
    node->setExpression(formula);

    PhGraphScene read;
    ASSERT_TRUE(PhGraphArchive::loadGraph(
        read.graph(), PhGraphArchive::saveGraph(written.graph())));
    PhExpressionNode *loaded = nullptr;
    for (auto *each : read.graph().nodes())
      if (auto *found = dynamic_cast<PhExpressionNode *>(each))
        loaded = found;
    ASSERT_TRUE(loaded);
    EXPECT_EQ(loaded->expression(), formula);
    EXPECT_EQ(inputsOf(*loaded), (Names{"gain"})) << formula;
    loaded->setExpression("gain * 2");
    read.graph().process();
    EXPECT_DOUBLE_EQ(outOf(*loaded), 10.0) << formula;
  }
}

// A text that names the node's pins, driven by one of them: they change while
// the node is being given its values.
TEST_F(PhExpressionNodeTest, TheFormulaItselfCanComeFromAWire) {
  auto *text = add<PhTextNode>(scene);
  text->setText("p + q + r + s + t + u + v + w");
  auto *node = add<PhExpressionNode>(scene);
  ASSERT_TRUE(node->exposeProperty("expression"));
  wireInto(scene, text, node, "expression");
  scene.graph().process();
  EXPECT_EQ(inputsOf(*node),
            (Names{"expression", "p", "q", "r", "s", "t", "u", "v", "w"}));
  EXPECT_NE(node->propertyPin("expression"), nullptr);
  // One named like that pin is a pin of its own.
  text->setText("expression + 1");
  scene.graph().process();
  EXPECT_EQ(inputsOf(*node), (Names{"expression", "expression"}));
  EXPECT_DOUBLE_EQ(outOf(*node), 1.0);

  auto *format = add<PhFormatTextNode>(scene);
  ASSERT_TRUE(format->exposeProperty("format"));
  auto *holes = add<PhTextNode>(scene);
  holes->setText("{{a}}{{b}}{{c}}{{d}}{{e}}{{f}}{{g}}{{h}}!");
  wireInto(scene, holes, format, "format");
  scene.graph().process();
  EXPECT_EQ(format->inputs().size(), 9u);
  EXPECT_EQ(format->findOutput("text")->value().toString(), "!");
}
