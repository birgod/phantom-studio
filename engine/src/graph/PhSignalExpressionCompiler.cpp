#include "graph/PhSignalExpressionCompiler.hpp"

#include "graph/PhContainerNode.hpp"
#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphContainer.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhSignalExpressionNode.hpp"

#include <algorithm>
#include <format>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

bool isSignalPort(const PhGraphPort *port) {
  return port && port->isData() &&
         port->dataType() == PhSignalGraphNode::kSignalType;
}

// What gives a value: a node, all of whose outputs are the one value, or a pin
// of the group seen from inside.
const void *sourceOf(const PhGraphPort *port) {
  if (const auto *node = dynamic_cast<PhSignalGraphNode *>(port->node()))
    return node;
  return port;
}

// Where the scope begins and ends: what gives a value from outside, and the
// ports whose values go out.
struct Edge {
  // With which channel or pin of the program each is.
  std::vector<std::pair<const void *, int>> inputs;
  std::vector<const PhGraphPort *> outputs;
  bool perChannel = false;
};

const PhGraphPort *signalInputOf(const PhGraphNode *node) {
  for (PhGraphPort *port : node->inputs())
    if (isSignalPort(port))
      return port;
  return nullptr;
}

bool isWriting(PhAudioOp op) {
  return op == PhAudioOp::TableWrite || op == PhAudioOp::TableAdd;
}
bool isOfRows(PhAudioOp op) {
  return op == PhAudioOp::TableRead || isWriting(op);
}

int remember(PhAudioExpressionProgram &program,
             const PhSignalExpressionNode &node, int size) {
  const int first = program.memorySlotCount;
  program.memories.push_back(
      {std::hash<std::string>{}(node.id()), first, size});
  program.memorySlotCount += size;
  return first;
}

// What one operator does with the registers its pins read; -1 reads zero.
void emit(PhAudioExpressionProgram &program,
          std::vector<PhAudioInstruction> &body,
          const PhSignalExpressionNode &node, std::vector<int> operands,
          int result) {
  operands.resize(3, -1);
  for (int i = 0; i < node.operandCount(); ++i)
    if (auto &operand = operands[static_cast<size_t>(i)];
        operand < 0 && node.unwired(i) != 0.0f) {
      PhAudioInstruction number;
      number.op = PhAudioOp::Constant;
      number.immediate = node.unwired(i);
      number.result = operand = program.registerCount++;
      body.push_back(number);
    }

  // A number set while it runs is added to what comes in first.
  if (auto live = node.liveValue()) {
    PhAudioInstruction param;
    param.op = PhAudioOp::Param;
    param.index = static_cast<int>(program.liveValues.size());
    param.result = program.registerCount++;
    program.liveValues.push_back(std::move(live));
    body.push_back(param);
    if (operands[0] >= 0) {
      PhAudioInstruction sum;
      sum.op = PhAudioOp::Add;
      sum.a = operands[0];
      sum.b = param.result;
      sum.result = program.registerCount++;
      body.push_back(sum);
      operands[0] = sum.result;
    } else {
      operands[0] = param.result;
    }
  }

  PhAudioInstruction op;
  op.op = node.expressionOp();
  op.result = result;
  op.immediate = node.immediate();
  op.a = operands[0];
  op.b = operands[1];
  op.c = operands[2];
  if (const int size = phAudioOpMemory(op.op); size > 0)
    op.index = remember(program, node, size);
  if (op.op == PhAudioOp::Noise)
    op.seed = program.memories.back().key;
  if (isOfRows(op.op)) {
    op.index = -1;
    if (auto rows = node.rows()) {
      const auto known = std::ranges::find(program.tables, rows);
      op.index = static_cast<int>(known - program.tables.begin());
      if (known == program.tables.end())
        program.tables.push_back(std::move(rows));
    }
  }
  body.push_back(op);
}

