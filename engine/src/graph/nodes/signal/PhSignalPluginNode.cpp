#include "graph/nodes/signal/PhSignalPluginNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "audio/dsp/PhAudioWait.hpp"
#include "audio/plugin/PhAudioPluginInstance.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/audio/PhAudioPluginResource.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <map>
#include <ranges>
#include <utility>
#include <vector>

namespace {

using Answer = PhAudioPluginInstance::Answer;

// Between the node and its processors: who they play for, and what came of it.
struct Desk {
  std::atomic<Answer> answer{Answer::NotReady};
  std::atomic<bool> inVoices{false};
};

// A pin beyond the first, and what of the plugin comes out there.
struct Further {
  int first = -1; // of the channels the plugin makes; -1 when it has none such
  int channels = 1;
};

class PluginProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<PhAudioPluginInstance> _plugin;
  std::shared_ptr<Desk> _desk;
  PhAudioPluginShape _shape;
  std::vector<Further> _further;
  int _sampleRate = 48000;
  bool _allowed = true;

  // One channel after the other.
  std::vector<float> _made;
  std::vector<float> _silence;
  std::vector<const float *> _in;
  std::vector<const float *> _side;
  std::vector<float *> _out;
  // What came in, as late as what the plugin makes of it.
  PhAudioWait _wait;
  std::vector<float> _late;
  std::vector<const float *> _came;
  std::vector<float *> _dry;
  PhAudioGlide _mix;
  PhAudioGlide _volume;

  void route(std::vector<const float *> &to, const PhAudioProcessBlock &block,
             const PhAudioPort &from) const {
    for (size_t c = 0; c < to.size(); ++c) {
      const float *channel =
          from.connected ? phPinChannel(block, from, static_cast<int>(c))
                         : nullptr;
      to[c] = channel ? channel : _silence.data();
    }
  }

public:
  PluginProcessor(std::shared_ptr<PhAudioPluginInstance> plugin,
                  PhAudioPluginShape shape, std::vector<Further> further,
                  std::shared_ptr<Desk> desk)
      : _plugin(std::move(plugin)), _desk(std::move(desk)),
        _shape(std::move(shape)), _further(std::move(further)) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(setup.sampleRate, 1);
    // One plugin cannot be all the notes of a chord at once.
    _allowed = setup.voices <= 1;
    _desk->inVoices = !_allowed;
    const auto frames = static_cast<size_t>(std::max(setup.blockSize, 1));
    if (_plugin && _allowed)
      _plugin->want({_sampleRate, setup.blockSize});
    _silence.assign(frames, 0.0f);
    _in.assign(static_cast<size_t>(std::max(_shape.inputs, 0)), nullptr);
    _side.assign(static_cast<size_t>(std::max(_shape.sidechain, 0)), nullptr);
    // Room for the first output, and for those that have a pin.
    _out.assign(static_cast<size_t>(std::max(_shape.made(), 0)), nullptr);
    std::vector<size_t> heard;
    for (int c = 0; c < _shape.outputs; ++c)
      heard.push_back(static_cast<size_t>(c));
    int own = setup.outputChannels; // of the first pin
    for (const Further &each : _further) {
      own -= each.channels;
      for (int c = 0; each.first >= 0 && c < each.channels; ++c)
        heard.push_back(static_cast<size_t>(each.first + c));
    }
    _made.assign(frames * heard.size(), 0.0f);
    for (size_t i = 0; i < heard.size(); ++i)
      _out[heard[i]] = _made.data() + i * frames;
    const auto channels = static_cast<size_t>(std::max(own, 0));
    _wait.prepare(_plugin && _allowed ? _plugin->latency() : 0,
                  static_cast<int>(channels));
    _late.assign(frames * channels, 0.0f);
    _came.assign(channels, nullptr);
    _dry.resize(channels);
    for (size_t c = 0; c < channels; ++c)
      _dry[c] = _late.data() + c * frames;
    _mix.prepare(0.01, _sampleRate);
    _volume.prepare(0.01, _sampleRate);
  }

  void takeOver(PhAudioProcessor &previous) override {
    if (auto *from = dynamic_cast<PluginProcessor *>(&previous)) {
      _wait.takeOver(from->_wait);
      _mix.takeOver(from->_mix);
      _volume.takeOver(from->_volume);
    }
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    Answer answer = Answer::NotReady;
    if (_plugin && _allowed) {
      route(_in, block, in);
      route(_side, block, block.inputPort(1));
      std::ranges::fill(_made, 0.0f);
      PhAudioPluginBlock to;
      to.input = _in.data();
      to.sidechain = _side.data();
      to.output = _out.data();
      to.inputs = _shape.inputs;
      to.sidechains = _shape.sidechain;
      to.outputs = static_cast<int>(_out.size());
      to.frames = block.frames;
      to.notes = &block.eventsIn();
      to.played = block.eventsOut();
      to.transport = block.transport;
      to.sampleRate = _sampleRate;
      answer = _plugin->process(_desk.get(), to);
    }
    _desk->answer.store(answer, std::memory_order_relaxed);

    _mix.setTarget(phParameter(block, 0));
    _volume.setTarget(phDecibelsToGain(phParameter(block, 1)));
    // An effect that cannot be had lets the sound by; an instrument has none.
    const bool ran = answer == Answer::Played;
    const bool played = ran && _shape.outputs > 0;
    const PhAudioPort out = block.outputPort(0);
    const int channels = std::min(out.channels, static_cast<int>(_dry.size()));
    for (int c = 0; c < channels; ++c)
      _came[static_cast<size_t>(c)] =
          in.connected ? phPinChannel(block, in, c) : nullptr;
    _wait.process(_came.data(), _dry.data(), block.frames);
    for (int f = 0; f < block.frames; ++f) {
      const float turned = ran ? static_cast<float>(_mix.next()) : 0.0f;
      const float mix = played ? turned : 0.0f;
      const auto volume = static_cast<float>(_volume.next());
      for (int c = 0; c < channels; ++c) {
        // One made in fewer channels than are asked for.
        const float wet =
            played ? _out[static_cast<size_t>(c % _shape.outputs)][f] : 0.0f;
        const float dry = _dry[static_cast<size_t>(c)][f];
        block.output[out.first + c][f] =
            volume * (wet * mix + dry * (1.0f - mix));
      }
      for (size_t i = 0; i < _further.size(); ++i) {
        const Further &each = _further[i];
        const PhAudioPort to = block.outputPort(static_cast<int>(i) + 1);
        for (int c = 0; c < to.channels; ++c)
          block.output[to.first + c][f] =
              ran && each.first >= 0
                  ? volume * turned *
                        _out[static_cast<size_t>(each.first +
                                                 c % each.channels)][f]
                  : 0.0f;
      }
    }
  }
};

