#include "audio/dsp/PhAudioExpression.hpp"

#include "math/PhBits.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace {

// The first slot counts, and the number is what the count is scrambled to;
// `place` starts every node and every channel elsewhere. The
// others are the filter that colours it.
float noise(double *own, int color, uint64_t place) {
  uint64_t bits = static_cast<uint64_t>(own[0]) + place;
  own[0] = own[0] < 1e12 ? own[0] + 1.0 : 0.0;
  bits = (bits ^ (bits >> 30)) * 0xbf58476d1ce4e5b9ull;
  bits = (bits ^ (bits >> 27)) * 0x94d049bb133111ebull;
  bits ^= bits >> 31;
  const double white = static_cast<double>(bits >> 11) * 0x1.0p-52 - 1.0;

  if (color == 1) { // Paul Kellet's filter: 3 dB less each octave
    own[1] = 0.99886 * own[1] + white * 0.0555179;
    own[2] = 0.99332 * own[2] + white * 0.0750759;
    own[3] = 0.96900 * own[3] + white * 0.1538520;
    own[4] = 0.86650 * own[4] + white * 0.3104856;
    own[5] = 0.55000 * own[5] + white * 0.5329522;
    own[6] = -0.7616 * own[6] - white * 0.0168980;
    const double pink = own[1] + own[2] + own[3] + own[4] + own[5] + own[6] +
                        own[7] + white * 0.5362;
    own[7] = white * 0.115926;
    return static_cast<float>(std::clamp(pink * 0.11, -1.0, 1.0));
  }
  if (color == 2) { // 6 dB less each octave, leaking so that it stays around 0
    own[1] = (own[1] + white * 0.02) / 1.02;
    return static_cast<float>(std::clamp(own[1] * 3.5, -1.0, 1.0));
  }
  return static_cast<float>(white);
}

// Slots: where it is, where it goes, its step, and whether it has begun.
float glide(double *own, double target, double frames) {
  if (own[3] == 0.0 || frames < 1.0) {
    own[0] = target;
    own[1] = target;
    own[3] = 1.0;
    return static_cast<float>(target);
  }
  if (target != own[1]) {
    own[1] = target;
    own[2] = (target - own[0]) / frames;
  }
  const double next = own[0] + own[2];
  own[0] = (own[2] > 0.0) == (next < own[1]) && next != own[1] ? next : own[1];
  return static_cast<float>(own[0]);
}

} // namespace

struct PhAudioExpressionProcessor::Impl {
  PhAudioExpressionProgram program;
  std::vector<float> registers;
  // What was kept from last sample, one channel after the other. Double, or a
  // slow phasor would stand still.
  std::vector<double> memory;
  int voice = 0;
  int channels = 1; // how many times the program runs
  int sampleRate = 48000;
  uint64_t frame = 0; // where every delay is in its slots
  // The live values, and what they were a block ago.
  std::vector<float> live;
  std::vector<float> before;
  bool started = false;

  size_t slots() const {
    return static_cast<size_t>(std::max(0, program.memorySlotCount));
  }

  void readLive() {
    for (size_t i = 0; i < live.size(); ++i) {
      const float now =
          program.liveValues[i]
              ? program.liveValues[i]->load(std::memory_order_relaxed)
              : 0.0f;
      before[i] = started ? live[i] : now;
      live[i] = now;
    }
    started = true;
  }

  // The frames from `first` up to `end`.
  void run(const PhAudioProcessBlock &block, int channel, int first, int end);
};

PhAudioExpressionProcessor::PhAudioExpressionProcessor(
    PhAudioExpressionProgram program)
    : _impl(std::make_unique<Impl>()) {
  _impl->program = std::move(program);
}

PhAudioExpressionProcessor::~PhAudioExpressionProcessor() = default;

void PhAudioExpressionProcessor::prepare(const PhAudioProcessSetup &setup) {
  const PhAudioExpressionProgram &program = _impl->program;
  _impl->sampleRate = std::max(1, setup.sampleRate);
  _impl->voice = setup.voice;
  _impl->channels = 1;
  if (program.perChannel) {
    int pins = 0;
    for (const PhAudioInstruction &in : program.instructions)
      if (in.op == PhAudioOp::Output)
        pins = std::max(pins, in.index + 1);
    _impl->channels = std::max(1, setup.outputChannels / std::max(1, pins));
  }
  _impl->registers.assign(
      static_cast<size_t>(std::max(0, program.registerCount)), 0.0f);
  _impl->memory.assign(_impl->slots() * static_cast<size_t>(_impl->channels),
                       0.0);
  _impl->live.assign(program.liveValues.size(), 0.0f);
  _impl->before.assign(program.liveValues.size(), 0.0f);
  _impl->started = false;
}

void PhAudioExpressionProcessor::reset() {
  std::fill(_impl->registers.begin(), _impl->registers.end(), 0.0f);
  std::fill(_impl->memory.begin(), _impl->memory.end(), 0.0);
  _impl->started = false;
}

