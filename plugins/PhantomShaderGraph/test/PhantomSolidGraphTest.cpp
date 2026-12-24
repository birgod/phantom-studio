#include <PhEngine.hpp>
#include <core/PhByteArray.hpp>
#include <gpu/PhGpuBuffer.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuComputePipeline.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <graph/PhGraphPort.hpp>
#include <resource/graph/PhSolidGraphResource.hpp>
#include "PhShaderGraphTesting.hpp"
#include "PhShaderInputNodes.hpp"
#include "PhShaderMathNodes.hpp"
#include "PhShaderSolidNodes.hpp"
#include "PhShaderSurfaceNode.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// A graph of a solid: what is written of it, and the distances it comes to on
// the GPU, held against the same sums done here.
namespace {

constexpr const char *kFamily = PhSolidGraphResource::kFamily;
using Operation = PhShaderSolidCombineNode::Operation;

std::vector<std::string> messages(const Drawing &drawing) {
  std::vector<std::string> all;
  for (const auto &issue : written(drawing).issues)
    all.push_back(issue.message);
  return all;
}

TEST(PhSolidGraphWriter, NeedsAnOutputWithAShape) {
  Drawing drawing(kFamily);
  ASSERT_EQ(messages(drawing).size(), 1u);
  EXPECT_TRUE(messages(drawing)[0].starts_with("Add a Solid Output"));
  auto *output = drawing.add<PhShaderSolidOutputNode>();
  auto issues = written(drawing).issues;
  ASSERT_EQ(issues.size(), 1u);
  EXPECT_EQ(issues[0].node, output->id());
  drawing.wire(drawing.add<PhShaderSolidSphereNode>(), "distance", output,
               "distance");
  const auto source = written(drawing);
  EXPECT_TRUE(source.issues.empty()) << text(source.issues);
  EXPECT_EQ(source.program.shading, PhShaderGraphProgram::Shading::Solid);
  EXPECT_FALSE(source.code.empty());
}

// They are of no use elsewhere, and what is of a surface is of none here.
TEST(PhSolidGraphWriter, ItsNodesAreItsOwn) {
  const auto has = [](const char *family, const char *name) {
    PhGraph graph;
    graph.setFamily(family);
    const auto names = graph.nodeTypeNames();
    return std::ranges::find(names, name) != names.end();
  };
  EXPECT_TRUE(has(kFamily, "ShaderSolidSphereNode"));
  EXPECT_TRUE(has(kFamily, "ShaderMathNode"));
  EXPECT_FALSE(has(kFamily, "ShaderSurfaceNode"));
  EXPECT_FALSE(has(kFamily, "ShaderParticleNode"));
  EXPECT_FALSE(has("shader", "ShaderSolidSphereNode"));
  EXPECT_FALSE(has("particleGraph", "ShaderSolidOutputNode"));
}

class PhSolidGraphCross : public ::testing::Test {
protected:
  PhShaderCross compiler{bundle()};
  TempProject project;
};

TEST_F(PhSolidGraphCross, ANewOneCompiles) {
  const PhArchive file = PhArchive::parse(PhSolidGraphResource::newFile(""),
                                          PhArchive::Format::YAML);
  EXPECT_EQ(text(compiled(compiler, file, kFamily, project.path)), "");
}

// All of them in one graph, unwired and wired, as of particles.
TEST_F(PhSolidGraphCross, EveryNodeCompiles) {
  PhGraph catalog;
  catalog.setFamily(kFamily);
  const auto names = catalog.nodeTypeNames();
  ASSERT_GE(names.size(), 20u);
  Drawing drawing(kFamily);
  auto *output = drawing.add<PhShaderSolidOutputNode>();
  auto *color = drawing.add<PhShaderColorNode>();
  PhGraphNode *sum = nullptr;
  for (const std::string &name : names) {
    if (name == "ShaderSolidOutputNode")
      continue;
    for (const bool wired : {false, true}) {
      auto *node = drawing.graph.createNode(name);
      ASSERT_TRUE(node) << name;
      if (wired)
        for (auto *port : node->inputs())
          drawing.wire(color, "color", node, port->name().c_str());
      for (auto *port : node->outputs()) {
        auto *add = drawing.add<PhShaderMathNode>();
        add->setOperation(PhShaderMathNode::Operation::Add);
        drawing.wire(node, port->name().c_str(), add, "a");
        if (sum)
          drawing.wire(sum, "out", add, "b");
        sum = add;
      }
    }
  }
  for (auto *port : output->inputs())
    drawing.wire(sum, "out", output, port->name().c_str());
  EXPECT_EQ(text(compiled(compiler, drawing.model(), kFamily, project.path)),
            "");
}

// ── On the GPU ───────────────────────────────────────────────────────────────

struct Float4 {
  float x = 0, y = 0, z = 0, w = 0;
};

float sphere(const PhVector3f &p, float radius) { return p.norm() - radius; }

float box(const PhVector3f &p, const PhVector3f &size, float rounding) {
  const float x = std::abs(p.x()) - size.x() * 0.5f + rounding;
  const float y = std::abs(p.y()) - size.y() * 0.5f + rounding;
  const float z = std::abs(p.z()) - size.z() * 0.5f + rounding;
  const float outside =
      std::hypot(std::max(x, 0.0f), std::max(y, 0.0f), std::max(z, 0.0f));
  return outside + std::min(std::max({x, y, z}), 0.0f) - rounding;
}

// By another way to say it than the shader's: what is taken off the nearer one
// where the two are within `blend`.
float both(Operation operation, float a, float b, float blend) {
  if (operation == Operation::Subtract)
    return both(Operation::Intersect, a, -b, blend);
  if (operation == Operation::Intersect)
    return -both(Operation::Union, -a, -b, blend);
  const float h =
      blend > 0.0f ? std::max(blend - std::abs(a - b), 0.0f) / blend : 0.0f;
  return std::min(a, b) - h * h * blend * 0.25f;
}

class PhSolidGraphGpu : public ::testing::Test {
protected:
  static bool _engineReady;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
  }

