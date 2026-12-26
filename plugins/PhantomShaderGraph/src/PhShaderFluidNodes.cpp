#include "PhShaderFluidNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include "PhShaderWriter.hpp"

#include <format>

namespace {

// The coarsest grid the pressure is worked out on, for the layer's own size:
// two cells in the height of a picture of 2160 lines
// (shader_graph_fluid.hlsli).
constexpr int kCoarsest = 1024;
// From how much coarser than the fluid on the grids read what is gathered for
// them, and not each of its cells.
constexpr int kGathered = 8;

// Of what a pass is read with, its texture.
std::string textureOf(const std::string &read) {
  return read.substr(0, read.find(','));
}

} // namespace

PhShaderFluidNode::PhShaderFluidNode() {
  setName("Fluid");
  addInput("picture", kPhShaderPicture);
  addInput("strength", "float");
  addInput("push", "float2");
  addInput("swirl", "float");
  addInput("halfLife", "float");
  addOutput("flow", kPhShaderPicture);
}

int PhShaderFluidNode::drawPicture(PhShaderWriter &out) const {
  out.usesTime();
  const int divisor = static_cast<int>(_resolution);
  const char *const walls = _walls ? "true" : "false";
  const int before = out.previousOwn();
  // Data is how it moves already.
  const bool moves = out.holdsData("picture");
  const int now = out.passOf("picture", /*mipmaps=*/!moves);
  const int earlier = moves ? now : out.previous("picture");

  const int stirred = out.draw({.divisor = divisor, .data = true}, [&] {
    if (moves)
      out.line(std::format("float4 stir = phGraphSample({}, at.uv);",
                           out.readPass(now)));
    else
      out.line(std::format("float4 stir = float4(phFluidMotion({}, {}, "
                           "at.uv), 1.0);",
                           out.readPass(now), out.readPass(earlier)));
    out.line(std::format("stir.z = {} * {};", moves ? "stir.a" : "stir.z",
                         out.input("strength", 1)));
    out.line(
        std::format("return phFluidStir({}, at.uv, stir.xyz, {}, {}, {}, {});",
                    out.readPass(before), out.input("push", 2),
                    out.input("swirl", 1), out.input("halfLife", 1), walls));
  });
  const int error = out.draw({.divisor = divisor, .data = true}, [&] {
    out.line(std::format("return phFluidError({}, at.uv, {});",
                         textureOf(out.readPass(stirred)), walls));
  });
  const int gathered =
      out.draw({.divisor = divisor * kGathered, .data = true}, [&] {
        out.line(std::format("return phFluidGather({}, at.uv);",
                             textureOf(out.readPass(error))));
      });

  int found = -1;
  for (int coarser = kCoarsest / divisor; coarser >= 1; coarser /= 2)
    found = out.draw({.divisor = divisor * coarser, .data = true}, [&] {
      const std::string wrong =
          textureOf(out.readPass(coarser >= kGathered ? gathered : error));
      if (found < 0)
        out.line(
            std::format("return phFluidBegin({}, at.uv, {});", wrong, walls));
      else
        out.line(std::format("return phFluidRelax({}, {}, at.uv, {});", wrong,
                             out.readPass(found), walls));
    });

  return out.draw({.divisor = divisor, .data = true}, [&] {
    const std::string from = textureOf(out.readPass(stirred));
    const std::string pressure = textureOf(out.readPass(found));
    out.line(std::format("return phFluidSettle({}, {}, at.uv, {});", from,
                         pressure, walls));
  });
}

PhShaderCarryNode::PhShaderCarryNode() {
  setName("Carry");
  addInput("picture", kPhShaderPicture);
  addInput("flow", kPhShaderPicture);
  addInput("halfLife", "float");
  addInput("renew", "float");
  addOutput("picture", kPhShaderPicture);
}

int PhShaderCarryNode::drawPicture(PhShaderWriter &out) const {
  out.usesTime();
  // A flow is none that is not there: not the layer's own picture.
  const bool flows = out.wired("flow");
  const int now = out.passOf("picture", /*mipmaps=*/false);
  const int flow = flows ? out.passOf("flow", /*mipmaps=*/false) : now;
  const int before = out.previousOwn();
  return out.draw({.data = holdsData(out)}, [&] {
    out.line(std::format("float4 now = phGraphSample({}, at.uv);",
                         out.readPass(now)));
    out.line(std::format("return phFluidCarry({}, now, {}, at.uv, {}, {}, {});",
                         out.readPass(before), out.readPass(flow),
                         flows ? "1.0" : "0.0", out.input("halfLife", 1),
                         out.input("renew", 1)));
  });
}

bool PhShaderCarryNode::holdsData(PhShaderWriter &out) const {
  return out.holdsData("picture");
}

PhShaderDatamoshNode::PhShaderDatamoshNode() {
  setName("Datamosh");
  addInput("picture", kPhShaderPicture);
  addInput("amount", "float");
  addInput("strength", "float");
  addInput("renew", "float");
  addOutput("picture", kPhShaderPicture);
}

