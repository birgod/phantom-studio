#include "PhShaderWriter.hpp"

#include <core/PhColor.hpp>
#include <graph/PhContainerNode.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphContainer.hpp>
#include <graph/PhGraphNode.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/graph/PhGraphInputNode.hpp>
#include <math/PhVector.hpp>
#include <reflection/PhVariant.hpp>
#include <resource/graph/PhGeometryGraphResource.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include <resource/graph/PhParticleGraphResource.hpp>
#include "PhShaderCode.hpp"
#include "PhShaderNode.hpp"
#include "PhShaderParticleNodes.hpp"
#include "PhShaderPreviewNode.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace {

constexpr const char *kTellsObject = "#define PH_GRAPH_OBJECT 1\n";
constexpr const char *kTellsSecondUv = "#define PH_GRAPH_SECOND_UV 1\n";

using Program = PhShaderGraphProgram;

std::string typeOf(int width) {
  return width == 1 ? "float" : std::format("float{}", width);
}

constexpr const char *kNoShaderNode = "Not a node a shader can be made of";

// What a group declares its input to be with nothing wired to it.
PhVariant fallbackOf(const PhGraphPort &input) {
  const auto *group = dynamic_cast<const PhContainerNode *>(input.node());
  const auto *slot = group ? group->slotForPort(input.id()) : nullptr;
  return slot ? group->slotFallback(*slot) : PhVariant();
}

// What lights a surface, its pictures from `slot` on.
std::string lightRegisters(size_t slot) {
  std::string code;
  for (const char *name :
       {"IRRADIANCE", "REFLECTION", "SHADOW", "COOKIE", "OCCLUSION"}) {
    code += std::format("#define PH_{}_TEX_REG t{}\n", name, slot);
    code += std::format("#define PH_{}_SMP_REG s{}\n", name, slot);
    ++slot;
  }
  code += std::format("#define PH_LIGHTS_REG t{}\n", slot);
  return code + "#include \"pbr_surface.hlsli\"\n";
}

// Reads all pictures of a shader that is lit, which it never comes to: on Metal
// the buffer of the lights is counted from those that are left of what is
// declared, which SDL does not know.
std::string declaredWithLights(size_t textures,
                               const PhShaderGraphReads &reads) {
  std::string code = "float4 phGraphDeclared()\n{\n"
                     "    float4 all = phReadLightMaps();\n";
  const auto read = [&](const std::string &texture,
                        const std::string &sampler) {
    code += std::format("    all += {}.SampleLevel({}, (float2)0.0, 0.0);\n",
                        texture, sampler);
  };
  for (size_t i = 0; i < textures; ++i)
    read(std::format("phTexture{}", i), std::format("phSampler{}", i));
  if (reads.depth)
    read("phSceneDepth", "phSceneDepthSampler");
  if (reads.color)
    read("phSceneColor", "phSceneColorSampler");
  if (reads.given)
    read("givenMap", "givenSmp");
  return code + "    return all;\n}\n";
}

// What takes the room of textures from a surface.
const char *whatReadsBehind(const PhShaderGraphReads &reads) {
  return reads.given ? "A surface light goes into and comes out of beside"
                     : "A graph that reads what is behind it";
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
  addWires(graph.rootContainer());
}

PhShaderWriter::~PhShaderWriter() = default;

void PhShaderWriter::show(const PhGraphPort &output) {
  _shown = std::make_unique<PhShaderPreviewNode>(
      output.dataType(), _graph.family() == PhLayerShaderResource::kFamily
                             ? Program::Shading::Layer
                             : Program::Shading::Unlit);
  _wires[_shown->findInput("value")] = &output;
}

void PhShaderWriter::addWires(const PhGraphContainer &container) {
  for (const PhGraphConnection *wire : container.connections())
    if (wire->fromPort() && wire->toPort())
      _wires[wire->toPort()] = wire->fromPort();
  for (const PhGraphNode *node : container.nodes())
    if (const auto *group = dynamic_cast<const PhContainerNode *>(node))
      addWires(group->container());
}

void PhShaderWriter::failAt(const std::string &node,
                            const std::string &message) {
  // Several shaders may come upon the same one.
  if (PhShaderGraphIssue issue{node, message};
      std::ranges::find(_source.issues, issue) == _source.issues.end())
    _source.issues.push_back(std::move(issue));
}

void PhShaderWriter::fail(const std::string &message) {
  failAt(_node ? _node->id() : std::string(), message);
}

PhShaderWriter::From PhShaderWriter::sourceOf(const PhGraphPort &input) const {
  From from;
  const auto through = [&](const PhGraphPort &edge) {
    // One of "floatN" takes as many as there are.
    if (const std::string &type = edge.dataType();
        type.starts_with("float") && type != "floatN")
      from.widths.push_back(phShaderWidth(type));
  };
  std::unordered_set<const PhGraphPort *> passed;
  for (const PhGraphPort *at = &input;;) {
    const auto found = _wires.find(at);
    if (found == _wires.end())
      return {};
    const PhGraphPort *port = found->second;
    const PhGraphNode *node = port->node();
    if (!node)
      return {};
    if (!passed.insert(port).second)
      return {.wrong = node,
              .why = "The wires go in a circle through this node"};
    if (const auto *shader = dynamic_cast<const PhShaderNode *>(node)) {
      from.port = port;
      from.node = shader;
      return from;
    }
    if (const auto *group = dynamic_cast<const PhContainerNode *>(node)) {
      // Into it, to what its Graph Output takes in.
      const auto *slot = group->slotForPort(port->id());
      const PhGraphPort *inside = slot ? group->proxyPort(*slot) : nullptr;
      if (!inside)
        return {.wrong = node, .why = "Nothing in it gives what is read of it"};
      through(*inside);
      at = inside;
      continue;
    }
    // Out of the group it is in, to what that takes in.
    const auto *group =
        dynamic_cast<const PhGraphInputNode *>(node) ? node->parent() : nullptr;
    const auto *slot = group ? group->slotForPort(port->id()) : nullptr;
    const PhGraphPort *outside =
        slot ? group->findPort(slot->externalPortId) : nullptr;
    if (!outside && _shown && dynamic_cast<const PhGraphInputNode *>(node)) {
      // A part looked at by itself: what it declares.
      if (!port->value().isValid())
        return {};
      from.port = port;
      return from;
    }
    if (!outside)
      return {.wrong = node,
              .why = dynamic_cast<const PhGraphInputNode *>(node)
                         ? "A Graph Input gives what is wired into the group "
                           "it is in, and this one is in none"
                         : kNoShaderNode};
    through(*outside);
    if (!_wires.contains(outside)) {
      // What it was set to, or is declared to be; with neither, what reads it
      // has its own.
      if (!outside->value().isValid() && !group->slotFallback(*slot).isValid())
        return {};
      from.port = outside;
      return from;
    }
    at = outside;
  }
}

