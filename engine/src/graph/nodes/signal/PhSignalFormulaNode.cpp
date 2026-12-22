#include "graph/nodes/signal/PhSignalFormulaNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "math/PhExpression.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <vector>

namespace {

enum class Own { None, Last, Time, SampleRate };

Own ownNamed(const std::string &name) {
  return name == "last"         ? Own::Last
         : name == "time"       ? Own::Time
         : name == "sampleRate" ? Own::SampleRate
                                : Own::None;
}

class FormulaProcessor : public PhAudioProcessor {
private:
  PhExpression _expression;
  // For each of its names, the input it is, or what the node knows itself.
  struct Name {
    Own own = Own::None;
    int input = 0;
  };
  std::vector<Name> _names;
  std::vector<double> _given;
  std::vector<double> _room;
  std::vector<double> _last; // of each channel
  uint64_t _frame = 0;
  int _sampleRate = 48000;

public:
  explicit FormulaProcessor(const PhExpression &expression)
      : _expression(expression) {
    int input = 0;
    for (const std::string &name : _expression.names()) {
      const Own own = ownNamed(name);
      _names.push_back({own, own == Own::None ? input++ : 0});
    }
    _given.resize(_names.size());
    _room.resize(_expression.numbersNeeded().value_or(0));
  }

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    _last.assign(static_cast<size_t>(std::max(0, setup.outputChannels)), 0.0);
    _frame = 0;
  }

  void reset() override {
    std::ranges::fill(_last, 0.0);
    _frame = 0;
  }

  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<FormulaProcessor *>(&previous);
    if (!from || from->_last.size() != _last.size())
      return;
    _last.swap(from->_last);
    _frame = from->_frame;
  }

  void process(const PhAudioProcessBlock &block) override {
    const int channels =
        std::min(static_cast<int>(_last.size()), block.outputChannels);
    for (int c = 0; c < channels; ++c)
      for (int f = 0; f < block.frames; ++f) {
        for (size_t i = 0; i < _names.size(); ++i) {
          switch (_names[i].own) {
          case Own::Last:
            _given[i] = _last[c];
            break;
          case Own::Time:
            _given[i] = static_cast<double>(_frame + static_cast<uint64_t>(f)) /
                        _sampleRate;
            break;
          case Own::SampleRate:
            _given[i] = _sampleRate;
            break;
          case Own::None: {
            const float *from =
                phPinChannel(block, block.inputPort(_names[i].input), c);
            _given[i] = from ? from[f] : 0.0;
            break;
          }
          }
        }
        // Held to what a sound can be: one that runs away through `last` is
        // loud, but it can be brought back.
        const double value =
            _expression.evaluateNumbers(_given.data(), _room.data());
        _last[c] = std::isfinite(value) ? std::clamp(value, -1e6, 1e6) : 0.0;
        block.output[c][f] = static_cast<float>(_last[c]);
      }
    _frame += static_cast<uint64_t>(block.frames);
  }
};

} // namespace

struct PhSignalFormulaNode::Impl {
  explicit Impl(PhSignalFormulaNode *node) : status(node) {}

  std::string text = "in * 0.5";
  std::string heard; // the last text that could be read
  PhExpression expression;
  PhStatus status;
  // Inputs the formula no longer asks for, to come back with their wires when
  // it does again.
  std::map<std::string, std::shared_ptr<PhGraphPort>> formerPins;
};

PhSignalFormulaNode::PhSignalFormulaNode()
    : _impl(std::make_unique<Impl>(this)) {
  setName("Signal Expression");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalOutput("out");
  syncPins();
}

PhSignalFormulaNode::~PhSignalFormulaNode() = default;

const std::string &PhSignalFormulaNode::expression() const {
  return _impl->text;
}
void PhSignalFormulaNode::setExpression(const std::string &expression) {
  if (_impl->text == expression)
    return;
  _impl->text = expression;
  syncPins();
  notifyPropertyChanged("expression");
}

PhDiagnostic PhSignalFormulaNode::status() const { return _impl->status.get(); }

void PhSignalFormulaNode::syncPins() {
  const PhExpression read(_impl->text);
  std::string why;
  if (!read.numbersNeeded(&why)) {
    _impl->status.error(why);
    if (graph())
      return;
    // In no graph yet, it is being read from a file (PhGraphArchive), which
    // brings the pins it had after this: those of a new node would be there
    // too.
    for (PhGraphPort *port : inputs())
      if (port->drivesProperty().empty())
        removePort(port);
    _impl->heard.clear();
    _impl->expression = PhExpression();
    return;
  }
  _impl->status.ok("Ready");
  _impl->heard = _impl->text;
  _impl->expression = read;

  // All of them, to be put back in the order of the formula.
  for (PhGraphPort *port : inputs())
    if (port->drivesProperty().empty())
      _impl->formerPins[port->name()] = detachPort(port);
  for (const std::string &name : read.names()) {
    if (ownNamed(name) != Own::None)
      continue;
    if (auto former = _impl->formerPins.extract(name))
      addPort(std::move(former.mapped()));
    else
      addSignalInput(name);
  }
}

std::unique_ptr<PhAudioProcessor>
PhSignalFormulaNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<FormulaProcessor>(_impl->expression);
}

int PhSignalFormulaNode::outputPortChannels(int, std::span<const int> inputs,
                                            int) const {
  return inputs.empty() ? 1 : std::ranges::max(inputs);
}

uint64_t PhSignalFormulaNode::processorSignature() const {
  return std::hash<std::string>{}(_impl->heard);
}

PH_REGISTRATION {
  PhType<PhSignalFormulaNode>("SignalFormulaNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "A formula worked out for every sample, such as tanh(in * 4). "
                "Every name in it becomes a signal input.")
      .property("expression", &PhSignalFormulaNode::expression,
                &PhSignalFormulaNode::setExpression)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "As in the Expression node, for single numbers. last is what it "
            "gave a sample ago, so last + (in - last) * 0.1 is a low-pass "
            "filter. time is the seconds it has been running, and sampleRate "
            "the samples in one.")
      .readOnlyProperty("status", &PhSignalFormulaNode::status)
      .meta(PhMeta::Description, "Whether it can be worked out as it is.");
}
