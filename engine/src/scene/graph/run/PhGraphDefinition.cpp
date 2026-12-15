#include "scene/graph/run/PhGraphDefinition.hpp"

#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeChain.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/PhGraphValue.hpp"
#include "scene/graph/run/PhGraphParameterPorts.hpp"

#include <algorithm>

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
  return word.empty() ? "any" : std::string(word);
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

void readNodes(const PhArchive &container, PhGraphDefinition &definition,
               bool topLevel) {
  const PhArchive *nodes = container.find("nodes");
  if (!nodes || !nodes->isArray())
    return;
  for (const auto &node : nodes->elements()) {
    const std::string type = node.value("__type", "");
    if (type == "GraphInputNode" && topLevel && definition.inputNode.empty()) {
      definition.inputNode = node.value("id", "");
      definition.signature.description = node.value("description", "");
      definition.signature.inputs = parametersOf(node, "inputs");
      definition.signature.timeout =
          node.value("timeout", definition.signature.timeout);
    } else if (type == "GraphOutputNode" && topLevel) {
      definition.hasOutput = true;
      for (auto &output : parametersOf(node, "outputs"))
        if (std::ranges::none_of(
                definition.signature.outputs,
                [&](const auto &o) { return o.name == output.name; }))
          definition.signature.outputs.push_back(std::move(output));
    } else if (type == "GraphReferenceNode") {
      if (const std::string part = node.value("graph", ""); !part.empty())
        definition.parts.push_back(part);
    }
    if (definition.error.empty() &&
        definition.execution == PhGraphExecution::PerEvent &&
        PhTypeChain::metadataBool(type, PhMeta::LiveOnly, false))
      definition.error = neverEnds(node.value("name", type));
    readNodes(node, definition, false);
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
  if (type == "string" || type == "asset")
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
    parameter.type = pinType(trimmed(
        line.substr(1, close == std::string_view::npos ? close : close - 1)));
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

const PhGraphParameter *PhGraphSignature::input(std::string_view name) const {
  const auto it = std::ranges::find(inputs, name, &PhGraphParameter::name);
  return it != inputs.end() ? &*it : nullptr;
}

PhGraphDefinition phReadGraph(PhArchive archive, std::string name) {
  PhGraphDefinition definition;
  definition.name = std::move(name);
  definition.archive = std::move(archive);
  if (!definition.archive.isObject()) {
    definition.error = "it is not a node graph";
    return definition;
  }
  definition.execution = definition.archive.value("execution", "") == "PerEvent"
                             ? PhGraphExecution::PerEvent
                             : PhGraphExecution::Continuous;
  readNodes(definition.archive, definition, true);
  if (definition.execution == PhGraphExecution::PerEvent &&
      definition.error.empty()) {
    // Pins every node that calls it has, and pulses with no graph there to
    // give them to between calls.
    const auto refuse = [&](const auto &parameters, auto &&isTaken) {
      for (const auto &parameter : parameters)
        if (parameter.isExec())
          definition.error = "\"" + parameter.name +
                             "\" is a pulse, which only a Continuous graph "
                             "takes or gives.";
        else if (isTaken(parameter.name))
          definition.error =
              "\"" + parameter.name +
              "\" is a pin a call has anyway: give it another name.";
    };
    refuse(definition.signature.inputs,
           [](const std::string &name) { return name == "start"; });
    refuse(definition.signature.outputs, [](const std::string &name) {
      return name == "error" || name == "done" || name == "failed";
    });
  }
  return definition;
}

std::string phWhyNotRun(const PhGraphScene &scene) {
  for (const auto *node : scene.getAllNodesRecursive())
    if (PhTypeChain::metadataBool(node->getTypeInfo(), PhMeta::LiveOnly, false))
      return neverEnds(node->getName());
  return {};
}

PH_REGISTRATION {
  PhEnum<PhGraphRunState>("GraphRunState")
      .module("SceneGraph")
      .value("Queued", PhGraphRunState::Queued)
      .value("Running", PhGraphRunState::Running)
      .value("Succeeded", PhGraphRunState::Succeeded)
      .value("Failed", PhGraphRunState::Failed)
      .value("Stopped", PhGraphRunState::Stopped)
      .value("NoOutput", PhGraphRunState::NoOutput);

  PhType<PhGraphRunInfo>("GraphRunInfo")
      .module("SceneGraph")
      .constructor<>()
      .property("id", &PhGraphRunInfo::id)
      .property("graph", &PhGraphRunInfo::graph)
      .property("state", &PhGraphRunInfo::state)
      .property("input", &PhGraphRunInfo::input)
      .property("output", &PhGraphRunInfo::output)
      .property("error", &PhGraphRunInfo::error)
      .property("nodeId", &PhGraphRunInfo::nodeId)
      .property("nodeName", &PhGraphRunInfo::nodeName)
      .property("startedAt", &PhGraphRunInfo::startedAt)
      .property("duration", &PhGraphRunInfo::duration);
}