PhShaderWriter::From PhShaderWriter::sourceOf(const PhShaderNode &node,
                                              const std::string &input) const {
  const PhGraphPort *port = node.findInput(input);
  return port ? sourceOf(*port) : From{};
}

bool PhShaderWriter::wired(const std::string &name) const {
  return sourceOf(*_node, name).port;
}

PhShaderWriter::Value PhShaderWriter::read(const std::string &name) {
  if (const From from = sourceOf(*_node, name); from.port) {
    Value value{"0.0", 1};
    if (!from.node)
      value = constant(from.port->value().isValid() ? from.port->value()
                                                    : fallbackOf(*from.port));
    // Written already (visit), unless it failed.
    else if (const auto found = _shader->outputs.find(from.port);
             found != _shader->outputs.end())
      value = found->second;
    for (auto width = from.widths.rbegin(); width != from.widths.rend();
         ++width)
      value = {phShaderConvert(value.expression, value.width, *width), *width};
    return value;
  }
  // Its property.
  return constant(_node->getProperty(name));
}

PhShaderWriter::Value PhShaderWriter::constant(const PhVariant &value) {
  if (const auto list = value.getAs<std::vector<PhVariant>>()) {
    std::array<float, 4> numbers{};
    const int width = std::clamp(static_cast<int>(list->size()), 1, 4);
    for (size_t i = 0; i < std::min(list->size(), numbers.size()); ++i)
      numbers[i] = (*list)[i].isNumeric() ? (*list)[i].toFloat() : 0.0f;
    return {phShaderLiteral(numbers, width), width};
  }
  if (value.isNumeric())
    return {phShaderLiteral({value.toFloat()}, 1), 1};
  if (value.isBool())
    return {value.toBool() ? "1.0" : "0.0", 1};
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
  return std::format("n{}_{}", _shader->index, name);
}

void PhShaderWriter::line(const std::string &code) {
  _shader->body += "    " + code + "\n";
}

void PhShaderWriter::set(const std::string &output, int width,
                         const std::string &expression) {
  const PhGraphPort *port = _node->findOutput(output);
  if (!port)
    return;
  // A pin may be called what HLSL calls something else.
  const std::string variable = local("out_" + output);
  line(std::format("{} {} = {};", typeOf(width), variable, expression));
  _shader->outputs[port] = {variable, width};
}

std::string PhShaderWriter::parameter(const PhShaderGraphParameter &asked) {
  const int width = phShaderWidth(asked.type);
  auto &values = _source.program.values;
  auto found =
      std::ranges::find(values, asked.name, &PhShaderGraphParameter::name);
  if (found != values.end() && found->type != asked.type) {
    fail(
        std::format("\"{}\" is a {} in another node", asked.name, found->type));
    return phShaderLiteral(asked.value, width);
  }
  if (found == values.end()) {
    if (values.size() == Program::MaxValues) {
      fail(std::format("A graph has at most {} values", Program::MaxValues));
      return phShaderLiteral(asked.value, width);
    }
    values.push_back(asked);
    found = std::prev(values.end());
  }
  if (found->min == found->max) {
    found->min = asked.min;
    found->max = asked.max;
  }
  if (found->choices.empty())
    found->choices = asked.choices;
  return phShaderConvert(std::format("phValues[{}]", found - values.begin()), 4,
                         width);
}

void PhShaderWriter::usesTime() {
  _source.program.usesTime = true;
  if (inOffset())
    _source.program.offset.usesTime = true;
  if (_shader == &_cutout)
    _source.program.cutout.usesTime = true;
}

void PhShaderWriter::usesView() { _source.program.tellsView = true; }

void PhShaderWriter::usesObject() { _source.program.tellsObject = true; }

std::string PhShaderWriter::secondUv() {
  const Program::Shading shading = _source.program.shading;
  if (shading == Program::Shading::Layer ||
      shading == Program::Shading::Particles ||
      shading == Program::Shading::Solid)
    return "at.uv";
  _source.program.tellsSecondUv = true;
  return "at.secondUv";
}

bool PhShaderWriter::usesSide() {
  if (inOffset()) {
    failInOffset("the side that is seen");
    return false;
  }
  usesObject();
  if (_shader == &_cutout)
    _cutoutAsksMore = true;
  return true;
}

bool PhShaderWriter::usesBehind(bool PhShaderGraphReads::*what) {
  usesView();
  if (_shader->reads.*what)
    return true;
  const bool hadRoom = hasRoom();
  _shader->reads.*what = true;
  if (!hadRoom) {
    fail(std::format("{} has at most {} textures",
                     whatReadsBehind(_shader->reads),
                     Program::maxTextures(_source.program.shading) -
                         _shader->reads.behind()));
    return false;
  }
  return true;
}

void PhShaderWriter::usesDepth() { usesBehind(&PhShaderGraphReads::depth); }

void PhShaderWriter::usesColor() { usesBehind(&PhShaderGraphReads::color); }

void PhShaderWriter::usesThrough() {
  usesDepth();
  usesColor();
  _source.program.transmits = true;
}

void PhShaderWriter::usesScattering() {
  usesBehind(&PhShaderGraphReads::given);
  _source.program.scatters = true;
}

bool PhShaderWriter::usesLight(const std::string &what) {
  if (inOffset()) {
    failInOffset(what);
    return false;
  }
  if (!Program::isLit(_source.program.shading)) {
    fail(std::format("This node needs {}: set the Surface's shading to Pbr or "
                     "Custom",
                     what));
    return false;
  }
  if (_shader == &_cutout)
    _cutoutAsksMore = true;
  return true;
}

bool PhShaderWriter::inOffset() const { return _shader == &_offset; }

