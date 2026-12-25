#include "PhShaderCodeNode.hpp"

#include <graph/PhGraphMeta.hpp>
#include <graph/PhGraphPort.hpp>
#include <reflection/PhReflection.hpp>
#include "PhShaderCode.hpp"
#include "PhShaderWriter.hpp"

#include <format>
#include <utility>
#include <vector>

namespace {

constexpr const char *kFirst = "float4 main(float2 uv, float3 color)\n"
                               "{\n"
                               "    return float4(color * uv.y, 1.0);\n"
                               "}\n";

struct Pin {
  std::string name;
  std::string type;
  bool output = false;
};

std::string pinType(const PhShaderCode::Argument &argument) {
  return argument.isPicture()    ? kPhShaderPicture
         : argument.width() == 1 ? "float"
                                 : argument.type;
}

// What is returned is `out`; the alpha of a colour is a pin of its own, as it
// is of every node that has one.
bool hasAlpha(const PhShaderCode &code) {
  if (code.returns != "float4")
    return false;
  for (const auto &argument : code.arguments)
    if (argument.output && argument.name == "alpha")
      return false;
  return true;
}

std::vector<Pin> pinsOf(const PhShaderCode &code) {
  std::vector<Pin> pins;
  for (const auto &argument : code.arguments)
    if (!argument.output && !argument.isTexture())
      pins.push_back({argument.name, pinType(argument), false});
  if (code.returns != "void")
    pins.push_back({"out", pinType({.type = code.returns}), true});
  if (hasAlpha(code))
    pins.push_back({"alpha", "float", true});
  for (const auto &argument : code.arguments)
    if (argument.output)
      pins.push_back({argument.name, pinType(argument), true});
  return pins;
}

// ⚠️ Numbers of any width go into one another, so a wire stays when a float
// becomes a float3; into a picture nothing goes that went into a number.
std::string keyOf(const std::string &name, const std::string &type,
                  bool output) {
  return std::format("{} {} {}", output ? "out" : "in",
                     type == kPhShaderPicture ? "picture" : "number", name);
}

} // namespace

PhShaderCodeNode::PhShaderCodeNode() : _code(kFirst) {
  setName("Shader Code");
  syncPins();
}

void PhShaderCodeNode::setCode(const std::string &code) {
  if (_code == code)
    return;
  _code = code;
  syncPins();
  _firstPins = false;
  notifyPropertyChanged("code");
}

void PhShaderCodeNode::syncPins() {
  const PhShaderCode code = PhShaderCode::read(_code);
  // Half written: what it will take is not known yet, and what is wired up is
  // not to be lost over it. ⚠️ But those of a new node are not this code's: a
  // graph saved with an error in it brings its own after this
  // (PhGraphArchive), and would have both.
  if (!code.error.empty() && !_firstPins)
    return;
  // All of them, to be put back in the order of the code.
  for (PhGraphPort *port : allPorts())
    if (port->drivesProperty().empty())
      _former[keyOf(port->name(), port->dataType(), port->isOutput())] =
          detachPort(port);
  if (!code.error.empty())
    return;
  for (const Pin &pin : pinsOf(code)) {
    if (auto former = _former.extract(keyOf(pin.name, pin.type, pin.output))) {
      former.mapped()->setDataType(pin.type);
      addPort(std::move(former.mapped()));
    } else if (pin.output) {
      addOutput(pin.name, pin.type);
    } else {
      addInput(pin.name, pin.type);
    }
  }
}

void PhShaderCodeNode::write(PhShaderWriter &out) const {
  const PhShaderCode code = PhShaderCode::read(_code);
  if (!code.error.empty()) {
    out.fail(code.error);
    return;
  }
  const std::string space = out.addCode(code);

  std::string given;
  for (size_t i = 0; i < code.arguments.size(); ++i) {
    const auto &argument = code.arguments[i];
    const std::string variable = out.local("arg_" + argument.name);
    std::string value = variable;
    if (argument.output) {
      out.line(std::format("{} {};", argument.type, variable));
    } else if (argument.isPicture()) {
      if (!out.hasPictures()) {
        out.fail(PhShaderCode::at(argument.line,
                                  std::format("Only a layer's graph has "
                                              "pictures. Texture {} is one "
                                              "that is set by that name",
                                              argument.name)));
        return;
      }
      out.line(std::format("Picture {};", variable));
      out.givePicture(argument.name, variable, code.usesLevels);
    } else if (argument.isTexture()) {
      const int slot = out.texture(argument.name, "");
      if (slot < 0)
        return;
      out.line(std::format("Texture {};", variable));
      out.line(std::format("{}.texels = phTexture{};", variable, slot));
      out.line(std::format("{}.samples = phSampler{};", variable, slot));
      out.line(std::format("{0}.slot = {1};", variable, slot));
    } else if (out.wired(argument.name)) {
      value = out.input(argument.name, argument.width());
      if (argument.type == "int")
        value = std::format("(int)round({})", value);
      else if (argument.type == "bool")
        value = std::format("({}) > 0.5", value);
    } else if (!argument.otherwise.empty()) {
      value = std::format("{}::phOtherwise{}()", space, i);
    } else if (argument.name == "uv" && argument.type == "float2") {
      value = out.uv();
    } else {
      value = std::format("({})0", argument.type);
    }
    given += (i > 0 ? ", " : "") + value;
  }

  const std::string call = std::format("{}::phMain({})", space, given);
  const auto give = [&out](const std::string &name, const std::string &type,
                           const std::string &value) {
    const PhShaderCode::Argument argument{.type = type};
    // The pins are of floats.
    out.set(name, argument.width(),
            type.starts_with("float") ? value
                                      : std::format("(float)({})", value));
  };
  if (code.returns == "void") {
    out.line(call + ";");
  } else {
    const std::string returned = out.local("returned");
    out.line(std::format("{} {} = {};", code.returns, returned, call));
    give("out", code.returns, returned);
    if (hasAlpha(code))
      give("alpha", "float", returned + ".a");
  }
  for (const auto &argument : code.arguments)
    if (argument.output)
      give(argument.name, argument.type, out.local("arg_" + argument.name));
}

PH_REGISTRATION {
  PhType<PhShaderCodeNode>("ShaderCodeNode")
      .module("ShaderGraph")
      .constructor<>()
      .base<PhShaderNode>()
      .typeMeta(PhMeta::Category, "Code")
      .typeMeta(PhMeta::Description,
                "HLSL of your own. The arguments of its main are the inputs, "
                "and what it returns, and every out argument, the outputs.")
      .property("code", &PhShaderCodeNode::code, &PhShaderCodeNode::setCode)
      .meta(PhMeta::Widget, "code")
      .meta(PhMeta::Description,
            "A main and whatever it calls. An argument is a float, float2, "
            "float3, float4, int, bool, a Texture or, in a layer's graph, a "
            "Picture; "
            "float amount = 0.5 is what it is with nothing wired in, and "
            "float2 uv is then where the pixel is. Of a Picture there are "
            "source.Sample(uv), its colour and alpha there, "
            "source.SampleLevel(uv, level), source.Load(pixel) and "
            "source.Size() in pixels. A Texture has no pin: Texture bricks is "
            "the one materials and layers set by the name bricks, with "
            "bricks.Sample(uv), SampleLevel(uv, level) and "
            "SampleGrad(uv, across, down) for its colour, bricks.Data(uv) and "
            "Data(uv, level) for numbers as they are, bricks.Size() and "
            "bricks.IsSet(). A loop without an end can hang the whole GPU.");
}