void PhAudioExpressionProcessor::takeOver(PhAudioProcessor &previous) {
  const auto *from = dynamic_cast<PhAudioExpressionProcessor *>(&previous);
  if (!from || from->_impl->channels != _impl->channels)
    return;
  const auto &memories = _impl->program.memories;
  const auto &old = from->_impl->program.memories;
  _impl->frame = from->_impl->frame;
  for (size_t i = 0; i < memories.size(); ++i) {
    // Mostly where it was: an edit adds or takes away one.
    const auto at = i < old.size() && old[i].key == memories[i].key
                        ? old.begin() + static_cast<std::ptrdiff_t>(i)
                        : std::ranges::find(old, memories[i].key,
                                            &PhAudioExpressionMemory::key);
    if (at == old.end() || at->size != memories[i].size)
      continue;
    for (int c = 0; c < _impl->channels; ++c)
      std::copy_n(from->_impl->memory.data() +
                      static_cast<size_t>(c) * from->_impl->slots() + at->first,
                  at->size,
                  _impl->memory.data() +
                      static_cast<size_t>(c) * _impl->slots() +
                      memories[i].first);
  }
}

void PhAudioExpressionProcessor::process(const PhAudioProcessBlock &block) {
  // An output nothing writes is silence, not whatever the bus last held.
  for (int c = 0; c < block.outputChannels; ++c)
    std::fill_n(block.output[c], block.frames, 0.0f);

  if (_impl->program.isEmpty() || _impl->registers.empty())
    return;
  _impl->readLive();
  if (_impl->program.tables.empty()) {
    for (int c = 0; c < _impl->channels; ++c)
      _impl->run(block, c, 0, block.frames);
  } else { // all channels may be at the same rows
    for (int f = 0; f < block.frames; ++f)
      for (int c = 0; c < _impl->channels; ++c)
        _impl->run(block, c, f, f + 1);
  }
  _impl->frame += static_cast<uint64_t>(block.frames);
}

