#include "graph/run/PhGraphDefinition.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphExecutor.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/PhGraphValue.hpp"
#include "graph/nodes/flow/PhForEachNode.hpp"
#include "graph/run/PhGraphParameterPorts.hpp"
#include "reflection/PhNumberText.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"

#include <algorithm>
#include <map>
#include <memory>

namespace {

std::string_view trimmed(std::string_view text) {
  constexpr std::string_view kSpace = " \t\r\n";
  const size_t begin = text.find_first_not_of(kSpace);
  if (begin == std::string_view::npos)
    return {};
  return text.substr(begin, text.find_last_not_of(kSpace) - begin + 1);
}

// The words people write for the pins' types.
std::string pinType(std::string_view word) {
  if (word == "text")
    return "string";
  if (word == "integer" || word == "float")
    return "number";
  if (word == "boolean")
    return "bool";
  if (word == "list" || word == "array" || word == "object")
    return "json";
  if (word == "pulse" || word == "event")
    return "exec";
  if (word == "colour")
    return "color";
  if (word == "vector2")
    return "vec2";
  if (word == "vector" || word == "vector3")
    return "vec3";
  return word.empty() ? "any" : std::string(word);
}

// "number 0..1": the range is taken off, and is the parameter's.
std::string_view withoutRange(std::string_view word,
                              PhGraphParameter &parameter) {
  const size_t space = word.find_first_of(" \t");
  const size_t dots = word.find("..");
  if (space == std::string_view::npos || dots == std::string_view::npos ||
      dots < space)
    return word;
  const std::string_view from = trimmed(word.substr(space, dots - space));
  const std::string_view to = trimmed(word.substr(dots + 2));
  double min = 0.0;
  double max = 0.0;
  if (from.empty() || PhNumberText::parseReal(from, min) != from.size() ||
      to.empty() || PhNumberText::parseReal(to, max) != to.size() || min > max)
    return word;
  parameter.min = min;
  parameter.max = max;
  return word.substr(0, space);
}

std::vector<PhGraphParameter> parametersOf(const PhArchive &node,
                                           const std::string &property) {
  std::vector<std::string> lines;
  if (const PhArchive *list = node.find(property); list && list->isArray())
    for (const auto &line : list->elements())
      lines.push_back(line.asString());
  return phGraphParameters(lines);
}

std::string neverEnds(const std::string &node) {
  return "\"" + node +
         "\" runs for as long as its graph does, so a run of it would never "
         "end: put it in a Continuous graph that calls this one.";
}

// The types nothing registers of what a node's values are: objects written in
// place, and the assets it refers to.
void readAbsentValues(const PhArchive &node, PhGraphDefinition &definition) {
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  for (const auto &[key, value] : node.members()) {
    std::string type;
    if (value.isObject())
      type = value.value("__type", "");
    else if (assets && key != "__type" && value.isString())
      if (const PhAsset *asset =
              assets->findById(PhSubAsset::ownerOf(value.asString())))
        type = asset->typeName;
    if (!type.empty() && !PhTypeRegistry::findType(type))
      definition.absentTypes.push_back(type);
  }
}

// `apart`: in a For Each, where nothing starts the run.
void readNodes(const PhArchive &container, PhGraphDefinition &definition,
               bool topLevel, bool apart) {
  const PhArchive *nodes = container.find("nodes");
  if (!nodes || !nodes->isArray())
    return;
  for (const auto &node : nodes->elements()) {
    const std::string type = node.value("__type", "");
    if (type == "GraphInputNode" && topLevel && definition.inputNode.empty()) {
      definition.inputNode = node.value("id", "");
      definition.signature.description = node.value("description", "");
      definition.signature.inputs = parametersOf(node, "parameters");
      definition.signature.timeout =
          node.value("timeout", definition.signature.timeout);
    } else if (type == "GraphOutputNode" && topLevel) {
      definition.hasOutput = true;
      for (auto &output : parametersOf(node, "results"))
        if (std::ranges::none_of(
                definition.signature.outputs,
                [&](const auto &o) { return o.name == output.name; }))
          definition.signature.outputs.push_back(std::move(output));
    } else if (type == "GraphPartNode") {
      if (const std::string part = node.value("graph", ""); !part.empty())
        definition.parts.push_back(part);
    } else if (!type.empty() && !PhTypeRegistry::findType(type)) {
      definition.absentTypes.push_back(type);
    }
    readAbsentValues(node, definition);
    if (definition.error.empty() &&
        definition.execution == PhGraphExecution::OneShot)
      if (const PhTypeInfo *info = PhTypeRegistry::findType(type);
          info && info->inheritedMeta(PhMeta::LiveOnly) &&
          (apart || !info->inheritedMeta(PhMeta::StartsRuns)))
        definition.error = neverEnds(node.value("name", type));
    readNodes(node, definition, false, apart || type == "ForEachNode");
  }
}

// Where the JSON value `text` opens with ends; npos when it does not close.
size_t jsonEnd(std::string_view text) {
  int depth = 0;
  bool quoted = false;
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (quoted) {
      if (c == '\\')
        ++i;
      else if (c == '"')
        quoted = false;
    } else if (c == '"') {
      quoted = true;
    } else if (c == '[' || c == '{') {
      ++depth;
    } else if (c == ']' || c == '}') {
      --depth;
    }
    if (!quoted && depth == 0)
      return i + 1;
  }
  return std::string_view::npos;
}