bool isOwn(const std::string &pin) {
  return pin == "in" || pin == "sidechain" || pin == "notes";
}
bool isOwnOutput(const std::string &pin) {
  return pin == "out" || pin == "played";
}

std::vector<std::string> eachOnce(const std::vector<std::string> &names) {
  std::vector<std::string> once;
  for (const std::string &name : names)
    if (!name.empty() && std::ranges::find(once, name) == once.end())
      once.push_back(name);
  return once;
}

} // namespace

struct PhSignalPluginNode::Impl {
  PhRef<PhAudioPluginResource> plugin;
  std::vector<std::string> knobs;
  std::vector<std::string> outputs; // beyond the first
  std::map<std::string, std::shared_ptr<PhGraphPort>> formerPins;
  std::map<std::string, std::shared_ptr<PhGraphPort>> formerOutputs;
  // What each pin last turned its knob to, and of which plugin: a wire whose
  // value rests leaves the knob to whoever turns it by hand.
  std::map<std::string, uint64_t> revisions;
  const void *turned = nullptr;
  std::shared_ptr<Desk> desk = std::make_shared<Desk>();

  std::shared_ptr<PhAudioPluginInstance> instance() const {
    const auto *resource = plugin.get();
    auto held = resource ? resource->instance() : nullptr;
    return held && !held->isGone() ? held : nullptr;
  }
  // By pin, in the order the pins have.
  static std::vector<Further> furtherOf(const PhSignalPluginNode &node,
                                        const PhAudioPluginShape &shape) {
    std::vector<Further> found;
    for (const PhGraphPort *port : node.outputs()) {
      if (isOwnOutput(port->name()) || port->dataType() != "signal")
        continue;
      Further further;
      int first = shape.outputs;
      for (const PhAudioPluginOutput &each : shape.further) {
        if (each.name == port->name())
          further = {first, each.channels};
        first += each.channels;
      }
      found.push_back(further);
    }
    return found;
  }
};

PhSignalPluginNode::PhSignalPluginNode()
    : PhSignalSettingsNode("Audio Plugin", {1.0f, 0.0f}),
      _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addSignalInput("in");
  addSignalInput("sidechain");
  addEventInput("notes");
  addSignalOutput("out");
  addEventOutput("played");
}

PhSignalPluginNode::~PhSignalPluginNode() = default;

PhRef<PhAudioPluginResource> PhSignalPluginNode::plugin() const {
  return _impl->plugin.shared();
}
void PhSignalPluginNode::setPlugin(PhRef<PhAudioPluginResource> plugin) {
  if (_impl->plugin.shared() == plugin.shared())
    return;
  _impl->plugin = plugin.shared();
  notifyPropertyChanged("plugin");
}

