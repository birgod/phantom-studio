#pragma once

#include "audio/dsp/PhAudioExpression.hpp"
#include "reflection/PhApi.hpp"

#include <string>

class PhGraphContainer;

// What folding a group produced. `error` is set when the contents are not all
// per-sample operators, which is the one thing that cannot be folded -- a
// block processor has state measured in blocks and no place inside a loop that
// runs per sample.
struct PhSignalExpressionBuild {
  PhAudioExpressionProgram program;
  std::string error;
};

/**
 * @brief Fold a container of per-sample operators into one program
 *
 * gen~. The nodes inside describe arithmetic rather than processing, so the
 * whole group becomes a single instruction list instead of a chain of steps --
 * which is what lets two signals meet at one operator, and what lets a value
 * reach back a sample.
 *
 * Reads the group's interface: a signal input slot becomes an Input, a signal
 * output slot becomes an Output. Everything between is registers.
 */
PH_API PhSignalExpressionBuild phCompileSignalExpressions(
    const PhGraphContainer &container, int inputChannels, int outputChannels);
