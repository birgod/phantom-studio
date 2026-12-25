#pragma once

#include "PhShaderNode.hpp"

// Choosing. What is true is 1 and what is not 0, on wires of numbers; read as
// a condition, anything above a half is true.

class PhShaderCompareNode : public PhShaderNode {
public:
  enum class Comparison {
    Less,
    LessOrEqual,
    Greater,
    GreaterOrEqual,
    Equal,
    NotEqual,
  };
  PhShaderCompareNode();
  void write(PhShaderWriter &out) const override;
  Comparison comparison() const { return _comparison; }
  void setComparison(Comparison v) { change(_comparison, v, "comparison"); }
  float a() const { return _a; }
  void setA(float v) { change(_a, v, "a"); }
  float b() const { return _b; }
  void setB(float v) { change(_b, v, "b"); }
  float tolerance() const { return _tolerance; }
  void setTolerance(float v) { change(_tolerance, v, "tolerance"); }

private:
  Comparison _comparison = Comparison::Less;
  float _a = 0.0f;
  float _b = 0.5f;
  float _tolerance = 0.001f;
};

class PhShaderLogicNode : public PhShaderNode {
public:
  enum class Operation { And, Or, ExclusiveOr };

  PhShaderLogicNode();
  void write(PhShaderWriter &out) const override;
  Operation operation() const { return _operation; }
  void setOperation(Operation v) { change(_operation, v, "operation"); }
  bool a() const { return _a; }
  void setA(bool v) { change(_a, v, "a"); }
  bool b() const { return _b; }
  void setB(bool v) { change(_b, v, "b"); }

private:
  Operation _operation = Operation::And;
  bool _a = false;
  bool _b = false;
};

class PhShaderIfNode : public PhShaderNode {
public:
  PhShaderIfNode();
  void write(PhShaderWriter &out) const override;
  bool condition() const { return _condition; }
  void setCondition(bool v) { change(_condition, v, "condition"); }
  float whenTrue() const { return _whenTrue; }
  void setWhenTrue(float v) { change(_whenTrue, v, "whenTrue"); }
  float whenFalse() const { return _whenFalse; }
  void setWhenFalse(float v) { change(_whenFalse, v, "whenFalse"); }

private:
  bool _condition = false;
  float _whenTrue = 1.0f;
  float _whenFalse = 0.0f;
};

class PhShaderChooseNode : public PhShaderNode {
public:
  PhShaderChooseNode();
  void write(PhShaderWriter &out) const override;
  int index() const { return _index; }
  void setIndex(int v) { change(_index, v, "index"); }
  float first() const { return _first; }
  void setFirst(float v) { change(_first, v, "first"); }
  float second() const { return _second; }
  void setSecond(float v) { change(_second, v, "second"); }
  float third() const { return _third; }
  void setThird(float v) { change(_third, v, "third"); }
  float fourth() const { return _fourth; }
  void setFourth(float v) { change(_fourth, v, "fourth"); }

private:
  int _index = 0;
  float _first = 0.0f;
  float _second = 0.0f;
  float _third = 0.0f;
  float _fourth = 0.0f;
};