// ── Knobs ────────────────────────────────────────────────────────────────────

std::vector<std::string> PhSignalPluginNode::knobs() const {
  return _impl->knobs;
}

void PhSignalPluginNode::setKnobs(const std::vector<std::string> &knobs) {
  std::vector<std::string> wanted = eachOnce(knobs);
  if (_impl->knobs == wanted)
    return;
  // All of them, to be put back in the order they are named; the wires with
  // them.
  for (const std::string &knob : _impl->knobs)
    if (PhGraphPort *port = findInput(knob); port && !isOwn(knob))
      _impl->formerPins[knob] = detachPort(port);
  _impl->knobs = std::move(wanted);
  for (const std::string &knob : _impl->knobs) {
    if (findInput(knob))
      continue; // one of the node's own, or read from a file with it
    if (auto former = _impl->formerPins.extract(knob))
      addPort(std::move(former.mapped()));
    else
      addDataInput(knob, "number");
  }
  notifyPropertyChanged("knobs");
}

void PhSignalPluginNode::setAddKnob(const std::string &knob) {
  std::vector<std::string> more = _impl->knobs;
  more.push_back(knob);
  setKnobs(more);
}

std::string PhSignalPluginNode::knobOptions() const {
  const auto *resource = _impl->plugin.get();
  return resource ? resource->parameterOptions() : "";
}

// ── Outputs ──────────────────────────────────────────────────────────────────

std::vector<std::string> PhSignalPluginNode::moreOutputs() const {
  return _impl->outputs;
}

void PhSignalPluginNode::setMoreOutputs(
    const std::vector<std::string> &outputs) {
  std::vector<std::string> wanted = eachOnce(outputs);
  std::erase_if(wanted, isOwnOutput);
  if (_impl->outputs == wanted)
    return;
  // As the knobs.
  for (const std::string &output : _impl->outputs)
    if (PhGraphPort *port = findOutput(output))
      _impl->formerOutputs[output] = detachPort(port);
  _impl->outputs = std::move(wanted);
  for (const std::string &output : _impl->outputs) {
    if (findOutput(output))
      continue; // read from a file with it
    if (auto former = _impl->formerOutputs.extract(output))
      addPort(std::move(former.mapped()));
    else
      addSignalOutput(output);
  }
  notifyPropertyChanged("moreOutputs");
}

void PhSignalPluginNode::setAddOutput(const std::string &output) {
  std::vector<std::string> more = _impl->outputs;
  more.push_back(output);
  setMoreOutputs(more);
}

std::string PhSignalPluginNode::outputOptions() const {
  std::string text;
  if (const auto plugin = _impl->instance())
    for (const PhAudioPluginOutput &each : plugin->shape().further)
      text += (text.empty() ? "" : "\n") + each.name;
  return text;
}

void PhSignalPluginNode::process() {
  const auto plugin = _impl->instance();
  if (!plugin)
    return;
  if (std::exchange(_impl->turned, plugin.get()) != plugin.get())
    _impl->revisions.clear();
  for (const std::string &knob : _impl->knobs) {
    const PhGraphPort *port = findInput(knob);
    if (!port || isOwn(knob) || !port->value().isNumeric())
      continue;
    const auto [known, isNew] =
        _impl->revisions.try_emplace(knob, port->revision());
    if (!isNew &&
        std::exchange(known->second, port->revision()) == port->revision())
      continue;
    if (const auto index = plugin->find(knob))
      plugin->setValue(*index, port->value().toDouble(), false);
  }
}

// ── Sound ────────────────────────────────────────────────────────────────────

PhDiagnostic PhSignalPluginNode::status() const {
  const auto *resource = _impl->plugin.get();
  if (!resource)
    return PhDiagnostic::info("Choose the Audio Plugin asset to play.");
  const PhDiagnostic there = resource->status();
  const auto plugin = _impl->instance();
  if (!plugin)
    return there;
  if (_impl->desk->inVoices)
    return PhDiagnostic::warning(
        "A plugin plays chords by itself: it is not heard inside a Voices.");
  if (_impl->desk->answer == Answer::Taken)
    return PhDiagnostic::warning("Another node plays this asset. Each needs "
                                 "an Audio Plugin asset of its own.");
  for (const std::string &knob : _impl->knobs)
    if (!plugin->find(knob))
      return PhDiagnostic::warning("The plugin has no knob named \"" + knob +
                                   "\".");
  const PhAudioPluginShape shape = plugin->shape();
  for (const std::string &output : _impl->outputs)
    if (std::ranges::find(shape.further, output, &PhAudioPluginOutput::name) ==
        shape.further.end())
      return PhDiagnostic::warning("The plugin has no output named \"" +
                                   output + "\".");
  return there;
}