PhSignalExpressionBuild compile(const PhGraphContainer &container,
                                const Edge &edge, int inputChannels,
                                int outputChannels) {
  PhSignalExpressionBuild build;
  PhAudioExpressionProgram &program = build.program;
  program.perChannel = edge.perChannel;

  std::vector<PhSignalExpressionNode *> nodes;
  for (PhGraphNode *node : container.nodes()) {
    auto *signal = dynamic_cast<PhSignalGraphNode *>(node);
    if (!signal || signal->signalRole() != PhSignalRole::Processor)
      continue;
    auto *expression = dynamic_cast<PhSignalExpressionNode *>(node);
    if (!expression) {
      // A block processor has state measured in blocks and no meaning inside a
      // loop that runs per sample. Saying so beats folding it away.
      build.error = std::format(
          "\"{}\" is not a per-sample operator, so this group cannot be folded",
          node->name());
      return build;
    }
    nodes.push_back(expression);
  }

  // What feeds each signal input port, resolved once.
  std::map<const PhGraphPort *, const void *> feeders;
  for (PhGraphConnection *conn : container.connections()) {
    const PhGraphPort *from = conn ? conn->fromPort() : nullptr;
    const PhGraphPort *to = conn ? conn->toPort() : nullptr;
    if (isSignalPort(from) && isSignalPort(to))
      feeders[to] = sourceOf(from);
  }

  // One register per thing that gives a value, allocated in document order so a
  // program is the same every time it is built.
  std::map<const void *, int> registerOf;
  const auto allocate = [&](const void *source) {
    auto [it, added] = registerOf.emplace(source, program.registerCount);
    if (added)
      ++program.registerCount;
    return it->second;
  };

  std::vector<PhAudioInstruction> body;
  std::vector<PhAudioInstruction> tail; // delay writes, after everything else
  std::set<const void *> ready;

  // The reads come first, all of them, so an operator can depend on a value
  // that will not exist until later this sample.
  for (const PhSignalExpressionNode *node : nodes) {
    if (node->expressionOp() != PhAudioOp::DelayRead)
      continue;
    PhAudioInstruction read;
    read.op = PhAudioOp::DelayRead;
    read.result = allocate(node);
    read.size = std::max(1, node->delaySamples());
    read.index = remember(program, *node, read.size);
    body.push_back(read);
    ready.insert(node);

    // Whatever feeds it, kept for later. Emitted last, which is what makes the
    // delay exactly as long as it says rather than a sample longer depending
    // on where its operand landed in the order.
    PhAudioInstruction write = read;
    write.op = PhAudioOp::DelayWrite;
    write.a = -1;
    if (const auto it = feeders.find(signalInputOf(node)); it != feeders.end())
      write.a = allocate(it->second);
    tail.push_back(write);
  }

  // Inputs next: they are sources, and nothing they depend on exists.
  for (const auto &[source, index] : edge.inputs) {
    PhAudioInstruction in;
    in.op = PhAudioOp::Input;
    in.result = allocate(source);
    in.index = edge.perChannel || index < inputChannels ? index : -1;
    body.push_back(in);
    ready.insert(source);
  }

  // Then the operators, in dependency order. A delay is already emitted, so a
  // cycle that passes through one is not a cycle any more -- which is exactly
  // what a delay is for.
  std::vector<const PhSignalExpressionNode *> pending;
  for (const PhSignalExpressionNode *node : nodes)
    if (node->expressionOp() != PhAudioOp::DelayRead)
      pending.push_back(node);
  // What writes rows comes as late as it can: whatever does not wait for what
  // it gives reads them as they were a sample ago, wherever it is in the patch.
  std::ranges::stable_partition(pending,
                                [](const PhSignalExpressionNode *node) {
                                  return !isWriting(node->expressionOp());
                                });

  while (!pending.empty()) {
    bool progressed = false;
    for (size_t i = 0; i < pending.size(); ++i) {
      const PhSignalExpressionNode *node = pending[i];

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
      const int result = allocate(node);
      emit(program, body, *node, std::move(operands), result);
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

  for (size_t i = 0; i < edge.outputs.size(); ++i) {
    PhAudioInstruction out;
    out.op = PhAudioOp::Output;
    out.index = edge.perChannel || static_cast<int>(i) < outputChannels
                    ? static_cast<int>(i)
                    : -1;
    out.a = -1;
    if (const auto it = feeders.find(edge.outputs[i]); it != feeders.end())
      if (const auto from = registerOf.find(it->second);
          from != registerOf.end())
        out.a = from->second;
    body.push_back(out);
  }

  program.instructions = std::move(body);
  program.instructions.insert(program.instructions.end(), tail.begin(),
                              tail.end());
  return build;
}

} // namespace

PhSignalExpressionBuild
phCompileSignalExpressions(const PhGraphContainer &container, int inputChannels,
                           int outputChannels) {
  // The same two nodes mean the same thing here as at the top level -- where
  // audio comes in and where it goes -- so a person wiring the inside of a
  // group is not learning a second vocabulary.
  Edge edge;
  for (PhGraphNode *node : container.nodes()) {
    auto *signal = dynamic_cast<PhSignalGraphNode *>(node);
    if (!signal)
      continue;
    if (signal->signalRole() == PhSignalRole::DeviceInput)
      edge.inputs.emplace_back(signal, static_cast<int>(edge.inputs.size()));
    else if (signal->signalRole() == PhSignalRole::DeviceOutput)
      edge.outputs.push_back(signalInputOf(signal));
  }
  PhSignalExpressionBuild build =
      compile(container, edge, inputChannels, outputChannels);
  if (build.error.empty() && edge.outputs.empty())
    build.error = "nothing in this group says where its audio goes";
  return build;
}

PhSignalExpressionBuild phCompileSignalExpressions(const PhContainerNode &group,
                                                   int inputChannels,
                                                   int outputChannels) {
  Edge edge;
  edge.perChannel = true;
  for (PhGraphNode *node : group.container().nodes())
    if (auto *signal = dynamic_cast<PhSignalGraphNode *>(node);
        signal && signal->signalRole() == PhSignalRole::DeviceOutput)
      return phCompileSignalExpressions(group.container(), inputChannels,
                                        outputChannels);

  // In the order of the group's pins, which is how the chain counts them.
  const auto insideOf = [&](const PhGraphPort *pin) -> const PhGraphPort * {
    const PhGraphInterfaceSlot *slot = group.slotForPort(pin->id());
    return slot ? group.proxyPort(*slot) : nullptr;
  };
  int index = 0;
  for (PhGraphPort *pin : group.inputs())
    if (isSignalPort(pin)) {
      if (const PhGraphPort *inside = insideOf(pin))
        edge.inputs.emplace_back(sourceOf(inside), index);
      ++index;
    }
  // An Audio Mix Input in it is one of those pins, in turn.
  index = 0;
  for (PhGraphNode *node : group.container().nodes())
    if (auto *signal = dynamic_cast<PhSignalGraphNode *>(node);
        signal && signal->signalRole() == PhSignalRole::DeviceInput)
      edge.inputs.emplace_back(signal, index++);
  for (PhGraphPort *pin : group.outputs())
    if (isSignalPort(pin))
      edge.outputs.push_back(insideOf(pin));
  return compile(group.container(), edge, inputChannels, outputChannels);
}

PhAudioExpressionProgram
phSignalOperatorProgram(const PhSignalExpressionNode &node) {
  PhAudioExpressionProgram program;
  program.perChannel = true;
  std::vector<PhAudioInstruction> &body = program.instructions;

  PhAudioInstruction out;
  out.op = PhAudioOp::Output;
  out.index = 0;
  out.a = program.registerCount++;

  std::vector<int> operands;
  for (PhGraphPort *port : node.inputs())
    if (isSignalPort(port)) {
      PhAudioInstruction in;
      in.op = PhAudioOp::Input;
      in.index = static_cast<int>(operands.size());
      in.immediate = node.unwired(in.index);
      in.result = program.registerCount++;
      operands.push_back(in.result);
      body.push_back(in);
    }

  if (node.expressionOp() == PhAudioOp::DelayRead) {
    PhAudioInstruction read;
    read.op = PhAudioOp::DelayRead;
    read.size = std::max(1, node.delaySamples());
    read.index = remember(program, node, read.size);
    read.result = out.a;
    PhAudioInstruction write = read;
    write.op = PhAudioOp::DelayWrite;
    write.a = operands.empty() ? -1 : operands.front();
    body.push_back(read);
    body.push_back(write);
  } else {
    emit(program, body, node, std::move(operands), out.a);
  }
  body.push_back(out);
  return program;
}
