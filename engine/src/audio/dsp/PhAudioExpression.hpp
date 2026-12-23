#pragma once

#include "audio/dsp/PhAudioProcessor.hpp"
#include "audio/dsp/PhAudioTable.hpp"
#include "reflection/PhApi.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

/**
 * @brief One per-sample operation
 *
 * The instruction set a folded patch runs on. Small on purpose: everything
 * here is a thing a person can point at in the graph, and an opcode nothing
 * draws would be an opcode nobody can reach.
 */
enum class PhAudioOp : uint8_t {
  Constant, // result = immediate
  Input,    // result = the input channel at `index`; no such pin wired,
            // immediate
  Param,    // result = live value `index`, or params[index] with none
  Add,
  Subtract,
  Multiply,
  Divide, // guarded: a zero divisor gives zero rather than an infinity
  Modulo, // the sign of the divisor, so a falling ramp wraps like a rising one
  Power,
  Min,
  Max,
  Less, // these three give 1 or 0
  Greater,
  Equal,
  Select, // a is not 0 ? b : c
  Sine,
  Cosine,
  Tanh, // the usual soft clip
  Absolute,
  Negate,
  Floor,
  SquareRoot, // of something negative, 0
  Exponential,
  // Of the bits of whole numbers (math/PhBits.hpp).
  BitAnd,
  BitOr,
  BitXor,
  BitNot,
  BitShift, // a up by b places, and down when b is below zero
  // These have a memory of their own at `index`, of phAudioOpMemory() slots.
  Phasor, // 0 to 1, a times a second
  Noise,  // -1 to 1, at random; immediate: 0 white, 1 pink, 2 brown
  Latch,  // what a was when b last rose above 0
  Glide,  // a, taking `immediate` seconds in a straight line to a new one
  // The pair that makes feedback expressible. A cycle in a graph of steps is
  // refused because a chain has no way to run a step before the step it needs;
  // inside one program, "last sample" is a slot that was kept.
  //
  // Two opcodes rather than one because the read has to happen before anything
  // this sample computes, and the write after. Folded into one instruction the
  // delay would be a sample or two depending on where the operand's producer
  // landed in the order, which is not something a person should have to reason
  // about.
  DelayRead,  // result = what DelayWrite put in memory[index] `size` ago
  DelayWrite, // memory[index] = operand
  // Of tables[index]; the last row is followed by the first if immediate is
  // not 0. With no such table nothing is read, and nothing written.
  TableRead,  // result = what is in row a
  TableWrite, // result = a, put into row b if c is above 0
  TableAdd,   // result = a, added to what is in row b if c is above 0
  Output,     // the output channel at `index` = the operand
};

// How many memory slots an operation keeps; of a delay, as many as it is long.
constexpr int phAudioOpMemory(PhAudioOp op) {
  switch (op) {
  case PhAudioOp::Phasor:
    return 1;
  case PhAudioOp::Noise:
    return 8;
  case PhAudioOp::Latch:
    return 2;
  case PhAudioOp::Glide:
    return 4;
  default:
    return 0;
  }
}

struct PhAudioInstruction {
  PhAudioOp op = PhAudioOp::Constant;
  int result = 0; // register written
  int a = 0;      // first operand register
  int b = 0;      // second operand register
  float immediate = 0.0f;
  int index = 0;     // channel or pin, parameter, or first memory slot
  int c = -1;        // third operand register
  int size = 1;      // how many memory slots, for a delay
  uint64_t seed = 0; // where noise starts: its node's own
};

// What one node of a program keeps from sample to sample. Known by its node, so
// that it is kept when the program around it changes.
struct PhAudioExpressionMemory {
  uint64_t key = 0;
  int first = 0;
  int size = 1;
};

/**
 * @brief A patch folded into one flat program
 *
 * What a group of per-sample operators compiles to -- gen~, in the shape this
 * engine can run. Folding is not only about speed: a chain runs a whole block
 * per step, so a value cannot travel backwards through one, and no arrangement
 * of steps can express a filter that feeds its own output back. Inside a
 * single program the same thing is one register kept between samples.
 */
struct PhAudioExpressionProgram {
  std::vector<PhAudioInstruction> instructions;
  int registerCount = 0;
  int memorySlotCount = 0;
  std::vector<PhAudioExpressionMemory> memories;
  // Numbers the control thread sets while it runs.
  std::vector<std::shared_ptr<const std::atomic<float>>> liveValues;
  // Rows that others may have too.
  std::vector<std::shared_ptr<PhAudioTable>> tables;
  // Whether Input and Output count pins rather than channels. The program then
  // runs once for each channel, with a memory for each: every pin is as wide
  // as the widest, and one channel is heard on all.
  bool perChannel = false;

  bool isEmpty() const { return instructions.empty(); }
};

/**
 * @brief Runs a program, one sample at a time
 *
 * Allocates when it is prepared and never again: registers and the delay
 * memory are sized once, and running is a walk over a vector.
 */
class PH_API PhAudioExpressionProcessor : public PhAudioProcessor {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhAudioExpressionProcessor(PhAudioExpressionProgram program);
  ~PhAudioExpressionProcessor() override;

  PhAudioExpressionProcessor(const PhAudioExpressionProcessor &) = delete;
  PhAudioExpressionProcessor &
  operator=(const PhAudioExpressionProcessor &) = delete;

  void prepare(const PhAudioProcessSetup &setup) override;
  void process(const PhAudioProcessBlock &block) override;
  void reset() override;
  void takeOver(PhAudioProcessor &previous) override;
};