  PhShaderCross compiler{bundle()};
  TempProject project;

  // Of each of `asked`, what `answer` makes of it: HLSL that sets `given` from
  // `asked`, both a float4. The solid's box has sides of 4.
  std::vector<Float4> ask(const Drawing &drawing, std::vector<Float4> asked,
                          const std::string &answer) {
    const auto source = written(drawing);
    EXPECT_TRUE(source.issues.empty()) << text(source.issues);
    EXPECT_TRUE(source.program.textures.empty());
    EXPECT_TRUE(source.program.values.empty());
    // The pixel's shader as it is, with another main.
    std::string code = "#define PH_SOLID_DEPTH 1\n#define main phPixel\n" +
                       source.code +
                       "#undef main\n"
                       "RWStructuredBuffer<float4> probes : "
                       "register(u0, space1);\n"
                       "[numthreads(64, 1, 1)]\n"
                       "void main(uint3 id : SV_DispatchThreadID)\n{\n"
                       "uint count, stride;\n"
                       "probes.GetDimensions(count, stride);\n"
                       "if (id.x >= count) return;\n"
                       "const float4 asked = probes[id.x];\n"
                       "float4 given = 0;\n" +
                       answer + "\nprobes[id.x] = given;\n}\n";
    const std::string block = "register(b0, space3)";
    const size_t at = code.find(block);
    EXPECT_NE(at, std::string::npos);
    if (at == std::string::npos)
      return {};
    code.replace(at, block.size(), "register(b0, space2)");
#if defined(PH_PLATFORM_WINDOWS)
    const char *form = ".dxil";
#elif defined(PH_PLATFORM_MACOS)
    const char *form = ".msl";
#else
    const char *form = ".spv";
#endif
    static int count = 0;
    const std::string path =
        PhFilePath::toUtf8(project.path / std::format("probe{}.comp", ++count));
    const auto issues = compiler.compile(code, path + form,
                                         PhShaderGraphCompiler::Stage::Compute);
    EXPECT_TRUE(issues.empty()) << text(issues);
    if (!issues.empty())
      return {};

    PhGpuDevice &device =
        *PhEngine::instance().getSubsystem<PhGpuServer>().device();
    auto pipeline = device.newComputePipeline();
    PhGpuComputePipeline::Desc desc;
    desc.path = path + ".spv";
    desc.readWriteStorageBuffers = 1;
    desc.uniformBuffers = 1;
    EXPECT_TRUE(pipeline->create(desc));
    const auto bytes = static_cast<uint32_t>(asked.size() * sizeof(Float4));
    auto buffer = device.newBuffer();
    buffer->setType(PhGpuBufferType::Storage);
    buffer->setSize(bytes);
    EXPECT_TRUE(buffer->create());
    EXPECT_TRUE(buffer->update(
        PhByteArray(reinterpret_cast<const uint8_t *>(asked.data()), bytes)));

    // The block as PhShaderGraphCompiler.hpp has it.
    std::vector<Float4> uniform(18);
    uniform[4] = {2.0f, 2.0f, 2.0f, 0.0f};
    uniform[5] = {256.0f, 1e-4f, 1.0f, 0.0f};
    for (const size_t matrix : {6, 10, 14}) {
      uniform[matrix].x = uniform[matrix + 1].y = 1.0f;
      uniform[matrix + 2].z = uniform[matrix + 3].w = 1.0f;
    }
    auto commands = device.acquireCommandBuffer();
    PhGpuBuffer *const all[] = {buffer.get()};
    EXPECT_TRUE(commands->beginComputePass(all, true));
    commands->bindComputePipeline(*pipeline);
    commands->pushComputeUniformData(
        0, PhByteArray(reinterpret_cast<const uint8_t *>(uniform.data()),
                       uniform.size() * sizeof(Float4)));
    commands->dispatch((static_cast<uint32_t>(asked.size()) + 63) / 64);
    commands->endComputePass();
    EXPECT_TRUE(commands->submit(true));
    std::vector<uint8_t> read;
    EXPECT_TRUE(buffer->read(read));
    if (read.size() < bytes)
      return {};
    std::memcpy(asked.data(), read.data(), bytes);
    return asked;
  }