bool PhShaderWriter::hasPixels() const {
  return !inOffset() &&
         _source.program.shading != Program::Shading::Particles &&
         _source.program.shading != Program::Shading::Solid;
}

void PhShaderWriter::failInOffset(const std::string &what) {
  fail(std::format("Not into the offset: this node needs {}, and a vertex "
                   "moves the same for all who see it",
                   what));
}

std::string PhShaderWriter::texel(int slot, const std::string &uv,
                                  const Level &from) const {
  if (!from.level.empty() || !hasPixels())
    return std::format("phTexture{0}.SampleLevel(phSampler{0}, {1}, {2})", slot,
                       uv, from.level.empty() ? "0.0" : from.level);
  if (!from.bias.empty())
    return std::format("phTexture{0}.SampleBias(phSampler{0}, {1}, {2})", slot,
                       uv, from.bias);
  return std::format("phTexture{0}.Sample(phSampler{0}, {1})", slot, uv);
}

std::string PhShaderWriter::names(int slot) {
  return std::format("phTexture{0}, phSampler{0}", slot);
}

int PhShaderWriter::texture(const std::string &name,
                            const std::string &description) {
  return slotOf(kPhShaderPicture, name, description);
}
int PhShaderWriter::lut(const std::string &name,
                        const std::string &description) {
  return slotOf(PhShaderGraphParameter::kLut, name, description);
}

int PhShaderWriter::slotOf(std::string_view type, const std::string &name,
                           const std::string &description) {
  if (name.empty()) {
    fail(type == PhShaderGraphParameter::kLut
             ? "The lookup table needs a name to be set by"
             : "The texture needs a name to be set by");
    return -1;
  }
  auto &textures = _source.program.textures;
  const size_t texture =
      std::ranges::find(textures, name, &PhShaderGraphParameter::name) -
      textures.begin();
  if (texture < textures.size() && textures[texture].type != type) {
    fail(std::format("\"{}\" is a texture in one node and a lookup table in "
                     "another: give one of them another name",
                     name));
    return -1;
  }
  auto &read = _shader->reads.textures;
  const auto found = std::ranges::find(read, texture);
  if (found != read.end())
    return static_cast<int>(found - read.begin());
  if (!hasRoom()) {
    const size_t most = Program::maxTextures(_source.program.shading);
    fail(_source.program.shading == Program::Shading::Layer
             ? std::format("At most {} textures can be read at once: a Pass "
                           "node takes some of them together",
                           most)
         : _shader->reads.behind() > 0
             ? std::format("{} has at most {} textures",
                           whatReadsBehind(_shader->reads),
                           most - _shader->reads.behind())
             : std::format("A graph has at most {} textures", most));
    return -1;
  }
  if (texture == textures.size())
    textures.push_back({name, std::string(type), description, {}});
  read.push_back(texture);
  return static_cast<int>(read.size() - 1);
}

bool PhShaderWriter::hasRoom() const {
  const PhShaderGraphReads &reads = _shader->reads;
  return reads.count() - (reads.picture ? 1 : 0) <
         Program::maxTextures(_source.program.shading);
}

void PhShaderWriter::failRoom() {
  fail(std::format("At most {} pictures and textures can be read at once: a "
                   "Pass node takes some of them together",
                   Program::maxTextures(_source.program.shading)));
}

