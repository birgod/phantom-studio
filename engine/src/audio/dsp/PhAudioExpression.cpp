#include "audio/dsp/PhAudioExpression.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

struct PhAudioExpressionProcessor::Impl {
  PhAudioExpressionProgram program;
  std::vector<float> registers;
  std::vector<float> memory; // what a delay kept from last sample
};

PhAudioExpressionProcessor::PhAudioExpressionProcessor(
    PhAudioExpressionProgram program)
    : _impl(std::make_unique<Impl>()) {
  _impl->program = std::move(program);
}

PhAudioExpressionProcessor::~PhAudioExpressionProcessor() = default;

void PhAudioExpressionProcessor::prepare(const PhAudioProcessSetup &setup) {
  (void)setup;
  _impl->registers.assign(
      static_cast<size_t>(std::max(0, _impl->program.registerCount)), 0.0f);
  _impl->memory.assign(
      static_cast<size_t>(std::max(0, _impl->program.memorySlotCount)), 0.0f);
}

void PhAudioExpressionProcessor::reset() {
  std::fill(_impl->registers.begin(), _impl->registers.end(), 0.0f);
  std::fill(_impl->memory.begin(), _impl->memory.end(), 0.0f);
}

void PhAudioExpressionProcessor::takeOver(PhAudioProcessor &previous) {
  const auto *from = dynamic_cast<PhAudioExpressionProcessor *>(&previous);
  if (!from)
    return;
  const auto &keys = _impl->program.memoryKeys;
  const auto &old = from->_impl->program.memoryKeys;
  for (size_t i = 0; i < std::min(keys.size(), _impl->memory.size()); ++i) {
    // Mostly where it was: an edit adds or takes away one.
    const auto at = i < old.size() && old[i] == keys[i]
                        ? old.begin() + static_cast<std::ptrdiff_t>(i)
                        : std::find(old.begin(), old.end(), keys[i]);
    const auto slot = static_cast<size_t>(at - old.begin());
    if (slot < std::min(old.size(), from->_impl->memory.size()))
      _impl->memory[i] = from->_impl->memory[slot];
  }
}

void PhAudioExpressionProcessor::process(const PhAudioProcessBlock &block) {
  // An output nothing writes is silence, not whatever the bus last held.
  for (int c = 0; c < block.outputChannels; ++c)
    std::fill_n(block.output[c], block.frames, 0.0f);

  if (_impl->program.isEmpty() || _impl->registers.empty())
    return;

  float *reg = _impl->registers.data();
  const int registerCount = static_cast<int>(_impl->registers.size());
  const auto &instructions = _impl->program.instructions;

  const auto read = [&](int r) {
    return (r >= 0 && r < registerCount) ? reg[r] : 0.0f;
  };

  for (int f = 0; f < block.frames; ++f) {
    for (const PhAudioInstruction &in : instructions) {
      float value = 0.0f;

      switch (in.op) {
      case PhAudioOp::Constant:
        value = in.immediate;
        break;
      case PhAudioOp::Input:
        value = (in.index >= 0 && in.index < block.inputChannels)
                    ? block.input[in.index][f]
                    : 0.0f;
        break;
      case PhAudioOp::Param:
        value = (block.params && in.index >= 0 && in.index < block.paramCount)
                    ? block.params[in.index]
                    : in.immediate;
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
      case PhAudioOp::Min:
        value = std::min(read(in.a), read(in.b));
        break;
      case PhAudioOp::Max:
        value = std::max(read(in.a), read(in.b));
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
      case PhAudioOp::DelayRead:
        value =
            (in.index >= 0 && in.index < static_cast<int>(_impl->memory.size()))
                ? _impl->memory[in.index]
                : 0.0f;
        break;
      case PhAudioOp::DelayWrite:
        if (in.index >= 0 && in.index < static_cast<int>(_impl->memory.size()))
          _impl->memory[in.index] = read(in.a);
        continue; // writes memory, not a register
      case PhAudioOp::Output:
        if (in.index >= 0 && in.index < block.outputChannels)
          block.output[in.index][f] = read(in.a);
        continue; // writes a channel, not a register
      }

      if (in.result >= 0 && in.result < registerCount)
        reg[in.result] = value;
    }
  }
}
