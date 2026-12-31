#include <PhEngine.hpp>
#include <core/PhByteArray.hpp>
#include <gpu/PhGpuBuffer.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuComputePipeline.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <graph/PhGraphPort.hpp>
#include <math/PhQuaternion.hpp>
#include <resource/graph/PhGeometryGraphResource.hpp>
#include "PhShaderGraphTesting.hpp"
#include "PhShaderInputNodes.hpp"
#include "PhShaderMathNodes.hpp"
#include "PhShaderSolidNodes.hpp"
#include "PhShaderSolidShapeNodes.hpp"
#include "PhShaderSurfaceNode.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// A graph of a solid: what is written of it, and the distances it comes to on
// the GPU, held against the same sums done here.
namespace {

constexpr const char *kFamily = PhGeometryGraphResource::kFamily;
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
  const PhArchive file = PhArchive::parse(
      PhGeometryGraphResource::newFile("Solid"), PhArchive::Format::YAML);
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
    // Those that make a geometry are worked out, not compiled.
    if (name == "ShaderSolidOutputNode" || name.starts_with("Geometry"))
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
    // The pixel's shader as it is, with another main. On Metal the buffer comes
    // after what is left of the block, which SDL does not know: it is read
    // whatever the graph makes of it (phTextures.w is never set). Nor does SDL
    // tell the size of a buffer there, so how many there are is written in.
    // ⚠️ Bytes, not a structured buffer: SDL gives Direct3D 12 a view of
    // bytes, and through that a GPU may take every place for the first.
    std::string code =
        "#define PH_SOLID_DEPTH 1\n#define main phPixel\n" + source.code +
        "#undef main\n"
        "RWByteAddressBuffer probes : register(u0, space1);\n"
        "[numthreads(64, 1, 1)]\n"
        "void main(uint3 id : SV_DispatchThreadID)\n{\n"
        "if (id.x >= " +
        std::to_string(asked.size()) +
        " || phTextures.w != 0) return;\n"
        "const float4 asked = asfloat(probes.Load4(id.x * 16));\n"
        "float4 given = 0;\n" +
        answer + "\nprobes.Store4(id.x * 16, asuint(given));\n}\n";
    const std::string block = "#define PH_SOLID_TOLD space3";
    const size_t at = code.find(block);
    EXPECT_NE(at, std::string::npos);
    if (at == std::string::npos)
      return {};
    code.replace(at, block.size(), "#define PH_SOLID_TOLD space2");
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

// ── The other shapes, and what a position goes through ───────────────────────

PhVector3f placeOf(const Float4 &asked) { return {asked.x, asked.y, asked.z}; }

constexpr const char *kDistance =
    "given.x = phSolidGraph(phSolidPoint(asked.xyz)).distance;";

// How far a shape is by looking for the nearest of the places on it.
float nearest(const PhVector3f &p, const std::vector<PhVector3f> &surface) {
  float least = std::numeric_limits<float>::max();
  for (const PhVector3f &each : surface)
    least = std::min(least, (p - each).norm());
  return least;
}

using PhSolidShapesGpu = PhSolidGraphGpu;

TEST_F(PhSolidShapesGpu, AreAsFarAsTheyShouldBe) {
  const auto asked = places();
  const auto expect = [&](const char *name, const Drawing &drawing,
                          const std::function<float(const PhVector3f &)> &far) {
    const auto given = ask(drawing, asked, kDistance);
    ASSERT_EQ(given.size(), asked.size()) << name;
    float worst = 0.0f;
    for (size_t i = 0; i < asked.size(); ++i)
      worst = std::max(worst, std::abs(given[i].x - far(placeOf(asked[i]))));
    EXPECT_LT(worst, 2e-5f) << name;
  };
  const auto out = [](Drawing &drawing, PhShaderNode *shape) {
    drawing.wire(shape, "distance", drawing.add<PhShaderSolidOutputNode>(),
                 "distance");
  };
  {
    Drawing drawing(kFamily);
    auto *shape = drawing.add<PhShaderSolidCapsuleNode>();
    shape->setHeight(1.4f);
    shape->setRadius(0.3f);
    out(drawing, shape);
    // Two balls and the line between their middles.
    expect("capsule", drawing, [](const PhVector3f &p) {
      const PhVector3f on(0.0f, std::clamp(p.y(), -0.4f, 0.4f), 0.0f);
      return (p - on).norm() - 0.3f;
    });
  }
  {
    Drawing drawing(kFamily);
    auto *shape = drawing.add<PhShaderSolidCylinderNode>();
    shape->setHeight(1.2f);
    shape->setRadius(0.5f);
    out(drawing, shape);
    expect("cylinder", drawing, [](const PhVector3f &p) {
      const float side = std::hypot(p.x(), p.z()) - 0.5f;
      const float end = std::abs(p.y()) - 0.6f;
      return side > 0.0f && end > 0.0f ? std::hypot(side, end)
                                       : std::max(side, end);
    });
  }
  {
    Drawing drawing(kFamily);
    auto *shape = drawing.add<PhShaderSolidTorusNode>();
    shape->setRadius(0.8f);
    shape->setThickness(0.4f);
    out(drawing, shape);
    expect("torus", drawing, [](const PhVector3f &p) {
      const float across = std::hypot(p.x(), p.z());
      const PhVector3f ring(p.x() / across * 0.8f, 0.0f, p.z() / across * 0.8f);
      return (p - ring).norm() - 0.2f;
    });
  }
  {
    Drawing drawing(kFamily);
    auto *shape = drawing.add<PhShaderSolidPlaneNode>();
    shape->setUp({0.0f, 3.0f, 4.0f});
    shape->setHeight(0.25f);
    out(drawing, shape);
    expect("plane", drawing, [](const PhVector3f &p) {
      return p.y() * 0.6f + p.z() * 0.8f - 0.25f;
    });
  }
  {
    Drawing drawing(kFamily);
    auto *ball = drawing.add<PhShaderSolidSphereNode>();
    auto *grown = drawing.add<PhShaderSolidGrowNode>();
    grown->setAmount(0.2f);
    auto *shell = drawing.add<PhShaderSolidShellNode>();
    shell->setThickness(0.1f);
    drawing.wire(ball, "distance", grown, "distance");
    drawing.wire(grown, "distance", shell, "distance");
    out(drawing, shell);
    expect("hollow ball", drawing, [](const PhVector3f &p) {
      return std::abs(p.norm() - 0.7f) - 0.05f;
    });
  }
}

// A ray goes as far as the distance says. Where a shape's is only estimated it
// may be too short, but one too long goes past what is there.
TEST_F(PhSolidShapesGpu, AnEstimateIsNeverTooFar) {
  // Places on the gyroid, dense enough to tell by.
  constexpr float kCell = 0.9f, kThickness = 0.1f;
  const float k = 6.28318531f / kCell;
  const auto sheet = [&](const PhVector3f &p) {
    return std::sin(k * p.x()) * std::cos(k * p.y()) +
           std::sin(k * p.y()) * std::cos(k * p.z()) +
           std::sin(k * p.z()) * std::cos(k * p.x());
  };
  Drawing drawing(kFamily);
  auto *shape = drawing.add<PhShaderSolidGyroidNode>();
  shape->setSize(kCell);
  shape->setThickness(kThickness);
  drawing.wire(shape, "distance", drawing.add<PhShaderSolidOutputNode>(),
               "distance");
  std::vector<PhVector3f> surface;
  constexpr int kGrid = 48;
  const auto at = [](int i) { return -0.9f + 1.8f * float(i) / kGrid; };
  for (int x = 0; x < kGrid; ++x)
    for (int y = 0; y < kGrid; ++y)
      for (int z = 0; z < kGrid; ++z) {
        const PhVector3f from(at(x), at(y), at(z));
        const PhVector3f to(at(x), at(y), at(z + 1));
        const float a = sheet(from), b = sheet(to);
        if ((a < 0.0f) != (b < 0.0f))
          surface.push_back(from + (to - from) * (a / (a - b)));
      }
  ASSERT_GT(surface.size(), 1000u);
  std::vector<Float4> asked = places();
  asked.resize(300);
  for (Float4 &each : asked)
    each = {each.x * 0.3f, each.y * 0.3f, each.z * 0.3f, 0.0f};
  const auto given = ask(drawing, asked, kDistance);
  ASSERT_EQ(given.size(), asked.size());
  for (size_t i = 0; i < asked.size(); ++i)
    EXPECT_LE(given[i].x + kThickness * 0.5f,
              nearest(placeOf(asked[i]), surface) + 1e-3f);
}

// It is solid in the middle and nothing is far out, whichever its power.
TEST_F(PhSolidShapesGpu, AFractalIsWithinItsReach) {
  for (const float power : {3.0f, 8.0f, 16.0f}) {
    Drawing drawing(kFamily);
    auto *shape = drawing.add<PhShaderSolidFractalNode>();
    shape->setRadius(1.0f);
    shape->setPower(power);
    auto *output = drawing.add<PhShaderSolidOutputNode>();
    drawing.wire(shape, "distance", output, "distance");
    drawing.wire(shape, "amount", output, "metalness");
    const float reach = std::pow(2.0f, 1.0f / (power - 1.0f));
    const auto asked = places();
    const auto given =
        ask(drawing, asked,
            "const PhSolid solid = phSolidGraph(phSolidPoint(asked.xyz));\n"
            "given = float4(solid.distance, solid.metalness, 0, 0);");
    ASSERT_EQ(given.size(), asked.size());
    int inside = 0;
    for (size_t i = 0; i < asked.size(); ++i) {
      const float away = placeOf(asked[i]).norm();
      ASSERT_TRUE(std::isfinite(given[i].x)) << power;
      EXPECT_LT(given[i].x, away) << power << ": past the middle";
      if (away > reach)
        EXPECT_GT(given[i].x, 0.0f) << power;
      EXPECT_GE(given[i].y, 0.0f);
      EXPECT_LE(given[i].y, 1.0f);
      inside += given[i].x < 0.0f;
    }
    EXPECT_GT(inside, 20) << power;
  }
}

// A shape is where a node with the same transform has a mesh.
TEST_F(PhSolidShapesGpu, MovesAsANodeDoes) {
  const PhVector3f move(0.3f, -0.2f, 0.5f);
  const PhVector3f turn(20.0f, 50.0f, -35.0f);
  constexpr float kScale = 1.5f;
  Drawing drawing(kFamily);
  auto *moved = drawing.add<PhShaderSolidMoveNode>();
  moved->setMove(move);
  moved->setTurn(turn);
  moved->setScale(kScale);
  auto *output = drawing.add<PhShaderSolidOutputNode>();
  drawing.wire(drawing.add<PhShaderSolidSphereNode>(), "distance", output,
               "distance");
  drawing.wire(moved, "position", output, "baseColor");
  const auto asked = places();
  const auto given =
      ask(drawing, asked,
          "given.xyz = phSolidGraph(phSolidPoint(asked.xyz)).baseColor;");
  ASSERT_EQ(given.size(), asked.size());
  const auto rotation =
      PhQuaternion<float>::fromEulerYXZ(turn * (3.14159265f / 180.0f));
  for (size_t i = 0; i < asked.size(); ++i) {
    const Eigen::Vector3f back =
        rotation.toEigen() * (placeOf(given[i]) * kScale).toEigen() +
        move.toEigen();
    EXPECT_LT((back - placeOf(asked[i]).toEigen()).norm(), 1e-5f);
  }
}

TEST_F(PhSolidShapesGpu, RepeatAsOftenAsSaid) {
  for (const float count : {0.0f, 2.0f, 3.0f}) {
    Drawing drawing(kFamily);
    auto *repeat = drawing.add<PhShaderSolidRepeatNode>();
    repeat->setSpacing({0.5f, 0.0f, 0.0f});
    repeat->setCount({count, 0.0f, 0.0f});
    auto *ball = drawing.add<PhShaderSolidSphereNode>();
    ball->setRadius(0.1f);
    drawing.wire(repeat, "position", ball, "position");
    auto *output = drawing.add<PhShaderSolidOutputNode>();
    drawing.wire(ball, "distance", output, "distance");
    drawing.wire(repeat, "copy", output, "baseColor");
    const auto asked = places();
    const auto given =
        ask(drawing, asked,
            "const PhSolid solid = phSolidGraph(phSolidPoint(asked.xyz));\n"
            "given = float4(solid.distance, solid.baseColor);");
    ASSERT_EQ(given.size(), asked.size());
    const int copies = count > 0.0f ? int(count) : 41;
    for (size_t i = 0; i < asked.size(); ++i) {
      float least = 1e6f;
      for (int copy = 0; copy < copies; ++copy) {
        const PhVector3f middle((copy - (copies - 1) * 0.5f) * 0.5f, 0.0f,
                                0.0f);
        least = std::min(least, (placeOf(asked[i]) - middle).norm() - 0.1f);
      }
      EXPECT_NEAR(given[i].x, least, 1e-5f) << count;
      if (count > 0.0f) {
        EXPECT_GE(given[i].y, 0.0f);
        EXPECT_LE(given[i].y, count - 1.0f);
      }
      EXPECT_EQ(given[i].z, 0.0f) << "along an axis that is left alone";
    }
  }
}

// Each is only a turn at any one height or place along it, so a place stays as
// far from the axis; and at the middle there is none.
TEST_F(PhSolidShapesGpu, TwistBendAndMirrorPlaces) {
  const auto asked = places();
  const auto through = [&](auto setUp) {
    Drawing drawing(kFamily);
    auto *output = drawing.add<PhShaderSolidOutputNode>();
    drawing.wire(drawing.add<PhShaderSolidSphereNode>(), "distance", output,
                 "distance");
    drawing.wire(setUp(drawing), "position", output, "baseColor");
    return ask(drawing, asked,
               "given.xyz = phSolidGraph(phSolidPoint(asked.xyz)).baseColor;");
  };
  const auto twisted = through([](Drawing &drawing) {
    auto *node = drawing.add<PhShaderSolidTwistNode>();
    node->setAngle(90.0f);
    return node;
  });
  const auto bent = through([](Drawing &drawing) {
    auto *node = drawing.add<PhShaderSolidBendNode>();
    node->setAngle(30.0f);
    return node;
  });
  const auto mirrored = through([](Drawing &drawing) {
    auto *node = drawing.add<PhShaderSolidMirrorNode>();
    node->setZ(true);
    return node;
  });
  ASSERT_EQ(twisted.size(), asked.size());
  ASSERT_EQ(bent.size(), asked.size());
  ASSERT_EQ(mirrored.size(), asked.size());
  constexpr float kDegree = 3.14159265f / 180.0f;
  // Vulkan lets a GPU's sine and cosine each be 2^-11 off, and that moves a
  // place the more the farther it is from the axis.
  const auto allowed = [](float a, float b) {
    return 1e-5f + std::hypot(a, b) * std::sqrt(2.0f) / 2048.0f;
  };
  for (size_t i = 0; i < asked.size(); ++i) {
    const PhVector3f p = placeOf(asked[i]);
    const Eigen::Vector3f twist =
        Eigen::AngleAxisf(p.y() * 90.0f * kDegree, Eigen::Vector3f::UnitY()) *
        placeOf(twisted[i]).toEigen();
    EXPECT_LT((twist - p.toEigen()).norm(), allowed(p.x(), p.z()));
    const Eigen::Vector3f bend =
        Eigen::AngleAxisf(p.x() * 30.0f * kDegree, Eigen::Vector3f::UnitZ()) *
        placeOf(bent[i]).toEigen();
    EXPECT_LT((bend - p.toEigen()).norm(), allowed(p.x(), p.y()));
    EXPECT_EQ(mirrored[i].x, std::abs(p.x()));
    EXPECT_EQ(mirrored[i].y, p.y());
    EXPECT_EQ(mirrored[i].z, std::abs(p.z()));
  }
}

} // namespace