  static std::vector<Float4> places() {
    std::mt19937 random(11);
    std::uniform_real_distribution<float> metres(-1.5f, 1.5f);
    std::vector<Float4> all(1000);
    for (auto &place : all)
      place = {metres(random), metres(random), metres(random), 0.0f};
    return all;
  }
};

bool PhSolidGraphGpu::_engineReady = false;

constexpr float kRadius = 0.7f;
constexpr float kRounding = 0.1f;
const PhVector3f kSides(1.6f, 0.5f, 1.0f);

void ballAndBox(Drawing &drawing, Operation operation, float blend) {
  auto *ball = drawing.add<PhShaderSolidSphereNode>();
  ball->setRadius(kRadius);
  auto *cube = drawing.add<PhShaderSolidBoxNode>();
  cube->setSize(kSides);
  cube->setRounding(kRounding);
  auto *combine = drawing.add<PhShaderSolidCombineNode>();
  combine->setOperation(operation);
  combine->setBlend(blend);
  auto *output = drawing.add<PhShaderSolidOutputNode>();
  drawing.wire(ball, "distance", combine, "a");
  drawing.wire(cube, "distance", combine, "b");
  drawing.wire(combine, "distance", output, "distance");
  drawing.wire(combine, "amount", output, "metalness");
}

TEST_F(PhSolidGraphGpu, DistancesAreThoseOfTheShapes) {
  const auto asked = places();
  for (const auto operation :
       {Operation::Union, Operation::Subtract, Operation::Intersect})
    for (const float blend : {0.0f, 0.3f}) {
      Drawing drawing(kFamily);
      ballAndBox(drawing, operation, blend);
      const auto given =
          ask(drawing, asked,
              "const PhSolid solid = phSolidGraph(phSolidPoint(asked.xyz));\n"
              "given = float4(solid.distance, solid.metalness, 0, 0);");
      ASSERT_EQ(given.size(), asked.size());
      float worst = 0.0f;
      int sidesWrong = 0;
      for (size_t i = 0; i < asked.size(); ++i) {
        const PhVector3f p(asked[i].x, asked[i].y, asked[i].z);
        const float a = sphere(p, kRadius);
        const float b = box(p, kSides, kRounding);
        worst = std::max(worst,
                         std::abs(given[i].x - both(operation, a, b, blend)));
        // Whose it is, well away from where they meet.
        const float ofB = operation == Operation::Union       ? a - b
                          : operation == Operation::Intersect ? b - a
                                                              : -b - a;
        if (std::abs(ofB) > blend + 1e-3f)
          sidesWrong += given[i].y != (ofB > 0.0f ? 1.0f : 0.0f);
      }
      EXPECT_LT(worst, 1e-5f) << int(operation) << " " << blend;
      EXPECT_EQ(sidesWrong, 0) << int(operation) << " " << blend;
    }
}

