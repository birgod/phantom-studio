#pragma once

#include <graph/PhGraphNode.hpp>

#include <string>

class PhShaderWriter;

// A node of a shader graph: it is never run, it writes the shader's code for
// what it does. Its input pins are the properties of the same names -- what is
// wired in, else the property -- so a node says how it looks unwired once.
class PhShaderNode : public PhGraphNode {
public:
  using PhGraphNode::PhGraphNode;

  // Writes the code that sets its outputs (PhShaderWriter::set).
  virtual void write(PhShaderWriter &out) const = 0;

protected:
  // The pins' types: as many numbers as it is wide, "floatN" for as many as
  // what is wired into the node.
  static constexpr const char *kAny = "floatN";

  template <typename T>
  void change(T &member, const T &value, const char *property) {
    if (member == value)
      return;
    member = value;
    notifyPropertyChanged(property);
  }
};

// One that is a value of the graph itself: a constant, or, given a name, a
// value each material sets for itself.
class PhShaderValueNode : public PhShaderNode {
public:
  const std::string &parameter() const { return _parameter; }
  void setParameter(const std::string &name) {
    change(_parameter, name, "parameter");
  }
  const std::string &description() const { return _description; }
  void setDescription(const std::string &text) {
    change(_description, text, "description");
  }

private:
  std::string _parameter;
  std::string _description;
};
