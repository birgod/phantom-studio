#include "graph/PhSignalExpressionCompiler.hpp"

#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphContainer.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhSignalExpressionNode.hpp"

#include <format>
#include <functional>
#include <map>
#include <set>
#include <vector>

namespace {

bool isSignalPort(const PhGraphPort *port) {
  return port && port->isData() &&
         port->dataType() == PhSignalGraphNode::kSignalType;
}

// What feeds each signal input port, resolved once.
using Feeders = std::map<const PhGraphPort *, PhSignalGraphNode *>;

Feeders collectFeeders(const PhGraphContainer &container) {
  Feeders feeders;
  for (PhGraphConnection *conn : container.connections()) {
    const PhGraphPort *from = conn ? conn->fromPort() : nullptr;
    const PhGraphPort *to = conn ? conn->toPort() : nullptr;
    if (!isSignalPort(from) || !isSignalPort(to))
      continue;
    if (auto *node = dynamic_cast<PhSignalGraphNode *>(from->node()))
      feeders[to] = node;
  }
  return feeders;
}

} // namespace

PhSignalExpressionBuild
phCompileSignalExpressions(const PhGraphContainer &container, int inputChannels,
                           int outputChannels) {
  PhSignalExpressionBuild build;

  std::vector<PhSignalGraphNode *> nodes;
  for (PhGraphNode *node : container.nodes())
    if (auto *signal = dynamic_cast<PhSignalGraphNode *>(node))
      nodes.push_back(signal);

  // The edge of the scope. The same two nodes mean the same thing here as at
  // the top level -- where audio comes in and where it goes -- so a person
  // wiring the inside of a group is not learning a second vocabulary.
  std::vector<PhSignalGraphNode *> inputs;
  std::vector<PhSignalGraphNode *> outputs;
  for (PhSignalGraphNode *node : nodes) {
    if (node->signalRole() == PhSignalRole::DeviceInput)
      inputs.push_back(node);
    else if (node->signalRole() == PhSignalRole::DeviceOutput)
      outputs.push_back(node);
    else if (!dynamic_cast<PhSignalExpressionNode *>(node)) {
      // A block processor has state measured in blocks and no meaning inside a
      // loop that runs per sample. Saying so beats folding it away.
      build.error = std::format(
          "\"{}\" is not a per-sample operator, so this group cannot be folded",
          node->name());
      return build;
    }
  }
  if (outputs.empty()) {
    build.error = "nothing in this group says where its audio goes";
    return build;
  }

  const Feeders feeders = collectFeeders(container);

  // One register per node that produces a value, allocated in document order
  // so a program is the same every time it is built.
  std::map<const PhSignalGraphNode *, int> registerOf;
  const auto allocate = [&](const PhSignalGraphNode *node) {
    auto [it, added] = registerOf.emplace(node, build.program.registerCount);
    if (added)
      ++build.program.registerCount;
    return it->second;
  };

  std::vector<PhAudioInstruction> body;
  std::vector<PhAudioInstruction> tail; // delay writes, after everything else

  // The reads come first, all of them, so an operator can depend on a value
  // that will not exist until later this sample.
  for (PhSignalGraphNode *node : nodes) {
    auto *expression = dynamic_cast<PhSignalExpressionNode *>(node);
    if (!expression || expression->expressionOp() != PhAudioOp::DelayRead)
      continue;
    const int slot = build.program.memorySlotCount++;
    build.program.memoryKeys.push_back(std::hash<std::string>{}(node->id()));
    PhAudioInstruction read;
    read.op = PhAudioOp::DelayRead;
    read.result = allocate(node);
    read.index = slot;
    body.push_back(read);

    // Whatever feeds it, kept for next sample. Emitted last, which is what
    // makes the delay exactly one sample rather than one or two depending on
    // where its operand landed in the order.
    PhAudioInstruction write;
    write.op = PhAudioOp::DelayWrite;
    write.index = slot;
    for (PhGraphPort *port : node->inputs())
      if (isSignalPort(port))
        if (auto it = feeders.find(port); it != feeders.end())
          write.a = allocate(it->second);
    tail.push_back(write);
  }

  // Inputs next: they are sources, and nothing they depend on exists.
  for (size_t i = 0; i < inputs.size(); ++i) {
    PhAudioInstruction in;
    in.op = PhAudioOp::Input;
    in.result = allocate(inputs[i]);
    in.index = static_cast<int>(i) < inputChannels ? static_cast<int>(i) : -1;
    body.push_back(in);
  }

  // Then the operators, in dependency order. A delay is already emitted, so a
  // cycle that passes through one is not a cycle any more -- which is exactly
  // what a delay is for.
  std::set<const PhSignalGraphNode *> ready;
  for (const auto &[node, reg] : registerOf)
    ready.insert(node);

  std::vector<PhSignalGraphNode *> pending;
  for (PhSignalGraphNode *node : nodes)
    if (auto *expression = dynamic_cast<PhSignalExpressionNode *>(node))
      if (expression->expressionOp() != PhAudioOp::DelayRead)
        pending.push_back(node);

  while (!pending.empty()) {
    bool progressed = false;
    for (size_t i = 0; i < pending.size(); ++i) {
      PhSignalGraphNode *node = pending[i];
      auto *expression = static_cast<PhSignalExpressionNode *>(node);

      std::vector<int> operands;
      bool waiting = false;
      for (PhGraphPort *port : node->inputs()) {
        if (!isSignalPort(port))
          continue;
        auto feeder = feeders.find(port);
        if (feeder == feeders.end()) {
          operands.push_back(-1); // unconnected reads zero
          continue;
        }
        if (!ready.count(feeder->second)) {
          waiting = true;
          break;
        }
        operands.push_back(registerOf[feeder->second]);
      }
      if (waiting)
        continue;

      PhAudioInstruction op;
      op.op = expression->expressionOp();
      op.result = allocate(node);
      op.immediate = expression->immediate();
      op.a = operands.size() > 0 ? operands[0] : -1;
      op.b = operands.size() > 1 ? operands[1] : -1;
      body.push_back(op);
      ready.insert(node);

      pending.erase(pending.begin() + static_cast<long>(i));
      progressed = true;
      break;
    }
    if (!progressed) {
      build.error = "this group feeds itself without a delay; a value cannot "
                    "reach back a sample on its own";
      return build;
    }
  }

  for (size_t i = 0; i < outputs.size(); ++i) {
    PhAudioInstruction out;
    out.op = PhAudioOp::Output;
    out.index = static_cast<int>(i) < outputChannels ? static_cast<int>(i) : -1;
    out.a = -1;
    for (PhGraphPort *port : outputs[i]->inputs())
      if (isSignalPort(port))
        if (auto it = feeders.find(port); it != feeders.end())
          out.a = registerOf.count(it->second) ? registerOf[it->second] : -1;
    body.push_back(out);
  }

  build.program.instructions = std::move(body);
  build.program.instructions.insert(build.program.instructions.end(),
                                    tail.begin(), tail.end());
  return build;
}