// A default as it is written, read as its parameter's type.
PhVariant fallbackOf(std::string_view written, const std::string &type) {
  const std::string text(written);
  if (text.empty())
    return {};
  const auto value = phValueFromJson(text);
  if (type == "string" || type == "asset" || type == "node")
    return value && value->isString() ? *value : PhVariant(text);
  // "any" left unquoted is text unless it reads as something else.
  if (value || type != "any")
    return value.value_or(PhVariant());
  return PhVariant(text);
}

} // namespace

std::optional<PhGraphParameter> PhGraphParameter::parse(std::string_view line) {
  PhGraphParameter parameter;
  const size_t nameEnd = line.find_first_of("(=:");
  parameter.name = trimmed(line.substr(0, nameEnd));
  if (parameter.name.empty())
    return std::nullopt;
  line = nameEnd == std::string_view::npos ? std::string_view()
                                           : line.substr(nameEnd);
  if (line.starts_with('(')) {
    const size_t close = line.find(')');
    parameter.type = pinType(withoutRange(
        trimmed(line.substr(1, close == std::string_view::npos ? close
                                                               : close - 1)),
        parameter));
    line = trimmed(close == std::string_view::npos ? std::string_view()
                                                   : line.substr(close + 1));
  }
  if (line.starts_with('=')) {
    line = trimmed(line.substr(1));
    size_t end = std::string_view::npos;
    if (line.starts_with('"') || line.starts_with('[') || line.starts_with('{'))
      end = jsonEnd(line);
    // Unquoted, up to a colon that is not inside a word: "http://host:80" has
    // two that are.
    if (end == std::string_view::npos) {
      end = line.find(": ");
      if (end == std::string_view::npos && line.ends_with(':'))
        end = line.size() - 1;
    }
    parameter.fallback =
        fallbackOf(trimmed(line.substr(0, end)), parameter.type);
    line = trimmed(end == std::string_view::npos ? std::string_view()
                                                 : line.substr(end));
  }
  if (line.starts_with(':'))
    parameter.description = trimmed(line.substr(1));
  return parameter;
}

PhVariant
phDescribeParameters(const std::vector<PhGraphParameter> &parameters) {
  auto list = std::make_shared<std::vector<PhVariant>>();
  for (const auto &parameter : parameters) {
    auto item = std::make_shared<std::map<std::string, PhVariant>>();
    (*item)["name"] = parameter.name;
    (*item)["type"] = parameter.isExec()           ? std::string("pulse")
                      : parameter.type == "string" ? std::string("text")
                                                   : parameter.type;
    (*item)["description"] = parameter.description;
    if (parameter.fallback.isValid())
      (*item)["default"] = parameter.fallback;
    if (parameter.min)
      (*item)["min"] = *parameter.min;
    if (parameter.max)
      (*item)["max"] = *parameter.max;
    if (parameter.choices.isValid())
      (*item)["choices"] = parameter.choices;
    list->push_back(PhVariant(std::move(item)));
  }
  return PhVariant(std::move(list));
}