int PhShaderDatamoshNode::drawPicture(PhShaderWriter &out) const {
  out.usesTime();
  const int before = out.previousOwn();
  const int now = out.passOf("picture", /*mipmaps=*/true);
  const int earlier = out.previous("picture");
  // A texel for each block.
  const int moved =
      out.draw({.divisor = static_cast<int>(_block), .data = true}, [&] {
        out.line(
            std::format("return float4(phFluidMotion({}, {}, at.uv), 1.0);",
                        out.readPass(now), out.readPass(earlier)));
      });
  return out.draw({.data = holdsData(out)}, [&] {
    out.line(std::format("float4 now = phGraphSample({}, at.uv);",
                         out.readPass(now)));
    out.line(std::format("return phFluidMosh({}, now, {}, at.uv, {}, {}, {}, "
                         "phGraphTime());",
                         textureOf(out.readPass(before)),
                         textureOf(out.readPass(moved)), out.input("amount", 1),
                         out.input("strength", 1), out.input("renew", 1)));
  });
}

bool PhShaderDatamoshNode::holdsData(PhShaderWriter &out) const {
  return out.holdsData("picture");
}

PH_REGISTRATION {
  using Mosh = PhShaderDatamoshNode;
  PhType<Mosh>("ShaderDatamoshNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "A video that lost its pictures and kept what moves in it: "
                "the last one stays and is pushed about in blocks. Set the "
                "amount to 0 for the picture as it is, and to 1 just before a "
                "cut: what comes after moves what was there. The layer's own "
                "picture when none is wired in. Its result is a picture, for "
                "Sample to read. What reads it is redrawn all the time.")
      .beginEnum<Mosh::Block>("ShaderDatamoshBlock")
      .value("Small", Mosh::Block::Small)
      .value("Medium", Mosh::Block::Medium)
      .value("Large", Mosh::Block::Large)
      .endEnum()
      .property("amount", &Mosh::amount, &Mosh::setAmount)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How many of the blocks are left as they were.")
      .property("strength", &Mosh::strength, &Mosh::setStrength)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How far they are pushed: 1 is as far as what is there moves.")
      .property("renew", &Mosh::renew, &Mosh::setRenew)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How long it takes for half of them to show the picture of now.")
      .property("block", &Mosh::block, &Mosh::setBlock)
      .meta(PhMeta::Description,
            "How large a block is: 8, 16 or 32 pixels of the layer.");
  PhType<PhShaderFluidNode>("ShaderFluidNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "A fluid that fills the layer, stirred by what moves in a "
                "picture: the layer's own when none is wired in. Wire its Flow "
                "into Carry, and a picture goes along with it. A Pass set to "
                "Data stirs it with its numbers, x and y in layer heights a "
                "second. What reads it is redrawn all the time.")
      .property("strength", &PhShaderFluidNode::strength,
                &PhShaderFluidNode::setStrength)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much of the picture's movement it takes on. Wire a mask in "
            "for only a part of it to stir.")
      .property("push", &PhShaderFluidNode::push, &PhShaderFluidNode::setPush)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "What it is pushed with besides, to the right and down: how much "
            "faster it gets each second, in layer heights a second. Wire a "
            "picture's brightness in for only that to rise or fall.")
      .property("swirl", &PhShaderFluidNode::swirl,
                &PhShaderFluidNode::setSwirl)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description, "How much it curls up in small eddies.")
      .property("halfLife", &PhShaderFluidNode::halfLife,
                &PhShaderFluidNode::setHalfLife)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How long it takes to move half as fast when left alone.")
      .property("walls", &PhShaderFluidNode::walls,
                &PhShaderFluidNode::setWalls)
      .meta(PhMeta::Description,
            "It stays in the layer, and turns back at its edges. Off, it flows "
            "in and out over them.")
      .property("resolution", &PhShaderFluidNode::resolution,
                &PhShaderFluidNode::setResolution)
      .meta(PhMeta::Description,
            "What it is worked out at, for the layer's own size. Finer has "
            "smaller eddies. The picture it carries is as sharp either way.");
  PhType<PhShaderCarryNode>("ShaderCarryNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhLayerShaderResource::kFamily)
      .typeMeta(PhMeta::Category, "Picture")
      .typeMeta(PhMeta::Description,
                "A picture that goes along with a flow, as ink or smoke does: "
                "the layer's own when none is wired in. Wire a Fluid into "
                "Flow; without one it stays where it is. Its result is a "
                "picture, for Sample to read. What reads it is redrawn all the "
                "time.")
      .property("halfLife", &PhShaderCarryNode::halfLife,
                &PhShaderCarryNode::setHalfLife)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How long it takes what is carried to fade by half.")
      .property("renew", &PhShaderCarryNode::renew,
                &PhShaderCarryNode::setRenew)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How soon the picture as it is now takes the place of what is "
            "carried, by half, where it is not see-through. A picture without "
            "see-through parts, such as a camera's, is pulled about for longer "
            "the higher this is.");
}
