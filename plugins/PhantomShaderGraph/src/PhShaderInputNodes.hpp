#pragma once

#include <core/PhColor.hpp>
#include <math/PhVector.hpp>
#include "PhShaderNode.hpp"

// Where a shader graph starts: its values, and what it knows of the pixel.

class PhShaderFloatNode : public PhShaderValueNode {
public:
  PhShaderFloatNode();
  void write(PhShaderWriter &out) const override;
  float value() const { return _value; }
  void setValue(float v) { change(_value, v, "value"); }
  float min() const { return _min; }
  void setMin(float v) { change(_min, v, "min"); }
  float max() const { return _max; }
  void setMax(float v) { change(_max, v, "max"); }

private:
  float _value = 0.0f;
  float _min = 0.0f;
  float _max = 0.0f;
};

// 1 or 0.
class PhShaderBoolNode : public PhShaderValueNode {
public:
  PhShaderBoolNode();
  void write(PhShaderWriter &out) const override;
  bool value() const { return _value; }
  void setValue(bool v) { change(_value, v, "value"); }

private:
  bool _value = false;
};

// One of a few, by their names: a number, from 0 on.
class PhShaderChoiceNode : public PhShaderValueNode {
public:
  PhShaderChoiceNode();
  void write(PhShaderWriter &out) const override;
  // A name a line.
  const std::string &choices() const { return _choices; }
  void setChoices(const std::string &v) { change(_choices, v, "choices"); }
  int value() const { return _value; }
  void setValue(int v) { change(_value, v, "value"); }
  // As PhMeta::OptionsMethod has them.
  std::string valueOptions() const;

private:
  std::string _choices = "First\nSecond";
  int _value = 0;
};

class PhShaderVector2Node : public PhShaderValueNode {
public:
  PhShaderVector2Node();
  void write(PhShaderWriter &out) const override;
  const PhVector2f &value() const { return _value; }
  void setValue(const PhVector2f &v) { change(_value, v, "value"); }

private:
  PhVector2f _value = PhVector2f::Zero();
};

class PhShaderVector3Node : public PhShaderValueNode {
public:
  PhShaderVector3Node();
  void write(PhShaderWriter &out) const override;
  const PhVector3f &value() const { return _value; }
  void setValue(const PhVector3f &v) { change(_value, v, "value"); }

private:
  PhVector3f _value = PhVector3f::Zero();
};

class PhShaderVector4Node : public PhShaderValueNode {
public:
  PhShaderVector4Node();
  void write(PhShaderWriter &out) const override;
  const PhVector4f &value() const { return _value; }
  void setValue(const PhVector4f &v) { change(_value, v, "value"); }

private:
  PhVector4f _value = PhVector4f::Zero();
};

class PhShaderColorNode : public PhShaderValueNode {
public:
  PhShaderColorNode();
  void write(PhShaderWriter &out) const override;
  const PhColor &value() const { return _value; }
  void setValue(const PhColor &v) { change(_value, v, "value"); }

private:
  PhColor _value = PhColor(0.8f, 0.8f, 0.8f, 1.0f);
};

class PhShaderTimeNode : public PhShaderNode {
public:
  PhShaderTimeNode();
  void write(PhShaderWriter &out) const override;
  float speed() const { return _speed; }
  void setSpeed(float v) { change(_speed, v, "speed"); }

private:
  float _speed = 1.0f;
};

class PhShaderUvNode : public PhShaderNode {
public:
  PhShaderUvNode();
  void write(PhShaderWriter &out) const override;
  const PhVector2f &tiling() const { return _tiling; }
  void setTiling(const PhVector2f &v) { change(_tiling, v, "tiling"); }
  const PhVector2f &offset() const { return _offset; }
  void setOffset(const PhVector2f &v) { change(_offset, v, "offset"); }
  // PhUvPlacement::uvSet.
  int uvSet() const { return _uvSet; }
  void setUvSet(int v) { change(_uvSet, v == 1 ? 1 : 0, "uvSet"); }

private:
  PhVector2f _tiling = PhVector2f(1.0f, 1.0f);
  PhVector2f _offset = PhVector2f::Zero();
  int _uvSet = 0;
};

class PhShaderGeometryNode : public PhShaderNode {
public:
  PhShaderGeometryNode();
  void write(PhShaderWriter &out) const override;
};

class PhShaderCameraNode : public PhShaderNode {
public:
  PhShaderCameraNode();
  void write(PhShaderWriter &out) const override;
};

class PhShaderPixelWidthNode : public PhShaderNode {
public:
  PhShaderPixelWidthNode();
  void write(PhShaderWriter &out) const override;
};