// With one side wired there is that one; what is cut out of nothing is not.
TEST_F(PhSolidGraphGpu, AnUnwiredSideIsNotThere) {
  for (const bool second : {false, true})
    for (const auto operation :
         {Operation::Union, Operation::Subtract, Operation::Intersect}) {
      Drawing drawing(kFamily);
      auto *ball = drawing.add<PhShaderSolidSphereNode>();
      auto *combine = drawing.add<PhShaderSolidCombineNode>();
      combine->setOperation(operation);
      auto *output = drawing.add<PhShaderSolidOutputNode>();
      drawing.wire(ball, "distance", combine, second ? "b" : "a");
      drawing.wire(combine, "distance", output, "distance");
      const auto given =
          ask(drawing, {{1.5f, 0.0f, 0.0f, 0.0f}},
              "given.x = phSolidGraph(phSolidPoint(asked.xyz)).distance;");
      ASSERT_EQ(given.size(), 1u);
      if (second && operation == Operation::Subtract)
        EXPECT_GT(given[0].x, 1e5f);
      else
        EXPECT_NEAR(given[0].x, 1.0f, 1e-5f);
    }
}

// A ray straight down ends on the ball, or goes by it.
TEST_F(PhSolidGraphGpu, ARayEndsWhereTheShapeIs) {
  Drawing drawing(kFamily);
  auto *ball = drawing.add<PhShaderSolidSphereNode>();
  ball->setRadius(kRadius);
  drawing.wire(ball, "distance", drawing.add<PhShaderSolidOutputNode>(),
               "distance");
  const auto asked = places();
  const auto met = ask(drawing, asked,
                       "float at;\n"
                       "const bool hit = phSolidMeet(float3(asked.x, 2, "
                       "asked.z), float3(0, -1, 0), 0, 4, at);\n"
                       "given = float4(at, hit, 0, 0);");
  const auto normals = ask(
      drawing, asked, "given.xyz = phSolidNormal(normalize(asked.xyz) * 0.7);");
  ASSERT_EQ(met.size(), asked.size());
  ASSERT_EQ(normals.size(), asked.size());
  int hits = 0;
  for (size_t i = 0; i < asked.size(); ++i) {
    const float across = std::hypot(asked[i].x, asked[i].z);
    if (std::abs(across - kRadius) > 0.01f)
      ASSERT_EQ(met[i].y > 0.5f, across < kRadius) << across;
    if (across < kRadius - 0.01f) {
      ++hits;
      EXPECT_NEAR(met[i].x,
                  2.0f - std::sqrt(kRadius * kRadius - across * across), 2e-3f);
    }
    const PhVector3f out =
        PhVector3f(asked[i].x, asked[i].y, asked[i].z).normalized();
    EXPECT_GT(out.dot(PhVector3f(normals[i].x, normals[i].y, normals[i].z)),
              0.999f);
  }
  EXPECT_GT(hits, 50);
}

// What would go on for ever ends at the box, with a face there.
TEST_F(PhSolidGraphGpu, TheBoxClosesWhatReachesOutOfIt) {
  Drawing drawing(kFamily);
  auto *ball = drawing.add<PhShaderSolidSphereNode>();
  ball->setRadius(50.0f);
  drawing.wire(ball, "distance", drawing.add<PhShaderSolidOutputNode>(),
               "distance");
  const auto given =
      ask(drawing, {{0.0f, 3.0f, 0.0f, 0.0f}, {0.5f, 1.5f, 0.0f, 0.0f}},
          "given.x = phSolidDistance(asked.xyz);");
  ASSERT_EQ(given.size(), 2u);
  EXPECT_NEAR(given[0].x, 1.0f, 1e-5f);
  EXPECT_NEAR(given[1].x, -0.5f, 1e-5f);
}

} // namespace
