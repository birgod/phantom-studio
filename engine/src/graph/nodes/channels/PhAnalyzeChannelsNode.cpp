#include "graph/nodes/channels/PhAnalyzeChannelsNode.hpp"

#include "graph/PhChannels.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

PhAnalyzeChannelsNode::PhAnalyzeChannelsNode() {
  setName("Analyze Channels");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("in", "channels");
  addOutput("average", "number");
  addOutput("minimum", "number");
  addOutput("maximum", "number");
  addOutput("sum", "number");
  addOutput("count", "number");
  addOutput("highest", "string");
}

void PhAnalyzeChannelsNode::process() {
  const auto channels = PhChannels::from(findInput("in")->value());
  int64_t count = 0;
  double sum = 0.0;
  double lowest = 0.0;
  double highest = 0.0;
  std::string name;
  for (size_t i = 0; channels && i < channels->size(); ++i) {
    const double value = channels->values()[i];
    if (!std::isfinite(value))
      continue;
    if (count == 0 || value > highest) {
      highest = value;
      name = (*channels->names())[i];
    }
    lowest = count == 0 ? value : std::min(lowest, value);
    sum += value;
    ++count;
  }
  findOutput("average")->setValue(count > 0 ? sum / static_cast<double>(count)
                                            : 0.0);
  findOutput("minimum")->setValue(lowest);
  findOutput("maximum")->setValue(highest);
  findOutput("sum")->setValue(sum);
  findOutput("count")->setValue(count);
  findOutput("highest")->setValue(name);
}

PH_REGISTRATION {
  PhType<PhAnalyzeChannelsNode>("AnalyzeChannelsNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Channels")
      .typeMeta(PhMeta::Label, "Analyze Channels")
      .typeMeta(
          PhMeta::Description,
          "What all the channels are together: their average, the lowest, "
          "the highest and its name, their sum and how many there are.");
}
