#include "PhShaderWriter.hpp"

#include <core/PhColor.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphNode.hpp>
#include <graph/PhGraphPort.hpp>
#include <math/PhVector.hpp>
#include <reflection/PhVariant.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include "PhShaderNode.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace {

using Program = PhShaderGraphProgram;

std::string typeOf(int width) {
  return width == 1 ? "float" : std::format("float{}", width);
}

} // namespace

int phShaderWidth(const std::string &type) {
  if (type == "color")
    return 4;
  if (type.size() == 6 && type.starts_with("float") && type.back() >= '2' &&
      type.back() <= '4')
    return type.back() - '0';
  return 1;
}

std::string phShaderConvert(const std::string &expression, int from, int to) {
  if (from == to)
    return expression;
  if (from == 1)
    return std::format("({})({})", typeOf(to), expression);
  if (from > to)
    return std::format("({}).{}", expression,
                       std::string("xyzw").substr(0, to));
  std::string fill;
  for (int i = from; i < to; ++i)
    fill += i == 3 ? ", 1.0" : ", 0.0";
  return std::format("{}({}{})", typeOf(to), expression, fill);
}

std::string phShaderLiteral(const std::array<float, 4> &value, int width) {
  std::string numbers;
  for (int i = 0; i < width; ++i) {
    // Not a number is no number in HLSL either.
    const float number = std::isfinite(value[i]) ? value[i] : 0.0f;
    if (i > 0)
      numbers += ", ";
    // Nine digits give every float back; the exponent makes it one.
    numbers += std::format("{:.8e}", number);
  }
  return width == 1 ? std::format("({})", numbers)
                    : std::format("{}({})", typeOf(width), numbers);
}

PhShaderWriter::PhShaderWriter(const PhGraph &graph) : _graph(graph) {
  for (const PhGraphConnection *wire : graph.connections())
    if (wire->fromPort() && wire->toPort())
      _wires[wire->toPort()] = wire->fromPort();
}

void PhShaderWriter::failAt(const std::string &node,
                            const std::string &message) {
  _source.issues.push_back({node, message});
}

void PhShaderWriter::fail(const std::string &message) {
  failAt(_node ? _node->id() : std::string(), message);
}

const PhGraphPort *PhShaderWriter::sourceOf(const PhGraphPort &input) const {
  const auto found = _wires.find(&input);
  return found == _wires.end() ? nullptr : found->second;
}

bool PhShaderWriter::wired(const std::string &name) const {
  const PhGraphPort *port = _node->findInput(name);
  return port && sourceOf(*port);
}

PhShaderWriter::Value PhShaderWriter::read(const std::string &name) {
  if (const PhGraphPort *port = _node->findInput(name))
    if (const PhGraphPort *source = sourceOf(*port)) {
      // Written already (visit), unless it is no shader node or failed.
      const auto found = _outputs.find(source);
      return found != _outputs.end() ? found->second : Value{"0.0", 1};
    }

  // Its property.
  const PhVariant value = _node->getProperty(name);
  if (value.isNumeric())
    return {phShaderLiteral({value.toFloat()}, 1), 1};
  if (const auto color = value.getAs<PhColor>())
    return {phShaderLiteral({color->r, color->g, color->b, color->a}, 4), 4};
  if (const auto vector = value.getAs<PhVector2f>())
    return {phShaderLiteral({vector->x(), vector->y()}, 2), 2};
  if (const auto vector = value.getAs<PhVector3f>())
    return {phShaderLiteral({vector->x(), vector->y(), vector->z()}, 3), 3};
  return {"0.0", 1};
}

std::string PhShaderWriter::input(const std::string &name, int width) {
  const Value value = read(name);
  return phShaderConvert(value.expression, value.width, width);
}

std::string PhShaderWriter::uv() {
  return wired("uv") ? input("uv", 2) : "at.uv";
}

int PhShaderWriter::widest(std::initializer_list<const char *> names) {
  int width = 1;
  for (const char *name : names)
    width = std::max(width, read(name).width);
  return width;
}

std::string PhShaderWriter::local(const std::string &name) const {
  return std::format("n{}_{}", _index, name);
}

void PhShaderWriter::line(const std::string &code) {
  _body += "    " + code + "\n";
}

void PhShaderWriter::set(const std::string &output, int width,
                         const std::string &expression) {
  const PhGraphPort *port = _node->findOutput(output);
  if (!port)
    return;
  // A pin may be called what HLSL calls something else.
  const std::string variable = local("out_" + output);
  line(std::format("{} {} = {};", typeOf(width), variable, expression));
  _outputs[port] = {variable, width};
}

std::string PhShaderWriter::parameter(const std::string &name,
                                      const std::string &type,
                                      const std::string &description,
                                      std::array<float, 4> value) {
  auto &values = _source.program.values;
  auto found = std::ranges::find(values, name, &PhShaderGraphParameter::name);
  if (found != values.end() && found->type != type) {
    fail(std::format("\"{}\" is a {} in another node", name, found->type));
    return phShaderLiteral(value, phShaderWidth(type));
  }
  if (found == values.end()) {
    if (values.size() == Program::MaxValues) {
      fail(std::format("A graph has at most {} values", Program::MaxValues));
      return phShaderLiteral(value, phShaderWidth(type));
    }
    values.push_back({name, type, description, value});
    found = std::prev(values.end());
  }
  return phShaderConvert(std::format("phValues[{}]", found - values.begin()), 4,
                         phShaderWidth(type));
}

