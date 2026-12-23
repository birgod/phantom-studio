#include "graph/nodes/signal/PhSignalPiecesNodes.hpp"

#include "audio/dsp/PhAudioChance.hpp"
#include "audio/dsp/PhAudioMath.hpp"
#include "audio/dsp/PhAudioRamp.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <utility>
#include <vector>

namespace {

float numberAt(const float *channel, int frame) {
  return channel && std::isfinite(channel[frame]) ? channel[frame] : 0.0f;
}

// ── Values one after another ────────────────────────────────────────────────

class HoldStepsProcessor : public PhAudioProcessor {
private:
  static constexpr int kMost = PhSignalHoldStepsNode::kMost;

  struct Steps {
    std::vector<float> kept = std::vector<float>(kMost, 0.0f); // round
    std::vector<uint16_t> bag = std::vector<uint16_t>(kMost, 0);
    int left = 0;  // in the bag
    int count = 0; // how many there are
    int64_t written = 0;
    int at = -1; // the one that is given, the oldest being 0
    float value = 0.0f;
    bool wroteBefore = false;
    bool wentBefore = false;
    PhAudioChance chance;

    float step(int index) const {
      return kept[static_cast<size_t>((written - count + index) % kMost)];
    }
  };
  std::vector<Steps> _steps; // of each channel
  std::shared_ptr<const std::atomic<uint32_t>> _resets;
  uint32_t _seen;
  int _seed;

  static void write(Steps &s, float value, int size) {
    s.kept[static_cast<size_t>(s.written % kMost)] = value;
    ++s.written;
    // Full, the oldest is gone and all the others are one nearer to it.
    if (s.count >= size)
      s.at = std::max(-1, s.at - 1 - (s.count - size));
    s.count = std::min(s.count + 1, size);
  }

  static int another(Steps &s, PhSignalStepOrder order) {
    switch (order) {
    case PhSignalStepOrder::Forward:
      return (s.at + 1) % s.count;
    case PhSignalStepOrder::Backward:
      return s.at > 0 ? s.at - 1 : s.count - 1;
    case PhSignalStepOrder::Random:
      return s.chance.of(s.count);
    case PhSignalStepOrder::Shuffle:
      break;
    }
    for (;;) {
      if (s.left == 0) {
        s.left = s.count;
        std::iota(s.bag.begin(), s.bag.begin() + s.count, uint16_t{0});
      }
      const auto drawn = static_cast<size_t>(s.chance.of(s.left));
      const int index =
          std::exchange(s.bag[drawn], s.bag[static_cast<size_t>(--s.left)]);
      if (index < s.count) // there may be fewer than when they were put in
        return index;
    }
  }

  static void clear(Steps &s) {
    s.left = s.count = 0;
    s.at = -1;
    s.value = 0.0f;
  }

public:
  HoldStepsProcessor(std::shared_ptr<const std::atomic<uint32_t>> resets,
                     int seed)
      : _resets(std::move(resets)), _seen(_resets->load()), _seed(seed) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _steps.assign(static_cast<size_t>(std::max(0, setup.outputChannels)), {});
    for (size_t c = 0; c < _steps.size(); ++c)
      _steps[c].chance = PhAudioChance(static_cast<uint32_t>(_seed), c,
                                       static_cast<uint64_t>(setup.voice));
  }
  void reset() override { std::ranges::for_each(_steps, clear); }
  void takeOver(PhAudioProcessor &previous) override {
    if (auto *from = dynamic_cast<HoldStepsProcessor *>(&previous);
        from && from->_steps.size() == _steps.size()) {
      _seen = from->_seen;
      _steps.swap(from->_steps);
      if (from->_seed != _seed)
        for (size_t c = 0; c < _steps.size(); ++c)
          std::swap(_steps[c].chance, from->_steps[c].chance);
    }
  }

