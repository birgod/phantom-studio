#pragma once

#include "audio/dsp/PhAudioProcessor.hpp"
#include "reflection/PhApi.hpp"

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
  Input,    // result = the input channel at `index`
  Param,    // result = params[index]
  Add,
  Subtract,
  Multiply,
  Divide, // guarded: a zero divisor gives zero rather than an infinity
  Min,
  Max,
  Sine,
  Cosine,
  Tanh, // the usual soft clip
  Absolute,
  Negate,
  // The pair that makes feedback expressible. A cycle in a graph of steps is
  // refused because a chain has no way to run a step before the step it needs;
  // inside one program, "last sample" is a slot that was kept.
  //
  // Two opcodes rather than one because the read has to happen before anything
  // this sample computes, and the write after. Folded into one instruction the
  // delay would be a sample or two depending on where the operand's producer
  // landed in the order, which is not something a person should have to reason
  // about.
  DelayRead,  // result = memory[index]
  DelayWrite, // memory[index] = operand
  Output,     // the output channel at `index` = the operand
};

struct PhAudioInstruction {
  PhAudioOp op = PhAudioOp::Constant;
  int result = 0; // register written
  int a = 0;      // first operand register
  int b = 0;      // second operand register
  float immediate = 0.0f;
  int index = 0; // channel or parameter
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
  // Which node each memory slot belongs to, so that it is kept when the
  // program around it changes. Empty when nobody says.
  std::vector<uint64_t> memoryKeys;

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