int PhShaderWriter::texture(const std::string &name,
                            const std::string &description) {
  if (name.empty()) {
    fail("The texture needs a name to be set by");
    return -1;
  }
  auto &textures = _source.program.textures;
  const auto found =
      std::ranges::find(textures, name, &PhShaderGraphParameter::name);
  if (found != textures.end())
    return static_cast<int>(found - textures.begin());
  const size_t most = Program::maxTextures(_source.program.shading);
  if (textures.size() == most) {
    fail(std::format("A graph has at most {} textures", most));
    return -1;
  }
  textures.push_back({name, "texture2d", description, {}});
  return static_cast<int>(textures.size() - 1);
}

std::string PhShaderWriter::picture(const std::string &uv) {
  usesPicture();
  return std::format("phGraphPicture(phPicture.Sample(phPictureSampler, {}))",
                     uv.empty()
                         ? "at.pictureUv"
                         : std::format("phGraphPictureUv(phPicture, {})", uv));
}

// One pasted from a graph of another kind reads what there is not here.
bool PhShaderWriter::belongs(const PhGraphNode &node) const {
  const PhTypeInfo *type = node.typeInfo();
  return type && PhGraph::takesNode(_graph.family(), *type);
}

// The nodes it reads first, then itself. False when it is in a loop.
bool PhShaderWriter::visit(const PhShaderNode &node) {
  if (const auto mark = _marks.find(&node); mark != _marks.end()) {
    if (mark->second == Mark::Written)
      return true;
    failAt(node.id(), "The wires go in a circle through this node");
    return false;
  }
  if (!belongs(node)) {
    failAt(node.id(), "Not a node of this kind of graph");
    return false;
  }
  _marks[&node] = Mark::Writing;
  for (const PhGraphPort *port : node.inputs()) {
    const PhGraphPort *source = sourceOf(*port);
    if (!source || !source->node())
      continue;
    const auto *before = dynamic_cast<const PhShaderNode *>(source->node());
    if (!before) {
      failAt(source->node()->id(), "Not a node a shader can be made of");
      return false;
    }
    if (!visit(*before))
      return false;
  }
  _marks[&node] = Mark::Written;

  _node = &node;
  ++_index;
  // What the compiler finds wrong it says by this name (PhShaderCross).
  _body += std::format("#line 1 \"node:{}\"\n", node.id());
  node.write(*this);
  _node = nullptr;
  return true;
}

const PhShaderOutputNode *PhShaderWriter::findOutput() {
  const PhShaderOutputNode *output = nullptr;
  for (const PhGraphNode *node : _graph.nodes()) {
    const auto *found = dynamic_cast<const PhShaderOutputNode *>(node);
    if (!found || !belongs(*found))
      continue;
    if (output) {
      failAt(found->id(), std::format("There is another {}: a graph has one",
                                      found->name()));
      return nullptr;
    }
    output = found;
  }
  if (!output)
    failAt("", _graph.family() == PhLayerShaderResource::kFamily
                   ? "Add a Layer Output node: it is what the layer shows"
                   : "Add a Surface node: it is what the material shows");
  return output;
}

PhShaderGraphCompiler::Source PhShaderWriter::run() {
  if (const PhShaderOutputNode *output = findOutput()) {
    _source.program.shading = output->shading();
    if (visit(*output) && _source.issues.empty())
      _source.code = assemble();
  }
  return std::move(_source);
}

// PhShaderGraphProgram says what is bound where.
std::string PhShaderWriter::assemble() const {
  const Program &program = _source.program;
  const bool layer = program.shading == Program::Shading::Layer;
  const size_t textures = program.textures.size();
  std::string code = "// Written by the Shader Graph plugin.\n";

  if (program.shading == Program::Shading::Pbr) {
    size_t slot = textures;
    for (const char *name : {"IRRADIANCE", "REFLECTION", "SHADOW", "COOKIE"}) {
      code += std::format("#define PH_{}_TEX_REG t{}\n", name, slot);
      code += std::format("#define PH_{}_SMP_REG s{}\n", name, slot);
      ++slot;
    }
    code += "#include \"pbr_surface.hlsli\"\n";
  }
  code += "cbuffer MaterialBlock : register(b0, space3)\n{\n";
  code += layer ? "    float4 phLayer;\n    float4 phTint;\n"
                  "    float4 phSource;\n"
                : "    float4 phCamera;\n    float4 phParams;\n";
  code += "    int4 phTextures;\n";
  if (!program.values.empty())
    code += std::format("    float4 phValues[{}];\n", program.values.size());
  code += "};\n";

  size_t slot = 0;
  const auto declare = [&](const std::string &texture,
                           const std::string &sampler) {
    code += std::format("Texture2D {0} : register(t{2}, space2);\n"
                        "SamplerState {1} : register(s{2}, space2);\n",
                        texture, sampler, slot++);
  };
  if (program.usesPicture)
    declare("phPicture", "phPictureSampler");
  for (size_t i = 0; i < textures; ++i)
    declare(std::format("phTexture{}", i), std::format("phSampler{}", i));

  code += layer ? "#include \"shader_graph_layer.hlsli\"\n"
                : "#include \"shader_graph_surface.hlsli\"\n";
  code += "float4 main(PhGraphInput input) : SV_Target\n{\n"
          "    PhGraphPoint at = phGraphPoint(input);\n";
  code += _body;
  code += "}\n";
  return code;
}
