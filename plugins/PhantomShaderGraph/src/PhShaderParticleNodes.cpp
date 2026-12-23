#include "PhShaderParticleNodes.hpp"

#include <graph/PhGraphMeta.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/graph/PhParticleGraphResource.hpp>
#include "PhShaderWriter.hpp"

#include <format>

namespace {

void writeVector(PhShaderWriter &out, const char *name) {
  if (out.wired(name))
    out.line(std::format("p.{0} = phGraphOr({1}, p.{0});", name,
                         out.input(name, 3)));
}

} // namespace

PhShaderParticleNode::PhShaderParticleNode() {
  setName("Particle");
  addOutput("position", "float3");
  addOutput("velocity", "float3");
  addOutput("age", "float");
  addOutput("seconds", "float");
  addOutput("lifetime", "float");
  addOutput("size", "float");
  addOutput("color", "float4");
  addOutput("alpha", "float");
  addOutput("random", "float4");
  addOutput("number", "float");
  addOutput("emitter", "float3");
}
void PhShaderParticleNode::write(PhShaderWriter &out) const {
  out.set("position", 3, "at.position");
  out.set("velocity", 3, "at.velocity");
  out.set("age", 1, "at.age");
  out.set("seconds", 1, "at.seconds");
  out.set("lifetime", 1, "at.lifetime");
  out.set("size", 1, "at.size");
  out.set("color", 4, "at.color");
  out.set("alpha", 1, "at.color.a");
  out.set("random", 4, "at.random");
  out.set("number", 1, "at.number");
  out.set("emitter", 3, "at.emitter");
}

void PhShaderParticleOutputNode::writeLook(PhShaderWriter &out) {
  if (out.wired("size"))
    out.line(std::format("p.size = max(phGraphOr({}, p.size), 0.0);",
                         out.input("size", 1)));
  if (out.wired("color"))
    out.line(std::format("p.color.rgb = phGraphOrColor({}, p.color.rgb);",
                         out.input("color", 3)));
  if (out.wired("opacity"))
    out.line(std::format("p.color.a = saturate(phGraphOr({}, p.color.a));",
                         out.input("opacity", 1)));
}

PhShaderParticleBirthNode::PhShaderParticleBirthNode() {
  setName("Particle Birth");
  addInput("position", "float3");
  addInput("velocity", "float3");
  addInput("lifetime", "float");
  addInput("size", "float");
  addInput("color", "float3");
  addInput("opacity", "float");
}
void PhShaderParticleBirthNode::write(PhShaderWriter &out) const {
  writeVector(out, "position");
  writeVector(out, "velocity");
  if (out.wired("lifetime"))
    out.line(std::format("p.life = phGraphOr({}, p.life);",
                         out.input("lifetime", 1)));
  writeLook(out);
}

PhShaderParticleStepNode::PhShaderParticleStepNode() {
  setName("Particle Step");
  addInput("force", "float3");
  addInput("velocity", "float3");
  addInput("position", "float3");
  addInput("size", "float");
  addInput("color", "float3");
  addInput("opacity", "float");
  addInput("ends", "float");
}
void PhShaderParticleStepNode::write(PhShaderWriter &out) const {
  writeVector(out, "force");
  writeVector(out, "velocity");
  writeVector(out, "position");
  writeLook(out);
  if (out.wired("ends"))
    out.line(std::format("p.ends = ({}) > 0.5;", out.input("ends", 1)));
}

PH_REGISTRATION {
  PhType<PhShaderParticleNode>("ShaderParticleNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::GraphFamily, PhParticleGraphResource::kFamily)
      .typeMeta(PhMeta::Category, "Input")
      .typeMeta(PhMeta::Description,
                "The particle, as its settings have made it: where it is and "
                "how it goes, in metres in the space it moves in (a layer's "
                "own units on a layer), its age from 0 to 1 and in seconds, "
                "its size and colour before the curves over life, four random "
                "numbers from 0 to 1 it keeps all its life, its number since "
                "the first ever born, and where the emitter is.");
  PhType<PhShaderParticleOutputNode>("ShaderParticleOutputNode")
      .module("ShaderGraph")
      .base<PhShaderOutputNode>()
      .typeMeta(PhMeta::GraphFamily, PhParticleGraphResource::kFamily)
      .typeMeta(PhMeta::Description,
                "What a graph says of a particle. What nothing is wired into "
                "is as the settings have it.");
  PhType<PhShaderParticleBirthNode>("ShaderParticleBirthNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderParticleOutputNode>()
      .typeMeta(PhMeta::Description,
                "What each particle begins as, once at its birth: where, how "
                "it sets off, how many seconds it lives, how large and in "
                "what colour. What nothing is wired into is as the settings "
                "have it. None lives longer than the settings' longest "
                "Lifetime: raise that for more.");
  PhType<PhShaderParticleStepNode>("ShaderParticleStepNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderParticleOutputNode>()
      .typeMeta(PhMeta::Description,
                "What becomes of each particle, 60 times a second of their "
                "time. Force is an acceleration (m/s²) on top of the "
                "settings'; Velocity and Position take the place of what they "
                "were, and it goes on from there; Size and Color stay as they "
                "are set, under the curves over life; and Ends above 0.5 ends "
                "it. What nothing is wired into is as it was.");
}
