#pragma once

#include <graph/PhGraphNode.hpp>
#include <graph/PhShaderGraphCompiler.hpp>

#include <string>

class PhShaderWriter;

// The type of a pin that carries a picture: not numbers worked out for the
// pixel being drawn, but all of what was drawn before, to be read anywhere.
inline constexpr const char *kPhShaderPicture = "texture2d";

// A node of a shader graph: it is never run, it writes the shader's code for
// what it does. Its input pins are the properties of the same names -- what is
// wired in, else the property -- so a node says how it looks unwired once.
class PhShaderNode : public PhGraphNode {
public:
  using PhGraphNode::PhGraphNode;

  // Writes the code that sets its outputs (PhShaderWriter::set).
  virtual void write(PhShaderWriter &out) const = 0;

  // For one with a picture among its outputs: writes the shaders that draw it
  // (PhShaderWriter::draw) and gives the pass that holds it. The picture the
  // layer shows, unless it says otherwise.
  virtual int drawPicture(PhShaderWriter &out) const;
  // Whether that picture is four numbers as they are, not colours
  // (PhShaderGraphPass::data). Asked before it is drawn, too.
  virtual bool holdsData(PhShaderWriter & /*out*/) const { return false; }

  // Whether what it gives is another for each light (PhShaderWriter::inLight).
  virtual bool goesByLight() const { return false; }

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

// What the graph comes to. A graph has one, and its shader is what that reads:
// its code ends in a return.
class PhShaderOutputNode : public PhShaderNode {
public:
  virtual PhShaderGraphProgram::Shading shading() const = 0;

  // The input that says how far each vertex moves, in the world: a shader of
  // its own (PhShaderWriter::inOffset). Null: none does.
  virtual const char *offsetInput(const PhShaderWriter & /*out*/) const {
    return nullptr;
  }
  // The input that says what the surface gives back of a light, worked out for
  // each of them: it writes that itself (PhShaderWriter::sumOfLights).
  virtual const char *lightInput() const { return nullptr; }
  // What is cut to that length, in metres.
  virtual float maxOffset() const { return 0.0f; }
  // The input that says how much of the surface is there, for its shadow: a
  // shader of its own, too. Null: all of it is.
  virtual const char *cutoutInput(const PhShaderWriter & /*out*/) const {
    return nullptr;
  }
};

// One that is a value of the graph itself: a constant, or, given a name, a
// value each user of the graph sets for itself.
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
