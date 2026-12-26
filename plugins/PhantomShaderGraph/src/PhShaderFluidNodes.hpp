#pragma once

#include <math/PhVector.hpp>
#include "PhShaderLayerNodes.hpp"
#include "PhShaderNode.hpp"

// A fluid that fills the layer, stirred by what moves in a picture. What it
// gives is no colours but how it moves at each place: x and y in layer heights
// a second, for Carry to take a picture along with.
class PhShaderFluidNode : public PhShaderNode {
public:
  PhShaderFluidNode();
  void write(PhShaderWriter &) const override {}
  int drawPicture(PhShaderWriter &out) const override;
  bool holdsData(PhShaderWriter &) const override { return true; }

  float strength() const { return _strength; }
  void setStrength(float v) { change(_strength, v, "strength"); }
  const PhVector2f &push() const { return _push; }
  void setPush(const PhVector2f &v) { change(_push, v, "push"); }
  float swirl() const { return _swirl; }
  void setSwirl(float v) { change(_swirl, v, "swirl"); }
  float halfLife() const { return _halfLife; }
  void setHalfLife(float v) { change(_halfLife, v, "halfLife"); }
  bool walls() const { return _walls; }
  void setWalls(bool v) { change(_walls, v, "walls"); }
  PhShaderResolution resolution() const { return _resolution; }
  void setResolution(PhShaderResolution v) {
    change(_resolution, v, "resolution");
  }

private:
  float _strength = 1.0f;
  PhVector2f _push{0.0f, 0.0f};
  float _swirl = 0.3f;
  float _halfLife = 2.0f;
  bool _walls = true;
  PhShaderResolution _resolution = PhShaderResolution::Quarter;
};

// A picture that goes along with a flow, as ink or smoke does.
class PhShaderCarryNode : public PhShaderNode {
public:
  PhShaderCarryNode();
  void write(PhShaderWriter &) const override {}
  int drawPicture(PhShaderWriter &out) const override;
  bool holdsData(PhShaderWriter &out) const override;

  float halfLife() const { return _halfLife; }
  void setHalfLife(float v) { change(_halfLife, v, "halfLife"); }
  float renew() const { return _renew; }
  void setRenew(float v) { change(_renew, v, "renew"); }

private:
  float _halfLife = 2.0f;
  float _renew = 0.25f;
};

// A picture of before that is pushed about by what moves in the one of now.
class PhShaderDatamoshNode : public PhShaderNode {
public:
  // How many pixels of the layer a block is wide and high.
  enum class Block { Small = 8, Medium = 16, Large = 32 };

  PhShaderDatamoshNode();
  void write(PhShaderWriter &) const override {}
  int drawPicture(PhShaderWriter &out) const override;
  bool holdsData(PhShaderWriter &out) const override;

  float amount() const { return _amount; }
  void setAmount(float v) { change(_amount, v, "amount"); }
  float strength() const { return _strength; }
  void setStrength(float v) { change(_strength, v, "strength"); }
  float renew() const { return _renew; }
  void setRenew(float v) { change(_renew, v, "renew"); }
  Block block() const { return _block; }
  void setBlock(Block v) { change(_block, v, "block"); }

private:
  float _amount = 1.0f;
  float _strength = 1.0f;
  float _renew = 4.0f;
  Block _block = Block::Medium;
};
