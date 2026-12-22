#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphPort.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include "PhShaderCode.hpp"
#include "PhShaderCodeNode.hpp"
#include "PhShaderGraphTesting.hpp"
#include "PhShaderInputNodes.hpp"
#include "PhShaderLayerNodes.hpp"
#include "PhShaderSurfaceNode.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

std::vector<std::string> pins(const PhGraphNode &node) {
  std::vector<std::string> names;
  for (const auto *port : node.allPorts())
    names.push_back((port->isInput() ? "" : ">") + port->name() + ":" +
                    port->dataType());
  return names;
}
using Names = std::vector<std::string>;

} // namespace

TEST(PhShaderCode, KnowsWhatMainTakesAndGives) {
  const auto code = PhShaderCode::read(
      "// float4 main(float no) {}\n"
      "#define MAIN \\\n    main(\n"
      "struct Pair { float a; float b; };\n"
      "static const float kTable[2] = {1.0, 2.0};\n"
      "float helper(float x);\n"
      "float helper(float x) { return x; }\n"
      "float3 main(float2 uv, /* the , ) picture */ Picture source,\n"
      "            const float amount = max(0.5, (0.25)), in int count,\n"
      "            out float glow)\n"
      "{ glow = 0; return 0; }\n");
  ASSERT_EQ(code.error, "");
  EXPECT_EQ(code.returns, "float3");
  ASSERT_EQ(code.arguments.size(), 5u);
  EXPECT_EQ(code.arguments[0].type, "float2");
  EXPECT_TRUE(code.arguments[1].isPicture());
  EXPECT_EQ(code.arguments[2].otherwise, "max(0.5, (0.25))");
  EXPECT_EQ(code.arguments[2].line, 9);
  EXPECT_EQ(code.arguments[3].name, "count");
  EXPECT_TRUE(code.arguments[4].output);
  EXPECT_EQ(code.macros, Names{"MAIN"});
}

// What is taken out leaves its room: every line, and column, is as it was.
TEST(PhShaderCode, KeepsEveryPlace) {
  const std::string text = "float main(float a =\n 0.5, float b) { return a; }";
  const auto code = PhShaderCode::read(text);
  ASSERT_EQ(code.error, "");
  EXPECT_EQ(code.text, "float main(float a  \n    , float b) { return a; }");
}

TEST(PhShaderCode, SaysWhatIsWrongAndWhere) {
  const std::pair<const char *, const char *> kWrong[] = {
      {"", "Line 1: Write a main"},
      {"float f() { return 1; }", "Line 1: Write a main"},
      {"float main() { return 1; ", "Line 1: This { is not closed"},
      {"float main() { return 1; }\n}", "Line 2: This } closes nothing"},
      {"float main()\n{ return (1; }", "Line 2: This } is for the ( of line 2"},
      {"float main() { return 1; }\n/* on", "Line 2: This comment has no end"},
      {"\nfloat main(vec2 uv) { return 1; }", "Line 2: Write float2 for vec2"},
      {"float main(Texture2D t) { return 1; }", "Line 1: Write Picture for"},
      {"float main(float3x3 m) { return 1; }", "Line 1: A pin cannot be a"},
      {"float main(float2 uv : TEXCOORD0) { return 1; }",
       "Line 1: After uv there can be a value"},
      {"float main(float a, float a) { return 1; }",
       "Line 1: There is another argument a"},
      {"float main(float a,, float b) { return 1; }", "Line 1: There is an"},
      {"float main(float a,) { return 1; }", "Line 1: There is an argument"},
      {"float main(float) { return 1; }", "Line 1: An argument is a type"},
      {"float main(float code) { return 1; }", "Line 1: An argument cannot"},
      {"float main(out Picture p) { return 1; }", "Line 1: A Picture only"},
      {"void main(float a) { }", "Line 1: main gives nothing back"},
      {"Picture main(Picture p) { return p; }", "Line 1: Give a float4 back"},
      {"float4 main(float2 uv) : SV_Target { return 1; }",
       "Line 1: After the arguments of main comes a {"},
      {"float main() { return 1; }\nfloat main(float a) { return 1; }",
       "Line 2: There is another main"},
      {"\n#include \"other.hlsl\"\nfloat main() { return 1; }",
       "Line 2: #include has no files"},
      // Values the program would be asked for, and nobody sets.
      {"float PI = 3.14;\nfloat main() { return PI; }",
       "Line 1: Outside a function"},
      {"const float PI = 3.14;\nfloat main() { return PI; }",
       "Line 1: Outside a function"},
      {"struct S { float x; } s;\nfloat main() { return s.x; }",
       "Line 1: Outside a function"},
      {"\nTexture2D t : register(t0);\nfloat main() { return 1; }",
       "Line 2: Outside a function"},
      {"cbuffer B { float x; };\nfloat main() { return x; }",
       "Line 1: Values come in as arguments"}};
  for (const auto &[code, error] : kWrong)
    EXPECT_TRUE(PhShaderCode::read(code).error.starts_with(error))
        << code << "\n-> " << PhShaderCode::read(code).error;
}

