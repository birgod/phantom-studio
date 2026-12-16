#include "ai/PhStructuredOutput.hpp"

#include "ai/PhChatModel.hpp"
#include "serialization/PhJsonSchema.hpp"

#include <cctype>

namespace {
using Json = PhArchive;

std::optional<Json> parsed(std::string_view text) {
  bool ok = false;
  Json value = Json::fromJson(text, &ok);
  if (!ok)
    return std::nullopt;
  return value;
}

std::string_view trimmed(std::string_view text) {
  while (!text.empty() &&
         std::isspace(static_cast<unsigned char>(text.front())))
    text.remove_prefix(1);
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
    text.remove_suffix(1);
  return text;
}

// The outermost bracketed value starting at `open`, strings and escapes
// minded; npos when it does not close.
size_t closing(std::string_view text, size_t open) {
  int depth = 0;
  bool inString = false;
  for (size_t i = open; i < text.size(); ++i) {
    const char c = text[i];
    if (inString) {
      if (c == '\\')
        ++i;
      else if (c == '"')
        inString = false;
      continue;
    }
    if (c == '"')
      inString = true;
    else if (c == '{' || c == '[')
      ++depth;
    else if ((c == '}' || c == ']') && --depth == 0)
      return i;
  }
  return std::string_view::npos;
}
} // namespace

std::optional<PhArchive> phJsonInReply(const std::string &reply) {
  std::string_view text = reply;
  // A thinking model's reasoning comes first and may hold braces of its own.
  if (const size_t end = text.rfind("</think>"); end != std::string_view::npos)
    text.remove_prefix(end + 8);
  text = trimmed(text);
  if (auto value = parsed(text))
    return value;
  if (const size_t fence = text.find("```"); fence != std::string_view::npos) {
    const size_t start = text.find('\n', fence);
    const size_t end = start == std::string_view::npos
                           ? std::string_view::npos
                           : text.find("```", start);
    if (end != std::string_view::npos)
      if (auto value = parsed(trimmed(text.substr(start, end - start))))
        return value;
  }
  for (size_t open = text.find_first_of("{["); open != std::string_view::npos;
       open = text.find_first_of("{[", open + 1))
    if (const size_t close = closing(text, open);
        close != std::string_view::npos)
      if (auto value = parsed(text.substr(open, close - open + 1)))
        return value;
  return std::nullopt;
}

std::string phSchemaInstruction(const PhArchive &schema) {
  return "Reply with only a JSON value that fits this JSON Schema, and "
         "nothing before or after it:\n" +
         schema.toJson(2);
}

PhShapedReply phCompleteShaped(PhChatModel &model, PhAiRequest request,
                               const PhArchive &schema, int askAgain) {
  PhShapedReply reply;
  if (model.supportsSchema()) {
    request.schema = schema;
  } else {
    // After what it is told to be: the shape is how it answers, not who it is.
    const std::string told = phSchemaInstruction(schema);
    if (!request.messages.empty() &&
        request.messages.front().role == PhAiRole::System)
      request.messages.front().content += "\n\n" + told;
    else
      request.messages.insert(request.messages.begin(),
                              {PhAiRole::System, told});
  }

  for (int attempt = 0; attempt <= askAgain; ++attempt) {
    const PhAiResponse response = model.complete(request);
    ++reply.asked;
    if (!response.ok) {
      reply.error = response.errorMessage.empty() ? "request failed"
                                                  : response.errorMessage;
      reply.requestFailed = true;
      return reply;
    }
    reply.text = response.message.content;
    std::string wrong;
    if (auto value = phJsonInReply(reply.text)) {
      const auto issues = phJsonSchemaIssues(*value, schema);
      if (issues.empty()) {
        reply.ok = true;
        reply.value = std::move(*value);
        reply.error.clear();
        return reply;
      }
      for (const auto &issue : issues)
        wrong += "\n- " + issue;
      reply.error = "the reply does not fit the schema: " + issues.front();
    } else {
      wrong = "\n- it is not JSON";
      reply.error = "the reply is not JSON";
    }
    if (request.stop.stop_requested())
      return reply;
    // Asked again with its own reply in view, so it can mend that rather
    // than start over.
    PhAiMessage said = response.message;
    said.toolCalls = PhArchive::array();
    request.messages.push_back(std::move(said));
    request.messages.push_back(
        {PhAiRole::User,
         "That reply does not have the shape asked for:" + wrong +
             "\nReply again with only the JSON value, mended."});
  }
  return reply;
}
