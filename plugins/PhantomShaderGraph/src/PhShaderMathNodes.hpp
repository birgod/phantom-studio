#pragma once

#include "PhShaderNode.hpp"

// Arithmetic. A node of these works in as many numbers as the widest thing
// wired into it, a single number standing for all of them.

class PhShaderMathNode : public PhShaderNode {
public:
  enum class Operation {
    Add,
    Subtract,
    Multiply,
    Divide,
    Modulo,
    Power,
    Min,
    Max,
    Step,
    ArcTangent2,
  };
  PhShaderMathNode();
  void write(PhShaderWriter &out) const override;
  Operation operation() const { return _operation; }
  void setOperation(Operation v) { change(_operation, v, "operation"); }
  float a() const { return _a; }
  void setA(float v) { change(_a, v, "a"); }
  float b() const { return _b; }
  void setB(float v) { change(_b, v, "b"); }

private:
  Operation _operation = Operation::Multiply;
  float _a = 0.0f;
  float _b = 1.0f;
};

class PhShaderFunctionNode : public PhShaderNode {
public:
  enum class Function {
    OneMinus,
    Negate,
    Absolute,
    Saturate,
    Floor,
    Ceiling,
    Round,
    Fraction,
    Sign,
    SquareRoot,
    Sine,
    Cosine,
    Exponential,
    Logarithm,
    Tangent,
    ArcSine,
    ArcCosine,
    ArcTangent,
    Truncate,
    Reciprocal,
    ToRadians,
    ToDegrees,
  };
  PhShaderFunctionNode();
  void write(PhShaderWriter &out) const override;
  Function function() const { return _function; }
  void setFunction(Function v) { change(_function, v, "function"); }
  float in() const { return _in; }
  void setIn(float v) { change(_in, v, "in"); }

private:
  Function _function = Function::OneMinus;
  float _in = 0.0f;
};

class PhShaderMixNode : public PhShaderNode {
public:
  PhShaderMixNode();
  void write(PhShaderWriter &out) const override;
  float a() const { return _a; }
  void setA(float v) { change(_a, v, "a"); }
  float b() const { return _b; }
  void setB(float v) { change(_b, v, "b"); }
  float amount() const { return _amount; }
  void setAmount(float v) { change(_amount, v, "amount"); }

private:
  float _a = 0.0f;
  float _b = 1.0f;
  float _amount = 0.5f;
};

class PhShaderClampNode : public PhShaderNode {
public:
  PhShaderClampNode();
  void write(PhShaderWriter &out) const override;
  float in() const { return _in; }
  void setIn(float v) { change(_in, v, "in"); }
  float min() const { return _min; }
  void setMin(float v) { change(_min, v, "min"); }
  float max() const { return _max; }
  void setMax(float v) { change(_max, v, "max"); }

private:
  float _in = 0.0f;
  float _min = 0.0f;
  float _max = 1.0f;
};

class PhShaderSmoothstepNode : public PhShaderNode {
public:
  PhShaderSmoothstepNode();
  void write(PhShaderWriter &out) const override;
  float in() const { return _in; }
  void setIn(float v) { change(_in, v, "in"); }
  float from() const { return _from; }
  void setFrom(float v) { change(_from, v, "from"); }
  float to() const { return _to; }
  void setTo(float v) { change(_to, v, "to"); }

private:
  float _in = 0.0f;
  float _from = 0.0f;
  float _to = 1.0f;
};

class PhShaderRemapNode : public PhShaderNode {
public:
  PhShaderRemapNode();
  void write(PhShaderWriter &out) const override;
  float in() const { return _in; }
  void setIn(float v) { change(_in, v, "in"); }
  float inMin() const { return _inMin; }
  void setInMin(float v) { change(_inMin, v, "inMin"); }
  float inMax() const { return _inMax; }
  void setInMax(float v) { change(_inMax, v, "inMax"); }
  float outMin() const { return _outMin; }
  void setOutMin(float v) { change(_outMin, v, "outMin"); }
  float outMax() const { return _outMax; }
  void setOutMax(float v) { change(_outMax, v, "outMax"); }

private:
  float _in = 0.0f;
  float _inMin = 0.0f;
  float _inMax = 1.0f;
  float _outMin = 0.0f;
  float _outMax = 1.0f;
};