TEST(PhShaderCode, KnowsWhenSmallerLevelsAreRead) {
  const auto levels = [](const std::string &read) {
    const auto code = PhShaderCode::read(
        "float4 main(float2 uv, Picture p) { return p." + read + "; }");
    EXPECT_EQ(code.error, "");
    return code.usesLevels;
  };
  EXPECT_FALSE(levels("Sample(uv)"));
  EXPECT_FALSE(levels("SampleLevel(uv, 0)"));
  EXPECT_FALSE(levels("SampleLevel(max(uv, 1.0), 0.0f)"));
  EXPECT_TRUE(levels("SampleLevel(uv, 2.0)"));
  EXPECT_TRUE(levels("SampleLevel(uv, uv.x)"));
}

TEST(PhShaderCodeNode, HasThePinsOfItsCode) {
  PhShaderCodeNode node;
  node.setCode("float4 main(Picture source, float2 uv, int n, float3 tint)\n"
               "{ return 0; }");
  EXPECT_EQ(pins(node), (Names{"source:texture2d", "uv:float2", "n:float",
                               "tint:float3", ">out:float4", ">alpha:float"}));
  node.setCode("void main(float a, out float3 color, out float alpha) { }");
  EXPECT_EQ(pins(node), (Names{"a:float", ">color:float3", ">alpha:float"}));
}

// A wire is there for as long as its pin, and again when that is: while the
// code is half written, when an argument is moved, after an undo.
TEST(PhShaderCodeNode, KeepsItsWires) {
  Drawing drawing(PhLayerShaderResource::kFamily);
  auto *value = drawing.add<PhShaderFloatNode>();
  auto *node = drawing.add<PhShaderCodeNode>();
  const std::string before = "float main(float a, float b) { return a; }";
  node->setCode(before);
  drawing.wire(value, "out", node, "b");
  const auto wiredTo = [&]() -> std::string {
    const auto wires = drawing.graph.connections();
    const auto *port = wires.empty() ? nullptr : wires[0]->toPort();
    return port && port->node() == node ? port->name() : "";
  };
  ASSERT_EQ(wiredTo(), "b");
  node->setCode("float main(float a, float b");
  EXPECT_EQ(wiredTo(), "b");
  node->setCode("float main(float3 b, float a) { return a; }");
  EXPECT_EQ(wiredTo(), "b");
  EXPECT_EQ(pins(*node), (Names{"b:float3", "a:float", ">out:float"}));
  node->setCode("float main(float a) { return a; }");
  EXPECT_EQ(wiredTo(), "");
  node->setCode("float main(Picture b) { return 1; }");
  EXPECT_EQ(wiredTo(), "") << "a number is no picture";
  node->setCode(before);
  EXPECT_EQ(wiredTo(), "b");
}

// A graph is saved as it is, with an error in it too.
TEST(PhShaderCodeNode, ComesBackFromAFileAsItWas) {
  for (const bool broken : {false, true}) {
    Drawing drawing(PhLayerShaderResource::kFamily);
    auto *value = drawing.add<PhShaderFloatNode>();
    auto *node = drawing.add<PhShaderCodeNode>();
    node->setCode("float main(float a, Picture b) { return a; }");
    drawing.wire(value, "out", node, "a");
    if (broken)
      node->setCode("float main(float a, Picture b { return a; }");
    PhGraph again;
    again.setFamily(PhLayerShaderResource::kFamily);
    ASSERT_TRUE(PhGraphArchive::loadGraph(again, drawing.model()));
    auto *read = dynamic_cast<PhShaderCodeNode *>(again.findNode(node->id()));
    ASSERT_TRUE(read);
    EXPECT_EQ(read->code(), node->code());
    EXPECT_EQ(pins(*read), (Names{"a:float", "b:texture2d", ">out:float"}));
    ASSERT_EQ(again.connections().size(), 1u);
    EXPECT_EQ(again.connections()[0]->toPort(), read->findInput("a"));
  }
}

TEST(PhShaderCodeNode, AMaterialHasNoPictures) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto *node = drawing.add<PhShaderCodeNode>();
  node->setCode("float3 main(\n    Picture p) { return p.Sample(0).rgb; }");
  drawing.wire(node, "out", surface, "baseColor");
  const auto source = written(drawing);
  ASSERT_EQ(source.issues.size(), 1u);
  EXPECT_EQ(source.issues[0].node, node->id());
  EXPECT_TRUE(source.issues[0].message.starts_with("Line 2: "));
}