  void process(const PhAudioProcessBlock &block) override {
    if (const uint32_t now = _resets->load(std::memory_order_acquire);
        now != _seen) {
      _seen = now;
      std::ranges::for_each(_steps, clear);
    }
    const PhAudioPort in = block.inputPort(0);
    const PhAudioPort writes = block.inputPort(1);
    const PhAudioPort nexts = block.inputPort(2);
    const PhAudioPort places = block.inputPort(3);
    const int size =
        std::clamp(static_cast<int>(phParameter(block, 0)), 1, kMost);
    const auto order =
        static_cast<PhSignalStepOrder>(static_cast<int>(phParameter(block, 1)));
    const bool smooth = phParameter(block, 2) != 0.0f;

    const int channels =
        std::min(block.outputChannels, static_cast<int>(_steps.size()));
    for (int c = 0; c < channels; ++c) {
      Steps &s = _steps[static_cast<size_t>(c)];
      const float *from = phPinChannel(block, in, c);
      const float *write = phPinChannel(block, writes, c);
      const float *next = phPinChannel(block, nexts, c);
      const float *place =
          places.connected ? phPinChannel(block, places, c) : nullptr;
      if (s.count > size) { // it was made smaller: the oldest go
        s.at = std::max(-1, s.at - (s.count - size));
        s.count = size;
      }
      for (int f = 0; f < block.frames; ++f) {
        const bool writesNow = numberAt(write, f) > 0.0f;
        if (writesNow && !s.wroteBefore) {
          HoldStepsProcessor::write(s, numberAt(from, f), size);
          // With nothing to tell it when, it is always at the newest.
          if (!nexts.connected)
            s.value = s.step(s.count - 1);
        }
        s.wroteBefore = writesNow;
        const bool goes = numberAt(next, f) > 0.0f;
        if (goes && !s.wentBefore && s.count > 0) {
          s.at = another(s, order);
          s.value = s.step(s.at);
        }
        s.wentBefore = goes;

        if (!place) {
          block.output[c][f] = s.value;
          continue;
        }
        const double across = std::clamp(numberAt(place, f), 0.0f, 1.0f);
        if (s.count == 0) {
          block.output[c][f] = 0.0f;
        } else if (smooth) {
          const double at = across * (s.count - 1);
          const int index = static_cast<int>(at);
          const float low = s.step(index);
          const float high = s.step(std::min(index + 1, s.count - 1));
          block.output[c][f] =
              static_cast<float>(low + (high - low) * (at - index));
        } else {
          block.output[c][f] =
              s.step(std::min(static_cast<int>(across * s.count), s.count - 1));
        }
      }
    }
  }
};

// ── Pieces in another order ─────────────────────────────────────────────────

struct Order {
  std::array<std::atomic<int>, PhSignalRearrangeNode::kMostPieces> pieces{};
  std::atomic<int> count{0};
};

class RearrangeProcessor : public PhAudioProcessor {
private:
  // What was heard during one ramp.
  struct Take {
    std::vector<std::vector<float>> channels;
    int64_t frames = 0; // as long as it was, of which there is room for some
    int next = -1;      // the one that came after it
  };
  // Three: one that is played, one that is taken, and the one before, which is
  // still being faded out as the next begins.
  std::array<Take, 3> _takes;
  int _taking = 0;
  int _playing = -1;
  int _before = 1;
  bool _whole = false; // whether the one that is taken began with a ramp

  struct Head {
    int take = -1; // -1: silence
    double at = 0.0;
    double step = 1.0;
  };
  Head _head;
  Head _old;
  static constexpr int kNowhere = -2;
  int _place = -1; // -1: another than it was
  int _piece = 0;
  double _fade = 0.0; // how much of the old one there is
  double _fadeStep = 1.0;

  std::shared_ptr<const Order> _order;
  double _seconds;
  int64_t _room = 0;
  int _sampleRate = 48000;
  PhAudioRamp _ramp;

  void clear() {
    for (Take &take : _takes) {
      take.frames = 0;
      take.next = -1;
    }
    _taking = 0;
    _playing = -1;
    _before = 1;
    _whole = false;
    _head = _old = {};
    _place = -1;
    _fade = 0.0;
    _ramp = PhAudioRamp(_sampleRate);
  }

