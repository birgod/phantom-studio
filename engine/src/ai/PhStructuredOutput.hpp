#pragma once

#include "ai/PhAiTypes.hpp"
#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <optional>
#include <string>

class PhChatModel;

// A reply asked to have a JSON Schema's shape.
struct PhShapedReply {
  bool ok = false;
  PhArchive value;   // the reply, when ok
  std::string text;  // what the model last wrote
  std::string error; // why not, when not ok
  // The service did not answer (rather than answering out of shape): worth
  // asking again later, as any request that failed.
  bool requestFailed = false;
  int asked = 0; // requests made
};

// The JSON in a reply: the text itself, or the fenced block (```json) in it,
// or the outermost {...} / [...]. A model's thinking (<think>...</think>) is
// left out. Nullopt when there is none.
PH_API std::optional<PhArchive> phJsonInReply(const std::string &text);

// How a model that does not hold a schema itself is told to: put after what
// it is told to be.
PH_API std::string phSchemaInstruction(const PhArchive &schema);

// Asks `model` for a reply of `schema`'s shape. The schema goes with the
// request to a model that holds it (supportsSchema()) and in words to one
// that does not, and every reply is checked: one that is not JSON or does not
// fit is asked again, with what is wrong, at most `askAgain` times. Blocking.
PH_API PhShapedReply phCompleteShaped(PhChatModel &model, PhAiRequest request,
                                      const PhArchive &schema,
                                      int askAgain = 2);