int PhSignalPluginNode::outputPortChannels(int output,
                                           std::span<const int> inputs,
                                           int) const {
  const auto plugin = _impl->instance();
  const PhAudioPluginShape shape =
      plugin ? plugin->shape() : PhAudioPluginShape{};
  if (output > 0) {
    const auto further = Impl::furtherOf(*this, shape);
    const auto at = static_cast<size_t>(output - 1);
    return at < further.size() ? further[at].channels : 1;
  }
  const int made = shape.outputs;
  return made > 0 ? made : std::max(1, inputs.empty() ? 1 : inputs.front());
}

int PhSignalPluginNode::latency(const PhAudioProcessSetup &setup) const {
  const auto plugin = _impl->instance();
  return plugin && _compensate && setup.voices <= 1 ? plugin->latency() : 0;
}

void PhSignalPluginNode::setCompensate(bool compensate) {
  if (_compensate == compensate)
    return;
  _compensate = compensate;
  notifyPropertyChanged("compensate");
}

// Another plugin, or one that has other channels or is later by now.
uint64_t PhSignalPluginNode::processorSignature() const {
  const auto plugin = _impl->instance();
  if (!plugin)
    return 0;
  const PhAudioPluginShape shape = plugin->shape();
  uint64_t late =
      static_cast<uint64_t>(plugin->latency()) * 2 + (_compensate ? 1 : 0);
  for (const Further &each : Impl::furtherOf(*this, shape))
    late = late * 1000033 +
           static_cast<uint64_t>((each.first + 1) * 257 + each.channels);
  return (std::bit_cast<uintptr_t>(plugin.get()) * 31 +
          static_cast<uint64_t>(shape.inputs * 10007 + shape.sidechain * 101 +
                                shape.outputs + shape.made() * 31)) *
             1000003 +
         late;
}

std::unique_ptr<PhAudioProcessor>
PhSignalPluginNode::createProcessor(const PhAudioProcessSetup &) const {
  auto plugin = _impl->instance();
  PhAudioPluginShape shape = plugin ? plugin->shape() : PhAudioPluginShape{};
  auto further = Impl::furtherOf(*this, shape);
  return std::make_unique<PluginProcessor>(std::move(plugin), std::move(shape),
                                           std::move(further), _impl->desk);
}

PH_REGISTRATION {
  using N = PhSignalPluginNode;
  PhType<N>("SignalPluginNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::Label, "Audio Plugin")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Plays a VST3, CLAP or Audio Unit plugin: an instrument by the "
                "notes that come in, an effect on the sound that does. The "
                "notes it plays itself come out at played.")
      .method("knobOptions", &N::knobOptions)
      .meta(PhMeta::ReadOnly)
      .method("outputOptions", &N::outputOptions)
      .meta(PhMeta::ReadOnly)
      .property("plugin", &N::plugin, &N::setPlugin)
      .meta(PhMeta::Description,
            "The Audio Plugin asset. One node plays it at a time.")
      .property("knobs", &N::knobs, &N::setKnobs)
      .meta(PhMeta::Description,
            "The names of the plugin's knobs that have a pin here. What is "
            "wired to one turns it, in the numbers the plugin counts in. That "
            "is not saved with the asset.")
      .property("addKnob", &N::addKnob, &N::setAddKnob)
      .meta(PhMeta::Transient)
      .meta(PhMeta::SavedAs, "knobs")
      .meta(PhMeta::OptionsMethod, "knobOptions")
      .meta(PhMeta::Description, "Choose a knob to give it a pin.")
      .property("moreOutputs", &N::moreOutputs, &N::setMoreOutputs)
      .meta(PhMeta::Description,
            "The names of the plugin's outputs beyond the first that have a "
            "pin here: the drums of a drum machine, each by itself. What the "
            "plugin sends to one without a pin is not heard.")
      .property("addOutput", &N::addOutput, &N::setAddOutput)
      .meta(PhMeta::Transient)
      .meta(PhMeta::SavedAs, "moreOutputs")
      .meta(PhMeta::OptionsMethod, "outputOptions")
      .meta(PhMeta::Description,
            "Choose a further output of the plugin to give it a pin.")
      .property("mix", &N::mix, &N::setMix)
      .meta(PhMeta::Description,
            "How much of what comes out is the plugin's; at 0, only what came "
            "in is heard.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("volume", &N::volume, &N::setVolume)
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -60.0)
      .meta(PhMeta::Max, 24.0)
      .meta(PhMeta::Step, 0.5)
      .property("compensate", &N::isCompensated, &N::setCompensate)
      .meta(PhMeta::Description,
            "Whether what is wired around the plugin waits for it, so that "
            "both are heard at once. Off, the rest of the patch is as quick "
            "as it can be, which is for playing by hand.")
      .readOnlyProperty("status", &N::status);
}