  // What was heard at a frame, on into what came after it.
  float sample(int take, int64_t frame, size_t channel) const {
    frame = std::max<int64_t>(frame, 0);
    for (int hops = 0; hops < 2; ++hops) {
      const Take &from = _takes[static_cast<size_t>(take)];
      if (frame < from.frames)
        return frame < _room
                   ? from.channels[channel][static_cast<size_t>(frame)]
                   : 0.0f;
      if (from.next < 0)
        break;
      frame -= from.frames;
      take = from.next;
    }
    return 0.0f;
  }
  float read(const Head &head, size_t channel) const {
    if (head.take < 0)
      return 0.0f;
    const double whole = std::floor(head.at);
    const auto frame = static_cast<int64_t>(whole);
    const float low = sample(head.take, frame, channel);
    const float high = sample(head.take, frame + 1, channel);
    return static_cast<float>(low + (high - low) * (head.at - whole));
  }

  void beginTake(bool frozen) {
    if (_whole && !(frozen && _playing >= 0)) {
      const int free = _before;
      _before = _playing >= 0 ? _playing : 3 - free - _taking;
      _playing = _taking;
      _taking = free;
    }
    _whole = true;
    Take &taking = _takes[static_cast<size_t>(_taking)];
    taking.frames = 0;
    taking.next = -1;
    if (_playing >= 0) {
      _takes[static_cast<size_t>(_playing)].next = frozen ? _playing : _taking;
      if (!frozen && _before != _taking)
        _takes[static_cast<size_t>(_before)].next = _playing;
    }
    _place = -1; // the first piece of another take, whichever it is
  }

public:
  RearrangeProcessor(std::shared_ptr<const Order> order, double seconds)
      : _order(std::move(order)), _seconds(seconds) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    _room = std::max<int64_t>(1, std::llround(_seconds * _sampleRate));
    for (Take &take : _takes)
      take.channels.assign(
          static_cast<size_t>(std::max(0, setup.outputChannels)),
          std::vector<float>(static_cast<size_t>(_room), 0.0f));
    clear();
  }
  void reset() override { clear(); }
  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<RearrangeProcessor *>(&previous);
    if (!from || from->_room != _room ||
        from->_takes[0].channels.size() != _takes[0].channels.size())
      return;
    _takes.swap(from->_takes);
    _taking = from->_taking;
    _playing = from->_playing;
    _before = from->_before;
    _whole = from->_whole;
    _head = from->_head;
    _old = from->_old;
    _place = from->_place;
    _piece = from->_piece;
    _fade = from->_fade;
    _fadeStep = from->_fadeStep;
    _ramp = from->_ramp;
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    const PhAudioPort ramps = block.inputPort(1);
    const float *ramp =
        ramps.connected ? phPinChannel(block, ramps, 0) : nullptr;
    const int pieces = std::clamp(static_cast<int>(phParameter(block, 0)), 1,
                                  PhSignalRearrangeNode::kMostPieces);
    const double fade = phParameter(block, 1) * _sampleRate;
    const bool frozen = phParameter(block, 2) != 0.0f;
    const int listed = _order->count.load(std::memory_order_acquire);
    const auto channels = std::min(static_cast<size_t>(block.outputChannels),
                                   _takes[0].channels.size());

    for (int f = 0; f < block.frames; ++f) {
      const double x = std::clamp(numberAt(ramp, f), 0.0f, 1.0f);
      if (_ramp.next(x))
        beginTake(frozen);
      const bool rests = _ramp.isResting();
      if (Take &taking = _takes[static_cast<size_t>(_taking)]; !rests) {
        if (taking.frames < _room)
          for (size_t c = 0; c < channels; ++c)
            taking.channels[c][static_cast<size_t>(taking.frames)] =
                numberAt(phPinChannel(block, in, static_cast<int>(c)), f);
        ++taking.frames;
      }

      if (_playing >= 0) {
        const auto length =
            static_cast<double>(_takes[static_cast<size_t>(_playing)].frames);
        const double across = x * pieces;
        const int place = std::min(static_cast<int>(across), pieces - 1);
        // Between two ramps there is nothing to play.
        const bool changes = (rests ? kNowhere : place) != _place;
        if (changes) {
          _place = rests ? kNowhere : place;
          _piece =
              rests ? 0
              : listed > 0
                  ? _order->pieces[static_cast<size_t>(place % listed)].load(
                        std::memory_order_relaxed)
                  : place + 1;
          _old = _head;
          _old.at += _old.step;
          _head = {.take = _piece != 0 ? _playing : -1};
          // Done with before the next piece, or that would cut it off.
          const double lasts = std::min(fade, length / pieces);
          _fade = lasts >= 1.0 ? 1.0 : 0.0;
          _fadeStep = lasts >= 1.0 ? 1.0 / lasts : 1.0;
        }
        if (_piece != 0) {
          const int which = (std::abs(_piece) - 1) % pieces;
          const double part = across - place;
          const double at = _piece > 0
                                ? (which + part) * length / pieces
                                : (which + 1 - part) * length / pieces - 1.0;
          // As far as it went since the last sample, for when it goes on alone.
          _head.step = !changes ? at - _head.at : _piece > 0 ? 1.0 : -1.0;
          _head.at = at;
        }
      }

      for (size_t c = 0; c < channels; ++c) {
        double value = read(_head, c);
        if (_fade > 0.0)
          value += (read(_old, c) - value) * _fade;
        block.output[c][f] = static_cast<float>(value);
      }
      if (_fade > 0.0) {
        _fade = std::max(0.0, _fade - _fadeStep);
        _old.at += _old.step;
      }
    }
  }
};

} // namespace

