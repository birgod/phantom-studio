#pragma once

#include "PhShaderNode.hpp"

// What a graph of particles reads of each, and what it says of them. The step
// they take is particle_step.hlsli's.

class PhShaderParticleNode : public PhShaderNode {
public:
  PhShaderParticleNode();
  void write(PhShaderWriter &out) const override;
};

// What it comes to: either node, or both. An input with nothing wired in leaves
// that of the particle as the settings have it.
class PhShaderParticleOutputNode : public PhShaderOutputNode {
public:
  using PhShaderOutputNode::PhShaderOutputNode;
  PhShaderGraphProgram::Shading shading() const override {
    return PhShaderGraphProgram::Shading::Particles;
  }
  // The function the step calls, and what has it do so.
  virtual const char *function() const = 0;
  virtual const char *define() const = 0;

protected:
  static void writeLook(PhShaderWriter &out);
};

class PhShaderParticleBirthNode : public PhShaderParticleOutputNode {
public:
  PhShaderParticleBirthNode();
  void write(PhShaderWriter &out) const override;
  const char *function() const override { return "phStepBirth"; }
  const char *define() const override { return "PH_STEP_BIRTH"; }
};

class PhShaderParticleStepNode : public PhShaderParticleOutputNode {
public:
  PhShaderParticleStepNode();
  void write(PhShaderWriter &out) const override;
  const char *function() const override { return "phStepMove"; }
  const char *define() const override { return "PH_STEP_MOVE"; }
};