PhArchive phParameterSchema(const std::vector<PhGraphParameter> &parameters) {
  PhArchive properties = PhArchive::object();
  PhArchive required = PhArchive::array();
  for (const auto &parameter : parameters) {
    if (parameter.isExec())
      continue;
    PhArchive schema = PhArchive::object();
    std::string about = parameter.description;
    const auto add = [&](const char *note) {
      about += (about.empty() ? "" : " ") + std::string(note);
    };
    if (parameter.min)
      schema["minimum"] = *parameter.min;
    if (parameter.max)
      schema["maximum"] = *parameter.max;
    if (parameter.type == "number")
      schema["type"] = "number";
    else if (parameter.type == "bool")
      schema["type"] = "boolean";
    else if (parameter.type != "json" && parameter.type != "any" &&
             parameter.type != "channels")
      schema["type"] = "string";
    if (parameter.type == "channels")
      add("(a number, or an object of numbers by their names)");
    else if (parameter.type == "asset")
      add("(an asset, by its path or id)");
    else if (parameter.type == "node")
      add("(a node of an open scene, by its id)");
    if (!about.empty())
      schema["description"] = about;
    if (parameter.fallback.isValid())
      schema["default"] = phValueToArchive(parameter.fallback);
    else
      required.push(PhArchive(parameter.name));
    properties[parameter.name] = std::move(schema);
  }
  PhArchive schema =
      PhArchive::object({{"type", "object"}, {"properties", properties}});
  if (!required.elements().empty())
    schema["required"] = std::move(required);
  return schema;
}

const PhGraphParameter *PhGraphSignature::input(std::string_view name) const {
  const auto it = std::ranges::find(inputs, name, &PhGraphParameter::name);
  return it != inputs.end() ? &*it : nullptr;
}

PhGraphDefinition phReadGraph(PhArchive archive, std::string name,
                              std::string family) {
  PhGraphDefinition definition;
  definition.name = std::move(name);
  definition.family = std::move(family);
  definition.archive = std::move(archive);
  if (!definition.archive.isObject()) {
    definition.error = "it is not a node graph";
    return definition;
  }
  definition.execution = definition.archive.value("execution", "") == "OneShot"
                             ? PhGraphExecution::OneShot
                             : PhGraphExecution::Continuous;
  readNodes(definition.archive, definition, true, false);
  if (definition.error.empty() && definition.family.empty()) {
    // A node that starts it has these whatever it declares.
    const auto refuse = [&](const auto &parameters, const auto &taken) {
      for (const auto &parameter : parameters)
        if (std::ranges::find(taken, parameter.name) != taken.end())
          definition.error =
              "\"" + parameter.name +
              "\" is a pin a node that runs it has anyway: give it another "
              "name.";
    };
    refuse(definition.signature.inputs, phRunInputs(PhGraphMode::Started));
    refuse(definition.signature.outputs, phRunOutputs(PhGraphMode::Started));
  }
  return definition;
}

std::vector<std::string_view> phRunInputs(PhGraphMode mode) {
  if (mode == PhGraphMode::Started)
    return {"start", "cancel"};
  return {};
}

std::vector<std::string_view> phRunOutputs(PhGraphMode mode) {
  if (mode == PhGraphMode::Started)
    return {"running", "error", "done", "failed", "cancelled"};
  return {};
}

PhGraphRunHandoff::~PhGraphRunHandoff() = default;

std::string phWhyNotRun(const PhGraphContainer &contents, bool apart) {
  for (const auto *node : phNodesSteppedWith(contents)) {
    if (const PhTypeInfo *type = node->typeInfo();
        type && type->inheritedMeta(PhMeta::LiveOnly) &&
        (apart || !node->startsRun()))
      return neverEnds(node->name());
    if (const auto *each = dynamic_cast<const PhForEachNode *>(node))
      if (std::string why = phWhyNotRun(each->container(), true); !why.empty())
        return why;
  }
  return {};
}

PH_REGISTRATION {
  PhEnum<PhGraphRunState>("GraphRunState")
      .module("Graph")
      .value("Queued", PhGraphRunState::Queued)
      .value("Running", PhGraphRunState::Running)
      .value("Succeeded", PhGraphRunState::Succeeded)
      .value("Failed", PhGraphRunState::Failed)
      .value("Stopped", PhGraphRunState::Stopped)
      .value("NoOutput", PhGraphRunState::NoOutput);

  PhType<PhGraphRunInfo>("GraphRunInfo")
      .module("Graph")
      .constructor<>()
      .property("id", &PhGraphRunInfo::id)
      .property("graph", &PhGraphRunInfo::graph)
      .property("graphId", &PhGraphRunInfo::graphId)
      .property("caller", &PhGraphRunInfo::caller)
      .property("state", &PhGraphRunInfo::state)
      .property("input", &PhGraphRunInfo::input)
      .property("output", &PhGraphRunInfo::output)
      .property("error", &PhGraphRunInfo::error)
      .property("nodeId", &PhGraphRunInfo::nodeId)
      .property("nodeName", &PhGraphRunInfo::nodeName)
      .property("startedAt", &PhGraphRunInfo::startedAt)
      .property("duration", &PhGraphRunInfo::duration);
}