// --- Hold Steps --------------------------------------------------------------

struct PhSignalHoldStepsNode::Impl {
  std::shared_ptr<std::atomic<uint32_t>> resets =
      std::make_shared<std::atomic<uint32_t>>(0);
};

PhSignalHoldStepsNode::PhSignalHoldStepsNode()
    : PhSignalSettingsNode("Hold Steps", {8.0f, 0.0f, 0.0f}),
      _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("reset");
  addSignalInput("in");
  addSignalInput("write");
  addSignalInput("next");
  addSignalInput("at");
  addSignalOutput("out");
}
PhSignalHoldStepsNode::~PhSignalHoldStepsNode() = default;

void PhSignalHoldStepsNode::setSeed(int seed) {
  if (_seed == seed)
    return;
  _seed = seed;
  notifyPropertyChanged("seed");
}
void PhSignalHoldStepsNode::process() {
  _impl->resets->fetch_add(1, std::memory_order_release);
}
std::unique_ptr<PhAudioProcessor>
PhSignalHoldStepsNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<HoldStepsProcessor>(_impl->resets, _seed);
}
int PhSignalHoldStepsNode::outputPortChannels(int, std::span<const int> inputs,
                                              int) const {
  return inputs.empty() ? 1 : std::max(1, std::ranges::max(inputs));
}
uint64_t PhSignalHoldStepsNode::processorSignature() const {
  return static_cast<uint32_t>(_seed);
}

// --- Rearrange ---------------------------------------------------------------

struct PhSignalRearrangeNode::Impl {
  std::vector<int> order;
  std::shared_ptr<Order> published = std::make_shared<Order>();
};

PhSignalRearrangeNode::PhSignalRearrangeNode()
    : PhSignalSettingsNode("Rearrange", {8.0f, 0.005f, 0.0f}),
      _impl(std::make_unique<Impl>()) {
  addSignalInput("in");
  addSignalInput("ramp");
  addSignalOutput("out");
}
PhSignalRearrangeNode::~PhSignalRearrangeNode() = default;

