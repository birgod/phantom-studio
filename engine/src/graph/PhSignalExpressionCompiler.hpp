#pragma once

#include "audio/dsp/PhAudioExpression.hpp"
#include "reflection/PhApi.hpp"

#include <string>

class PhContainerNode;
class PhGraphContainer;
class PhSignalExpressionNode;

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
 * The edge is the Audio Mix Input and Audio Output nodes in it, which are the
 * channels that come in and go out, one each.
 */
PH_API PhSignalExpressionBuild phCompileSignalExpressions(
    const PhGraphContainer &container, int inputChannels, int outputChannels);

/**
 * @brief The same of a group, whose edge can be its own pins
 *
 * With no Audio Output in it, a signal pin of the group is an input or an
 * output of the program, and the program runs once for each channel of what is
 * wired to them (PhAudioExpressionProgram::perChannel).
 */
PH_API PhSignalExpressionBuild phCompileSignalExpressions(
    const PhContainerNode &group, int inputChannels, int outputChannels);

// One operator by itself, its pins being the program's.
PH_API PhAudioExpressionProgram
phSignalOperatorProgram(const PhSignalExpressionNode &node);