void PhShaderWriter::usesPicture() {
  _shader->reads.picture = true;
  _source.program.usesPicture = true;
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

bool PhShaderWriter::canWrite(const PhShaderNode &node) {
  if (_open.contains(&node)) {
    failAt(node.id(), "The wires go in a circle through this node");
    return false;
  }
  if (!belongs(node)) {
    failAt(node.id(), "Not a node of this kind of graph");
    return false;
  }
  return true;
}

// What `node` reads in the shader being written. A picture is no part of it:
// the node asks for that as it needs it (pictureOn).
bool PhShaderWriter::visitInputs(const PhShaderNode &node) {
  for (const PhGraphPort *port : node.inputs()) {
    if (port->dataType() == kPhShaderPicture)
      continue;
    if (const auto *output = dynamic_cast<const PhShaderOutputNode *>(&node)) {
      // Written already, as a function of its own.
      if (_offsetInput && port->name() == _offsetInput)
        continue;
      // And this as the output is.
      if (const char *each = output->lightInput(); each && port->name() == each)
        continue;
    }
    const From from = sourceOf(*port);
    if (from.wrong) {
      failAt(from.wrong->id(), from.why);
      return false;
    }
    if (from.node && !visit(*from.node))
      return false;
  }
  return true;
}

void PhShaderWriter::begin(const PhShaderNode &node) {
  ++_shader->index;
  // What the compiler finds wrong it says by this name (PhShaderCross).
  _shader->body += std::format("#line 1 \"node:{}\"\n", node.id());
}

// The nodes it reads first, then itself. False when it is in a loop.
bool PhShaderWriter::visit(const PhShaderNode &node) {
  if (_shader->written.contains(&node))
    return true;
  if (!canWrite(node))
    return false;
  _open.insert(&node);
  const bool read = visitInputs(node);
  if (read) {
    const PhShaderNode *const around = std::exchange(_node, &node);
    begin(node);
    node.write(*this);
    _node = around;
    _shader->written.insert(&node);
  }
  _open.erase(&node);
  return read;
}

bool PhShaderWriter::goesByLight(
    const PhShaderNode &node,
    std::unordered_set<const PhShaderNode *> &asked) const {
  if (node.goesByLight())
    return true;
  // One in a circle is said to be where it is written.
  if (!asked.insert(&node).second)
    return false;
  return std::ranges::any_of(node.inputs(), [&](const PhGraphPort *port) {
    const From from = sourceOf(*port);
    return from.node && goesByLight(*from.node, asked);
  });
}

// All that `node` reads, and itself, but what goes by the light.
void PhShaderWriter::writeBefore(
    const PhShaderNode &node, std::unordered_set<const PhShaderNode *> &done) {
  if (!done.insert(&node).second)
    return;
  std::unordered_set<const PhShaderNode *> asked;
  if (!goesByLight(node, asked)) {
    visit(node);
    return;
  }
  for (const PhGraphPort *port : node.inputs())
    if (const From from = sourceOf(*port); from.node)
      writeBefore(*from.node, done);
}

std::string PhShaderWriter::sumOfLights(const std::string &name,
                                        const std::string &normal,
                                        const std::string &otherwise) {
  const std::string sum = local("lights");
  const From from = sourceOf(*_node, name);
  if (from.wrong)
    failAt(from.wrong->id(), from.why);
  // What is the same for all of them once, and not for each.
  if (std::unordered_set<const PhShaderNode *> done; from.node)
    writeBefore(*from.node, done);
  begin(*_node);
  line(std::format("const float3 phShaded = {};", normal));
  line("const float3 phFacetHere = phFacet(at.drawn);");
  line("const float phLampHere = "
       "phLampOcclusion(phAmbientOcclusion(at.drawn));");
  line(std::format("float3 {} = 0.0;", sum));
  line("[loop] for (int phIndex = 0; phIndex < lightCount.x; ++phIndex)");
  line("{");
  line("const PhGraphLight phLight = phGraphLightOf(phIndex, at, phShaded, "
       "phFacetHere, phLampHere);");
  // The variables of what is written for each are not there after it.
  const auto written = _shader->written;
  const auto outputs = _shader->outputs;
  _inLight = true;
  const bool there = !from.node || visit(*from.node);
  begin(*_node);
  if (there)
    line(std::format("{} += {};", sum, from.port ? input(name, 3) : otherwise));
  _inLight = false;
  _shader->written = written;
  _shader->outputs = outputs;
  line("}");
  return sum;
}

// The pass that holds the picture on an input, or kLayerPicture.
int PhShaderWriter::pictureOn(const std::string &name) {
  const From from = sourceOf(*_node, name);
  if (from.wrong)
    failAt(from.wrong->id(), from.why);
  const PhShaderNode *const node = from.node;
  if (!node)
    return kLayerPicture;
  if (const auto found = _pictures.find(node); found != _pictures.end())
    return found->second;
  if (!canWrite(*node))
    return kLayerPicture;
  _open.insert(node);
  const PhShaderNode *const around = std::exchange(_node, node);
  const int pass = node->drawPicture(*this);
  _node = around;
  _open.erase(node);
  _pictures[node] = pass;
  return pass;
}

std::string PhShaderWriter::sample(const std::string &name,
                                   const std::string &uv) {
  const int pass = pictureOn(name);
  if (pass == kLayerPicture)
    return picture(uv);
  const std::string read = readPass(pass);
  return std::format("{}(phGraphSample({}, {}))",
                     holdsData(name) ? "" : "phGraphTake", read,
                     uv.empty() ? "at.uv" : uv);
}

// Of the nodes, not of a pass: that of an earlier frame is not written yet when
// it is asked about.
bool PhShaderWriter::holdsData(const std::string &name) {
  const PhShaderNode *const node = sourceOf(*_node, name).node;
  // One come to again says what the others in the loop do.
  if (!node || !_asked.insert(node).second)
    return false;
  const PhShaderNode *const around = std::exchange(_node, node);
  const bool data = node->holdsData(*this);
  _node = around;
  _asked.erase(node);
  return data;
}

int PhShaderWriter::previous(const std::string &name) {
  const PhGraphPort *const source = sourceOf(*_node, name).port;
  auto found = std::ranges::find(_kept, source, &Kept::source);
  if (found == _kept.end()) {
    _kept.push_back({.node = _node, .input = name, .source = source});
    found = std::prev(_kept.end());
  }
  return kPrevious - static_cast<int>(found - _kept.begin());
}

int PhShaderWriter::previousOwn() {
  const PhGraphPort *own = nullptr;
  for (const PhGraphPort *port : _node->outputs())
    if (!own && port->dataType() == kPhShaderPicture)
      own = port;
  auto found = std::ranges::find(_kept, own, &Kept::source);
  if (found == _kept.end()) {
    _kept.push_back({.node = _node, .source = own});
    found = std::prev(_kept.end());
  }
  return kPrevious - static_cast<int>(found - _kept.begin());
}

int PhShaderWriter::history(const std::string &name, const Reach &reach) {
  const auto kept = static_cast<size_t>(kPrevious - previous(name));
  auto found = std::ranges::find_if(_remembered, [&](const Remembered &had) {
    return had.kept == kept && had.divisor == reach.divisor;
  });
  if (found == _remembered.end()) {
    if (_remembered.size() == Program::MaxHistories) {
      fail(std::format("A graph keeps the frames of at most {} pictures",
                       Program::MaxHistories));
      return 0;
    }
    _remembered.push_back({.kept = kept, .divisor = reach.divisor});
    found = std::prev(_remembered.end());
  }
  found->seconds = std::max(found->seconds, reach.seconds);
  found->rate = std::max(found->rate, reach.rate);
  return static_cast<int>(found - _remembered.begin());
}

std::string PhShaderWriter::readHistory(int history) {
  auto &read = _shader->reads.histories;
  const auto index = static_cast<size_t>(history);
  auto found = std::ranges::find(read, index);
  if (found == read.end()) {
    if (!hasRoom() || read.size() == Program::MaxHistoriesRead) {
      failRoom();
      return "phHistory0, phHistorySampler0, 0";
    }
    read.push_back(index);
    found = std::prev(read.end());
  }
  return std::format("phHistory{0}, phHistorySampler{0}, {0}",
                     found - read.begin());
}

// The pass that draws a picture that is read a frame later.
int PhShaderWriter::writeKept(size_t index) {
  // ⚠️ By its place each time: writing it may add others.
  if (_kept[index].pass >= 0)
    return _kept[index].pass;
  const PhShaderNode *const around = std::exchange(_node, _kept[index].node);
  int pass = kLayerPicture;
  if (_kept[index].input.empty()) {
    // It asked while it was being drawn.
    if (const auto own = _pictures.find(_node); own != _pictures.end())
      pass = own->second;
    if (pass >= 0)
      _kept[index].pass = pass;
  } else if (_kept[index].open) {
    fail("Nothing is drawn between this node and itself: put a Pass there");
  } else {
    _kept[index].open = true;
    pass = passOf(_kept[index].input, /*mipmaps=*/false);
    if (const int earlier = pass; earlier <= kPrevious) {
      // The frame before that: kept by a pass of its own, as large as the one
      // it comes from.
      if (const int from = writeKept(kPrevious - earlier); from >= 0) {
        const PhShaderGraphPass &like = _source.program.passes[from];
        pass = drawShader({.divisor = like.divisor, .data = like.data}, [&] {
          line(std::format("return phGraphSample({}, at.uv);",
                           readPass(earlier)));
        });
      }
    }
    _kept[index].open = false;
    if (pass >= 0)
      _kept[index].pass = pass;
  }
  _node = around;
  return pass;
}

void PhShaderWriter::writeAllKept() {
  // One thing wrong is enough: a loop is come upon at each of its nodes.
  for (size_t i = 0; i < _kept.size() && _source.issues.empty(); ++i)
    writeKept(i);
  if (!_source.issues.empty())
    return;
  for (const Kept &kept : _kept) {
    PhShaderGraphPass &pass = _source.program.passes[kept.pass];
    pass.kept = true;
    pass.mipmaps = pass.mipmaps || kept.mipmaps;
  }
  for (const Remembered &each : _remembered) {
    const auto pass = static_cast<size_t>(_kept[each.kept].pass);
    PhShaderGraphPass &from = _source.program.passes[pass];
    PhShaderGraphHistory history;
    history.pass = pass;
    history.divisor = std::max(each.divisor, from.divisor);
    // A frame at least, or there is nothing to give.
    history.seconds = std::max(each.seconds, 1.0f / each.rate);
    // Three and a tenth thousandth of a frame are three.
    history.frames = std::clamp(
        static_cast<int>(std::ceil(history.seconds * each.rate - 0.001f)), 1,
        PhShaderGraphHistory::MaxFrames);
    // What is made smaller is made of the level that is as small already.
    from.mipmaps = from.mipmaps || history.divisor > from.divisor;
    _source.program.histories.push_back(history);
  }
  const auto name = [&](PhShaderGraphReads &reads) {
    for (size_t &read : reads.previous)
      read = static_cast<size_t>(_kept[read].pass);
  };
  name(_shader->reads);
  for (PhShaderGraphPass &pass : _source.program.passes)
    name(pass.reads);
  for (Shader &shader : _passes)
    name(shader.reads);
}

int PhShaderWriter::passOf(const std::string &name, bool mipmaps) {
  int pass = pictureOn(name);
  if (pass == kLayerPicture) {
    if (_copy == kLayerPicture)
      _copy = drawShader({}, [this] {
        line(std::format("return phGraphStore({});", picture({})));
      });
    pass = _copy;
  }
  if (pass <= kPrevious) {
    Kept &kept = _kept[kPrevious - pass];
    kept.mipmaps = kept.mipmaps || mipmaps;
  } else if (mipmaps) {
    _source.program.passes[pass].mipmaps = true;
  }
  return pass;
}

std::string PhShaderWriter::readPass(int pass) {
  const bool before = pass <= kPrevious;
  auto &read = before ? _shader->reads.previous : _shader->reads.passes;
  const auto index = static_cast<size_t>(before ? kPrevious - pass : pass);
  auto found = std::ranges::find(read, index);
  if (found == read.end()) {
    if (!hasRoom()) {
      failRoom();
      return "phPass0, phPassSampler0";
    }
    read.push_back(index);
    found = std::prev(read.end());
  }
  return std::format("{0}{1}, {0}Sampler{1}", before ? "phPrevious" : "phPass",
                     found - read.begin());
}

std::string PhShaderWriter::addCode(const PhShaderCode &code) {
  const std::string space = std::format("phCode{}", _shader->index);
  std::string &to = _shader->code;
  // What is wrong with it the compiler says by this name (PhShaderCross).
  const auto place = [&](int line) {
    return std::format("#line {} \"code:{}\"\n", line, _node->id());
  };
  to += std::format("#define main phMain\nnamespace {}\n{{\n", space);
  to += place(1) + code.text + "\n";
  for (size_t i = 0; i < code.arguments.size(); ++i)
    if (const auto &argument = code.arguments[i]; !argument.otherwise.empty())
      to += place(argument.line) +
            std::format("{} phOtherwise{}() {{ return {}; }}\n", argument.type,
                        i, argument.otherwise);
  to += "}\n#line 1 \"graph\"\n#undef main\n";
  for (const std::string &macro : code.macros)
    to += std::format("#undef {}\n", macro);
  return space;
}

void PhShaderWriter::givePicture(const std::string &name,
                                 const std::string &variable, bool mipmaps) {
  const int pass = pictureOn(name);
  std::string from = "phPicture, phPictureSampler";
  if (pass == kLayerPicture)
    usesPicture();
  else
    from = readPass(passOf(name, mipmaps));
  const size_t comma = from.find(", ");
  line(std::format("{}.texels = {};", variable, from.substr(0, comma)));
  line(std::format("{}.samples = {};", variable, from.substr(comma + 2)));
  line(std::format("{}.kind = {};", variable,
                   pass == kLayerPicture ? "kPhPictureOfLayer"
                   : holdsData(name)     ? "kPhPictureOfData"
                                         : "kPhPictureOfColor"));
}

int PhShaderWriter::draw(const Target &target,
                         const std::function<void()> &body) {
  return drawShader(target, [&] {
    if (visitInputs(*_node)) {
      begin(*_node);
      body();
    }
  });
}

int PhShaderWriter::drawShader(const Target &target,
                               const std::function<void()> &body) {
  Shader shader;
  Shader *const around = std::exchange(_shader, &shader);
  body();
  _shader = around;
  // After those it reads, which writing it has added.
  if (_passes.size() == Program::MaxPasses)
    fail(std::format("A graph has at most {} passes", Program::MaxPasses));
  PhShaderGraphPass pass;
  pass.reads = shader.reads;
  pass.divisor = target.divisor;
  pass.data = target.data;
  _source.program.passes.push_back(std::move(pass));
  _passes.push_back(std::move(shader));
  return static_cast<int>(_passes.size() - 1);
}

const PhShaderOutputNode *PhShaderWriter::findOutput() {
  if (_shown)
    return _shown.get();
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
  for (const PhGraphNode *node : _graph.allNodesRecursive())
    if (node->parent() && dynamic_cast<const PhShaderOutputNode *>(node)) {
      failAt(node->id(), "Not into a group: the graph itself ends in this");
      return nullptr;
    }
  if (output)
    return output;
  const std::string family = _graph.family();
  failAt("", family == PhLayerShaderResource::kFamily
                 ? "Add a Layer Output node: it is what the layer shows"
             : family == PhGeometryGraphResource::kFamily
                 ? "Add a Solid Output node: it is the shape there is"
                 : "Add a Surface node: it is what the material shows");
  return nullptr;
}

// How far a vertex moves, as a function in two shaders: the one that moves it,
// and the one that has to know which way the surface faces then.
void PhShaderWriter::writeOffset(const PhShaderOutputNode &output) {
  _node = &output;
  const char *const input = output.offsetInput(*this);
  _node = nullptr;
  if (!input)
    return;
  Shader *const around = std::exchange(_shader, &_offset);
  // Names of its own: what it reads may be written in the other, too.
  _offset.index = 1000;
  const From from = sourceOf(output, input);
  if (from.wrong) {
    failAt(from.wrong->id(), from.why);
  } else if (!from.node || visit(*from.node)) {
    _node = &output;
    begin(output);
    line(std::format("return phGraphWithin({}, {});", this->input(input, 3),
                     phShaderLiteral({std::max(output.maxOffset(), 0.0f)}, 1)));
    _offset.code +=
        "float3 phGraphOffset(PhGraphPoint at)\n{\n" + _offset.body + "}\n";
    _offsetInput = input;
    _source.program.offset.textures = _offset.reads.textures.size();
    _source.program.offset.reach = std::max(output.maxOffset(), 0.0f);
  }
  _shader = around;
  _node = nullptr;
}

// Where the surface has holes, for its shadow: the opacity alone, which takes
// none of what the colours do.
void PhShaderWriter::writeCutout(const PhShaderOutputNode &output) {
  _node = &output;
  const char *const input = output.cutoutInput(*this);
  _node = nullptr;
  if (!input)
    return;
  Shader *const around = std::exchange(_shader, &_cutout);
  // The same textures in the same places, in all three.
  _cutout.reads.textures = _offset.reads.textures;
  _cutout.code = _offset.code;
  // The surface itself may go by the view all the same.
  const bool toldView = std::exchange(_source.program.tellsView, false);
  const From from = sourceOf(output, input);
  if (from.wrong) {
    failAt(from.wrong->id(), from.why);
  } else if (!from.node || visit(*from.node)) {
    _node = &output;
    begin(output);
    line(std::format("if (!phGraphIsThere(input, {})) discard;",
                     this->input(input, 1)));
    // A light does not know who looks: its shadow is that of the whole mesh.
    const bool goesByView =
        _source.program.tellsView || _cutoutAsksMore ||
        std::ranges::any_of(
            std::array{"at.view", "phCamera"}, [this](const char *read) {
              return _cutout.body.find(read) != std::string::npos ||
                     _cutout.code.find(read) != std::string::npos;
            });
    if (goesByView) {
      _source.program.cutout = {};
    } else {
      _source.cutout.code = assembleCutout();
      _source.program.cutout.textures = _cutout.reads.textures.size();
      // It is cut as it moved.
      _source.program.cutout.usesTime |= _source.program.offset.usesTime;
    }
  }
  _source.program.tellsView |= toldView;
  _shader = around;
  _node = nullptr;
}

// Its two outputs, each a function the step calls, in one shader.
void PhShaderWriter::writeParticles() {
  _source.program.shading = Program::Shading::Particles;
  std::vector<const PhShaderParticleOutputNode *> outputs;
  for (const PhGraphNode *node : _graph.nodes()) {
    const auto *found = dynamic_cast<const PhShaderParticleOutputNode *>(node);
    if (!found || !belongs(*found))
      continue;
    if (std::ranges::any_of(outputs, [&](const auto *output) {
          return output->typeInfo() == found->typeInfo();
        }))
      return failAt(
          found->id(),
          std::format("There is another {}: a graph has one", found->name()));
    outputs.push_back(found);
  }
  if (outputs.empty())
    return failAt("", "Add a Particle Step or a Particle Birth node: they say "
                      "what becomes of the particles");
  Shader all;
  for (const PhShaderParticleOutputNode *output : outputs) {
    Shader part;
    // The same textures in the same places, and other names: what one reads may
    // be read by the other, too.
    part.reads = all.reads;
    part.index = all.index;
    _shader = &part;
    visit(*output);
    all.reads = part.reads;
    all.index = part.index;
    all.code += part.code;
    all.body += std::format("void {}(inout StepParticle p)\n{{\n"
                            "    const PhGraphPoint at = phGraphPoint(p);\n"
                            "    phGraphDeclared(p);\n"
                            "{}}}\n#line 1 \"graph\"\n",
                            output->function(), part.body);
  }
  _shader = nullptr;
  if (!_source.issues.empty())
    return;
  _source.program.reads = all.reads;
  _source.code = assembleParticles(all, outputs);
}

PhShaderGraphCompiler::Source PhShaderWriter::run() {
  if (_graph.family() == PhParticleGraphResource::kFamily) {
    if (_shown)
      failAt("", "What is worked out for each particle is no picture");
    else
      writeParticles();
    return std::move(_source);
  }
  Shader last;
  _shader = &last;
  if (const PhShaderOutputNode *output = findOutput()) {
    _source.program.shading = output->shading();
    writeOffset(*output);
    writeCutout(*output);
    // The same textures in the same places, so that it is the same code.
    last.reads.textures = _cutout.reads.textures.empty()
                              ? _offset.reads.textures
                              : _cutout.reads.textures;
    if (_offsetInput) {
      last.code = _offset.code;
      _source.offset.code = assembleOffset();
    }
    if (visit(*output))
      writeAllKept();
    if (_source.issues.empty()) {
      _source.program.readsShape =
          _shown &&
          (_source.program.tellsView || _source.program.tellsObject ||
           std::ranges::any_of(
               std::array{"at.position", "at.normal", "at.view", "at.drawn",
                          "at.color", "phCamera", "phGraphAlongTexture"},
               [&](const char *read) {
                 return last.body.find(read) != std::string::npos ||
                        last.code.find(read) != std::string::npos;
               }));
      _source.program.reads = last.reads;
      // Known now that all is written, and the same in all of them.
      for (std::string *code : {&_source.offset.code, &_source.cutout.code}) {
        if (code->empty())
          continue;
        if (_source.program.tellsObject)
          code->insert(0, kTellsObject);
        if (_source.program.tellsSecondUv)
          code->insert(0, kTellsSecondUv);
      }
      _source.code = output->shading() == Program::Shading::Solid
                         ? assembleSolid(last)
                         : assemble(last, nullptr);
      for (size_t i = 0; i < _passes.size(); ++i)
        _source.passes.push_back(
            {assemble(_passes[i], &_source.program.passes[i]), {}});
    }
  }
  _shader = nullptr;
  return std::move(_source);
}

// But its end: what is in it for one shader alone may follow.
std::string PhShaderWriter::materialBlock(const std::string &where) const {
  const Program &program = _source.program;
  std::string code =
      std::format("cbuffer MaterialBlock : register({})\n{{\n", where);
  code += program.shading == Program::Shading::Layer
              ? "    float4 phLayer;\n    float4 phTint;\n"
                "    float4 phSource;\n"
              : "    float4 phCamera;\n    float4 phParams;\n";
  code += "    int4 phTextures;\n";
  if (program.shading == Program::Shading::Solid)
    code += "    float4 phSolidEye;\n    float4 phSolidSize;\n"
            "    float4 phSolidMarch;\n    float4x4 phSolidFromWorld;\n"
            "    float4x4 phSolidToWorld;\n    float4x4 phSolidToClip;\n";
  if (!program.values.empty())
    code += std::format("    float4 phValues[{}];\n", program.values.size());
  return code;
}

std::string PhShaderWriter::declareTextures(size_t count, const char *space) {
  std::string code;
  for (size_t i = 0; i < count; ++i)
    code += std::format("Texture2D phTexture{0} : register(t{0}, {1});\n"
                        "SamplerState phSampler{0} : register(s{0}, {1});\n",
                        i, space);
  return code;
}

std::string PhShaderWriter::assembleCutout() const {
  std::string code = "// Written by the Shader Graph plugin.\n"
                     "#define PH_GRAPH_CUTOUT 1\n";
  if (_offsetInput)
    code += "#define PH_GRAPH_OFFSET 1\n";
  code += materialBlock("b0, space3") + "};\n";
  code += declareTextures(_cutout.reads.textures.size(), "space2");
  code += "#include \"shader_graph_surface.hlsli\"\n";
  code += _cutout.code;
  code += "float4 main(PhGraphInput input) : SV_Target\n{\n"
          "    PhGraphPoint at = phGraphPoint(input);\n" +
          _cutout.body + "    return (float4)1.0;\n}\n";
  return code;
}

std::string PhShaderWriter::assembleOffset() const {
  const size_t textures = _offset.reads.textures.size();
  std::string code = "// Written by the Shader Graph plugin.\n"
                     "#define PH_GRAPH_OFFSET 1\n#define PH_GRAPH_VERTEX 1\n"
                     "#define PH_SURFACE_OFFSET 1\n";
  code += std::format("#define PH_PLACEMENTS_REG t{}\n"
                      "#define PH_PLACEMENT_ORDER_REG t{}\n"
                      "#define PH_POSES_REG t{}\n",
                      textures, textures + 1, textures + 2);
  code += materialBlock("b1, space1") + "};\n";
  code += declareTextures(textures, "space0");
  code += "#include \"shader_graph_surface.hlsli\"\n";
  code += _offset.code;
  // On Metal the storage buffers come after what is left of the uniform ones,
  // which SDL does not know: nothing declared may be optimized away.
  code += "#line 1 \"graph\"\nfloat3 phGraphDeclared()\n{\n"
          "    float4 all = phTextures.w;\n";
  for (size_t i = 0; i < textures; ++i)
    code += std::format("    all += phTexture{0}.SampleLevel(phSampler{0}, "
                        "(float2)0.0, 0.0);\n",
                        i);
  code += "    return all.xyz;\n}\n#include \"surface_vertex.hlsli\"\n";
  return code;
}

std::string PhShaderWriter::assembleParticles(
    const Shader &shader,
    const std::vector<const PhShaderParticleOutputNode *> &outputs) const {
  const size_t textures = shader.reads.textures.size();
  const size_t values = _source.program.values.size();
  std::string code = "// Written by the Shader Graph plugin.\n";
  for (const PhShaderParticleOutputNode *output : outputs)
    code += std::format("#define {} 1\n", output->define());
  // One block, not two: on Metal the buffers come after what is left of those,
  // which SDL does not know.
  code += "#define PH_STEP_PARAMETERS int4 phTextures;";
  if (values > 0)
    code += std::format(" float4 phValues[{}];", values);
  code += "\n";
  // The picture they are born on comes after the graph's own.
  const auto buffers = [&](size_t first) {
    for (size_t i = 0; i < 8; ++i)
      code += std::format("#define PH_STEP_BUFFER_{} t{}\n", i, first + i);
  };
  code += "#ifdef PH_PARTICLES_FROM_TEXTURE\n";
  code += std::format("#define PH_STEP_PICTURE t{0}\n"
                      "#define PH_STEP_SAMPLER s{0}\n",
                      textures);
  buffers(textures + 1);
  code += "#else\n";
  buffers(textures);
  code += "#endif\n#include \"particle_step.hlsli\"\n";
  code += declareTextures(textures, "space0");
  code += "#include \"shader_graph_particle.hlsli\"\n";
  // Reads all of them, which it never comes to: on Metal the buffers are
  // counted from those that are left of what is declared.
  code += "void phGraphDeclared(inout StepParticle p)\n{\n"
          "    if (phTextures.w == 0)\n        return;\n";
  for (size_t i = 0; i < textures; ++i)
    code += std::format("    p.position += phTexture{0}.SampleLevel("
                        "phSampler{0}, (float2)0.0, 0.0).xyz;\n",
                        i);
  code += "}\n" + shader.code + shader.body;
  return code;
}

// What the graph says of a place is a function, asked at every step of a ray
// and round where it ends (shader_graph_solid.hlsli).
std::string PhShaderWriter::assembleSolid(const Shader &shader) const {
  const size_t textures = shader.reads.textures.size();
  std::string code =
      "// Written by the Shader Graph plugin.\n"
      "#ifdef PH_SOLID_FIELD\n"
      "#define PH_SOLID_READS space0\n"
      "#define PH_SOLID_TOLD space2\n"
      "#else\n"
      "#define PH_SOLID_READS space2\n"
      "#define PH_SOLID_TOLD space3\n"
      "#endif\n"
      "#if !defined(PH_SOLID_DEPTH) && !defined(PH_SOLID_FIELD)\n"
      "#define PH_SURFACE_NO_TRIANGLES 1\n";
  code += lightRegisters(textures);
  code += "#define PH_FOG_REG b2\n#define PH_FOG_SPACE space3\n"
          "#include \"fog.hlsli\"\n#endif\n";
  code += materialBlock("b0, PH_SOLID_TOLD") + "};\n";
  code += declareTextures(textures, "PH_SOLID_READS");
  code += "#include \"shader_graph_solid.hlsli\"\n" + shader.code;
  code += "PhSolid phSolidGraph(PhGraphPoint at)\n{\n" + shader.body + "}\n";
  code += "#if !defined(PH_SOLID_DEPTH) && !defined(PH_SOLID_FIELD)\n" +
          declaredWithLights(textures, {}) + "#endif\n";
  return code;
}

// PhShaderGraphProgram says what is bound where.
std::string PhShaderWriter::assemble(const Shader &shader,
                                     const PhShaderGraphPass *pass) const {
  const Program &program = _source.program;
  const bool layer = program.shading == Program::Shading::Layer;
  const size_t textures = shader.reads.textures.size();
  std::string code = "// Written by the Shader Graph plugin.\n";
  if (pass)
    code += "#define PH_GRAPH_PASS 1\n";
  if (_offsetInput)
    code += "#define PH_GRAPH_OFFSET 1\n";

  // For the functions of shader_graph_surface.hlsli that need them.
  if (program.tellsView)
    code += "#define PH_GRAPH_VIEW 1\n";
  if (program.tellsObject)
    code += kTellsObject;
  if (program.tellsSecondUv)
    code += kTellsSecondUv;
  if (shader.reads.depth)
    code += "#define PH_GRAPH_DEPTH 1\n";
  if (shader.reads.color)
    code += "#define PH_GRAPH_COLOR 1\n";
  // Before pbr_surface.hlsli.
  if (program.transmits)
    code += "#define PH_SURFACE_TRANSMISSION 1\n";
  if (program.scatters)
    code += "#define PH_SURFACE_SUBSURFACE 1\n";

  const bool lit = Program::isLit(program.shading);
  if (lit)
    code += lightRegisters(textures + shader.reads.behind());
  if (!layer)
    code += std::format("#define PH_FOG_REG b{}\n#define PH_FOG_SPACE space3\n"
                        "#include \"fog.hlsli\"\n"
                        "#include \"blended.hlsli\"\n",
                        lit ? 2 : 1);
  code += materialBlock("b0, space3");
  const size_t histories = shader.reads.histories.size();
  if (histories > 0)
    code += std::format("    float4 phHistories[{}];\n",
                        histories * PhShaderGraphHistory::Rows);
  if (program.tellsView)
    code += std::format("    float4 phView[{}];\n", Program::ViewRows);
  if (program.transmits || program.scatters)
    code += std::format("    float4 phSpots[{}];\n", Program::SpotRows);
  code += "};\n";

  size_t slot = 0;
  const auto declare = [&](const std::string &texture,
                           const std::string &sampler,
                           const char *type = "Texture2D") {
    code += std::format("{3} {0} : register(t{2}, space2);\n"
                        "SamplerState {1} : register(s{2}, space2);\n",
                        texture, sampler, slot++, type);
  };
  if (shader.reads.picture)
    declare("phPicture", "phPictureSampler");
  for (size_t i = 0; i < textures; ++i)
    declare(std::format("phTexture{}", i), std::format("phSampler{}", i));
  for (size_t i = 0; i < shader.reads.passes.size(); ++i)
    declare(std::format("phPass{}", i), std::format("phPassSampler{}", i));
  for (size_t i = 0; i < shader.reads.previous.size(); ++i)
    declare(std::format("phPrevious{}", i),
            std::format("phPreviousSampler{}", i));
  for (size_t i = 0; i < histories; ++i)
    declare(std::format("phHistory{}", i), std::format("phHistorySampler{}", i),
            "Texture2DArray");
  if (shader.reads.depth)
    declare("phSceneDepth", "phSceneDepthSampler");
  if (shader.reads.color)
    declare("phSceneColor", "phSceneColorSampler");
  // subsurface.hlsli declares it.
  if (shader.reads.given)
    code += std::format("#define PH_GIVEN_TEX_REG t{0}\n"
                        "#define PH_GIVEN_SMP_REG s{0}\n",
                        slot++);
  if (histories > 0)
    code += std::format("#define PH_GRAPH_HISTORY_ROWS {}\n",
                        PhShaderGraphHistory::Rows);

  code += layer ? "#include \"shader_graph_layer.hlsli\"\n"
                : "#include \"shader_graph_surface.hlsli\"\n";
  if (lit)
    code += "#include \"shader_graph_light.hlsli\"\n" +
            declaredWithLights(textures, shader.reads);
  code += shader.code;
  // What goes on from frame to frame is checked: a number that is none would
  // stay, and spread.
  const bool kept = pass && pass->kept;
  if (kept)
    code += "float4 phDrawn(PhGraphInput input)\n{\n";
  else if (layer)
    code += "float4 main(PhGraphInput input) : SV_Target\n{\n";
  else
    code += "float4 main(PhGraphInput input, out uint phCovered : SV_Coverage)"
            " : SV_Target\n{\n    phCovered = 0xffffffffu;\n";
  if (lit)
    code += "    if (phTextures.w != 0)\n        return phGraphDeclared();\n";
  code += "    PhGraphPoint at = phGraphPoint(input);\n";
  code += shader.body;
  code += "}\n";
  if (kept)
    code += std::format("float4 main(PhGraphInput input) : SV_Target\n{{\n"
                        "    return phGraphKeep(phDrawn(input), {});\n}}\n",
                        pass->data ? "3.4e38" : "65504.0");
  return code;
}