const std::vector<int> &PhSignalRearrangeNode::order() const {
  return _impl->order;
}
void PhSignalRearrangeNode::setOrder(const std::vector<int> &pieces) {
  std::vector<int> kept = pieces;
  kept.resize(std::min(kept.size(), static_cast<size_t>(kMostPieces)));
  for (int &piece : kept)
    piece = std::clamp(piece, -kMostPieces, kMostPieces);
  if (_impl->order == kept)
    return;
  _impl->order = std::move(kept);
  // One of them may be read before the others are: it is heard a piece sooner.
  for (size_t i = 0; i < _impl->order.size(); ++i)
    _impl->published->pieces[i].store(_impl->order[i],
                                      std::memory_order_relaxed);
  _impl->published->count.store(static_cast<int>(_impl->order.size()),
                                std::memory_order_release);
  notifyPropertyChanged("order");
}

void PhSignalRearrangeNode::setLongest(float seconds) {
  if (!std::isfinite(seconds))
    return;
  seconds = std::clamp(seconds, 0.1f, 60.0f);
  if (_longest == seconds)
    return;
  _longest = seconds;
  notifyPropertyChanged("longest");
}
std::unique_ptr<PhAudioProcessor>
PhSignalRearrangeNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<RearrangeProcessor>(_impl->published, _longest);
}
uint64_t PhSignalRearrangeNode::processorSignature() const {
  return std::bit_cast<uint32_t>(_longest);
}

PH_REGISTRATION {
  PhEnum<PhSignalStepOrder>("SignalStepOrder")
      .module("Graph")
      .value("Forward", PhSignalStepOrder::Forward)
      .value("Backward", PhSignalStepOrder::Backward)
      .value("Random", PhSignalStepOrder::Random)
      .value("Shuffle", PhSignalStepOrder::Shuffle);

  using H = PhSignalHoldStepsNode;
  PhType<H>("SignalHoldStepsNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Label, "Hold Steps")
      .typeMeta(PhMeta::Description,
                "Remembers what a signal is each time write rises above 0, and "
                "goes on to another of them each time next does. With a signal "
                "at at it is read there, from 0 for the oldest to 1. A pulse "
                "at reset forgets them.")
      .property("size", &H::size, &H::setSize)
      .meta(PhMeta::Description,
            "How many it remembers. The oldest goes when another comes.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, H::kMost)
      .property("order", &H::order, &H::setOrder)
      .meta(PhMeta::Description,
            "Which one is next. Shuffle gives each once before any comes "
            "again.")
      .property("smooth", &H::smooth, &H::setSmooth)
      .meta(PhMeta::Description,
            "Goes evenly from one to the next, when read by at.")
      .property("seed", &H::seed, &H::setSeed)
      .meta(PhMeta::Description, "Another number, another chance.");

  using R = PhSignalRearrangeNode;
  PhType<R>("SignalRearrangeNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Label, "Rearrange")
      .typeMeta(PhMeta::Description,
                "Cuts what is heard during a ramp, such as a Phasor's, into "
                "pieces and plays them in another order during the next. It is "
                "as much later as the ramp is long.")
      .property("pieces", &R::pieces, &R::setPieces)
      .meta(PhMeta::Description, "Into how many it is cut.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, R::kMostPieces)
      .property("order", &R::order, &R::setOrder)
      .meta(PhMeta::Description,
            "Which piece is played in each place: 1 is the first, -1 the first "
            "backwards, and 0 is silence. A shorter list is gone through "
            "again.")
      .property("fade", &R::fade, &R::setFade)
      .meta(PhMeta::Description,
            "How long one goes over into the next, so that nothing clicks.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 0.1)
      .meta(PhMeta::Step, 0.001)
      .property("freeze", &R::freeze, &R::setFreeze)
      .meta(PhMeta::Description, "Goes on with the pieces it has.")
      .property("longest", &R::longest, &R::setLongest)
      .meta(PhMeta::Description,
            "How long a ramp there is room for. What comes after that is "
            "silence.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.1)
      .meta(PhMeta::Max, 60.0);
}