void PhAudioExpressionProcessor::Impl::run(const PhAudioProcessBlock &block,
                                           int channel, int first, int end) {
  float *reg = registers.data();
  const int registerCount = static_cast<int>(registers.size());
  double *kept = memory.data() + static_cast<size_t>(channel) * slots();
  const int slotCount = static_cast<int>(slots());

  const auto read = [&](int r) {
    return (r >= 0 && r < registerCount) ? reg[r] : 0.0f;
  };
  const auto memoryOf = [&](const PhAudioInstruction &in) -> double * {
    return in.index >= 0 && in.index + phAudioOpMemory(in.op) <= slotCount
               ? kept + in.index
               : nullptr;
  };
  // Where a delay is this sample; -1 when the program names no such memory.
  const auto slotOf = [&](const PhAudioInstruction &in, uint64_t at) {
    if (in.size <= 0 || in.index < 0 || in.index + in.size > slotCount)
      return -1;
    return in.index +
           (in.size > 1 ? static_cast<int>(at % static_cast<uint64_t>(in.size))
                        : 0);
  };
  const auto tableOf = [&](const PhAudioInstruction &in) -> PhAudioTable * {
    return in.index >= 0 && in.index < static_cast<int>(program.tables.size())
               ? program.tables[static_cast<size_t>(in.index)].get()
               : nullptr;
  };
  const auto inputAt = [&](int index, int f, float otherwise) {
    if (program.perChannel) {
      const PhAudioPort pin = block.inputPort(index);
      if (!pin.connected)
        return otherwise;
      const int c = pin.channels == 1 ? 0 : channel;
      return c < pin.channels ? block.input[pin.first + c][f] : 0.0f;
    }
    return index >= 0 && index < block.inputChannels ? block.input[index][f]
                                                     : 0.0f;
  };

  for (int f = first; f < end; ++f) {
    const uint64_t at = frame + static_cast<uint64_t>(f);
    for (const PhAudioInstruction &in : program.instructions) {
      float value = 0.0f;

      switch (in.op) {
      case PhAudioOp::Constant:
        value = in.immediate;
        break;
      case PhAudioOp::Input:
        value = inputAt(in.index, f, in.immediate);
        break;
      case PhAudioOp::Param:
        if (in.index >= 0 && in.index < static_cast<int>(live.size())) {
          const auto i = static_cast<size_t>(in.index);
          value = before[i] + (live[i] - before[i]) *
                                  static_cast<float>(f + 1) /
                                  static_cast<float>(block.frames);
        } else {
          value = (block.params && in.index >= 0 && in.index < block.paramCount)
                      ? block.params[in.index]
                      : in.immediate;
        }
        break;
      case PhAudioOp::Add:
        value = read(in.a) + read(in.b);
        break;
      case PhAudioOp::Subtract:
        value = read(in.a) - read(in.b);
        break;
      case PhAudioOp::Multiply:
        value = read(in.a) * read(in.b);
        break;
      case PhAudioOp::Divide: {
        // An infinity here does not stay local: it reaches the speakers and
        // then poisons every filter it passes through on the way.
        const float divisor = read(in.b);
        value = divisor != 0.0f ? read(in.a) / divisor : 0.0f;
        break;
      }
      case PhAudioOp::Modulo: {
        const float divisor = read(in.b);
        if (divisor != 0.0f) {
          value = std::fmod(read(in.a), divisor);
          if (value != 0.0f && (value < 0.0f) != (divisor < 0.0f))
            value += divisor;
        }
        break;
      }
      case PhAudioOp::Power:
        value = std::pow(read(in.a), read(in.b));
        if (!std::isfinite(value))
          value = 0.0f;
        break;
      case PhAudioOp::Min:
        value = std::min(read(in.a), read(in.b));
        break;
      case PhAudioOp::Max:
        value = std::max(read(in.a), read(in.b));
        break;
      case PhAudioOp::Less:
        value = read(in.a) < read(in.b) ? 1.0f : 0.0f;
        break;
      case PhAudioOp::Greater:
        value = read(in.a) > read(in.b) ? 1.0f : 0.0f;
        break;
      case PhAudioOp::Equal:
        value = read(in.a) == read(in.b) ? 1.0f : 0.0f;
        break;
      case PhAudioOp::Select:
        value = read(in.a) != 0.0f ? read(in.b) : read(in.c);
        break;
      case PhAudioOp::Sine:
        value = std::sin(read(in.a));
        break;
      case PhAudioOp::Cosine:
        value = std::cos(read(in.a));
        break;
      case PhAudioOp::Tanh:
        value = std::tanh(read(in.a));
        break;
      case PhAudioOp::Absolute:
        value = std::abs(read(in.a));
        break;
      case PhAudioOp::Negate:
        value = -read(in.a);
        break;
      case PhAudioOp::Floor:
        value = std::floor(read(in.a));
        break;
      case PhAudioOp::SquareRoot:
        value = std::sqrt(std::max(0.0f, read(in.a)));
        break;
      case PhAudioOp::Exponential:
        value = std::exp(std::min(read(in.a), 80.0f));
        break;
      case PhAudioOp::BitAnd:
        value = static_cast<float>(phBitAnd(read(in.a), read(in.b)));
        break;
      case PhAudioOp::BitOr:
        value = static_cast<float>(phBitOr(read(in.a), read(in.b)));
        break;
      case PhAudioOp::BitXor:
        value = static_cast<float>(phBitXor(read(in.a), read(in.b)));
        break;
      case PhAudioOp::BitNot:
        value = static_cast<float>(phBitNot(read(in.a)));
        break;
      case PhAudioOp::BitShift:
        value = static_cast<float>(phBitShift(read(in.a), read(in.b)));
        break;
      case PhAudioOp::Phasor:
        if (double *own = memoryOf(in)) {
          value = static_cast<float>(own[0]);
          const double next =
              own[0] + static_cast<double>(read(in.a)) / sampleRate;
          own[0] = std::isfinite(next) ? next - std::floor(next) : 0.0;
        }
        break;
      case PhAudioOp::Noise:
        if (double *own = memoryOf(in))
          value =
              noise(own, static_cast<int>(in.immediate),
                    in.seed + (static_cast<uint64_t>(channel + 1) << 52) +
                        static_cast<uint64_t>(voice) * 0x9e3779b97f4a7c15ull);
        break;
      case PhAudioOp::Latch:
        if (double *own = memoryOf(in)) {
          const float gate = read(in.b);
          if (gate > 0.0f && own[1] <= 0.0)
            own[0] = read(in.a);
          own[1] = gate;
          value = static_cast<float>(own[0]);
        }
        break;
      case PhAudioOp::Glide:
        if (double *own = memoryOf(in))
          value = glide(own, read(in.a),
                        static_cast<double>(in.immediate) * sampleRate);
        break;
      case PhAudioOp::DelayRead:
        if (const int slot = slotOf(in, at); slot >= 0)
          value = static_cast<float>(kept[slot]);
        break;
      case PhAudioOp::DelayWrite:
        if (const int slot = slotOf(in, at); slot >= 0)
          kept[slot] = read(in.a);
        continue; // writes memory, not a register
      case PhAudioOp::TableRead:
        if (const PhAudioTable *table = tableOf(in))
          value = table->read(read(in.a), in.immediate != 0.0f);
        break;
      case PhAudioOp::TableWrite:
      case PhAudioOp::TableAdd:
        value = read(in.a);
        if (PhAudioTable *table = tableOf(in); table && read(in.c) > 0.0f) {
          if (in.op == PhAudioOp::TableWrite)
            table->write(read(in.b), value, in.immediate != 0.0f);
          else
            table->add(read(in.b), value, in.immediate != 0.0f);
        }
        break;
      case PhAudioOp::Output:
        if (program.perChannel) {
          const PhAudioPort pin = block.outputPort(in.index);
          if (channel < pin.channels)
            block.output[pin.first + channel][f] = read(in.a);
        } else if (in.index >= 0 && in.index < block.outputChannels) {
          block.output[in.index][f] = read(in.a);
        }
        continue; // writes a channel, not a register
      }

      if (in.result >= 0 && in.result < registerCount)
        reg[in.result] = value;
    }
  }
}
