#include "ai/PhAgentTranscript.hpp"

#include <array>

namespace {
using Json = nlohmann::json;

constexpr std::array kKindNames{"user",      "assistant", "tool",
                                "retrieval", "notice",    "error"};
constexpr std::array kStatusNames{"running", "succeeded", "failed"};

template <typename Enum, size_t N>
Enum enumFromName(const std::array<const char *, N> &names,
                  const std::string &name, Enum fallback) {
  for (size_t i = 0; i < N; ++i)
    if (name == names[i])
      return static_cast<Enum>(i);
  return fallback;
}
// Image blocks keep their place but not their pixels: the transcript is what a
// person reads and what gets saved, and a rendered image is megabytes of
// base64.
Json withoutImageData(Json result) {
  auto strip = [](Json &blocks) {
    if (!blocks.is_array())
      return;
    for (auto &block : blocks)
      if (block.is_object() && block.value("type", std::string()) == "image" &&
          block.contains("data"))
        block.erase("data");
  };
  if (result.is_object() && result.contains("content"))
    strip(result["content"]);
  strip(result);
  return result;
}

} // namespace

const char *phAgentEntryKindName(PhAgentEntry::Kind kind) {
  return kKindNames[static_cast<size_t>(kind)];
}

size_t PhAgentTranscript::addUser(const std::string &text, const Json &context,
                                  const Json &attachments) {
  _streaming = -1;
  PhAgentEntry entry;
  entry.kind = PhAgentEntry::Kind::User;
  entry.text = text;
  entry.context = context;
  entry.attachments = attachments;
  _entries.push_back(std::move(entry));
  return _entries.size() - 1;
}

size_t PhAgentTranscript::addNotice(const std::string &text) {
  _streaming = -1;
  PhAgentEntry entry;
  entry.kind = PhAgentEntry::Kind::Notice;
  entry.text = text;
  _entries.push_back(std::move(entry));
  return _entries.size() - 1;
}

int PhAgentTranscript::apply(const PhAgentEvent &event) {
  using Type = PhAgentEvent::Type;
  auto append = [this](PhAgentEntry entry) {
    _entries.push_back(std::move(entry));
    return static_cast<int>(_entries.size() - 1);
  };

  switch (event.type) {
  case Type::AssistantDelta:
    if (_streaming >= 0) {
      _entries[_streaming].text += event.text;
      return _streaming;
    }
    _streaming = append({PhAgentEntry::Kind::Assistant, event.text});
    return _streaming;

  case Type::AssistantText:
    _streaming = -1;
    return append({PhAgentEntry::Kind::Assistant, event.text});

  case Type::Retrieval: {
    _streaming = -1;
    PhAgentEntry entry{PhAgentEntry::Kind::Retrieval, event.text};
    entry.toolResult = event.toolResult;
    return append(std::move(entry));
  }

  case Type::ToolCall: {
    _streaming = -1;
    PhAgentEntry entry;
    entry.kind = PhAgentEntry::Kind::Tool;
    entry.toolId = event.toolId;
    entry.toolName = event.toolName;
    entry.toolArgs = event.toolArgs;
    return append(std::move(entry));
  }

  case Type::ToolResult: {
    _streaming = -1;
    // Answer the call it belongs to: by id, or failing that the latest
    // running call of that name. A result with no call still gets a row.
    int index = -1;
    for (int i = static_cast<int>(_entries.size()) - 1; i >= 0; --i) {
      const auto &entry = _entries[i];
      if (entry.kind != PhAgentEntry::Kind::Tool ||
          entry.toolStatus != PhAgentEntry::ToolStatus::Running)
        continue;
      if (!event.toolId.empty() ? entry.toolId == event.toolId
                                : entry.toolName == event.toolName) {
        index = i;
        break;
      }
    }
    if (index < 0) {
      PhAgentEntry entry;
      entry.kind = PhAgentEntry::Kind::Tool;
      entry.toolId = event.toolId;
      entry.toolName = event.toolName;
      index = append(std::move(entry));
    }
    auto &entry = _entries[index];
    entry.toolResult = withoutImageData(event.toolResult);
    entry.toolStatus = event.toolError ? PhAgentEntry::ToolStatus::Failed
                                       : PhAgentEntry::ToolStatus::Succeeded;
    return index;
  }

  case Type::Usage:
    _contextTokens = event.contextTokens;
    _outputTokens += event.outputTokens;
    return -1;

  case Type::Error:
    _streaming = -1;
    return append({PhAgentEntry::Kind::Error, event.text});

  case Type::Done:
    _streaming = -1;
    return -1;
  }
  return -1;
}

std::vector<size_t> PhAgentTranscript::endTurn() {
  _streaming = -1;
  std::vector<size_t> changed;
  for (size_t i = 0; i < _entries.size(); ++i) {
    auto &entry = _entries[i];
    if (entry.kind == PhAgentEntry::Kind::Tool &&
        entry.toolStatus == PhAgentEntry::ToolStatus::Running) {
      entry.toolStatus = PhAgentEntry::ToolStatus::Failed;
      changed.push_back(i);
    }
  }
  return changed;
}

Json PhAgentTranscript::toJson() const {
  Json entries = Json::array();
  for (const auto &entry : _entries) {
    Json json = {{"kind", phAgentEntryKindName(entry.kind)},
                 {"text", entry.text}};
    if (!entry.context.is_null())
      json["context"] = entry.context;
    if (!entry.attachments.is_null())
      json["attachments"] = entry.attachments;
    if (entry.kind == PhAgentEntry::Kind::Tool) {
      json["toolId"] = entry.toolId;
      json["toolName"] = entry.toolName;
      json["toolArgs"] = entry.toolArgs;
      json["toolResult"] = entry.toolResult;
      json["toolStatus"] = kStatusNames[static_cast<size_t>(entry.toolStatus)];
    } else if (entry.kind == PhAgentEntry::Kind::Retrieval) {
      json["toolResult"] = entry.toolResult;
    }
    entries.push_back(std::move(json));
  }
  return {{"entries", std::move(entries)},
          {"contextTokens", _contextTokens},
          {"outputTokens", _outputTokens}};
}

PhAgentTranscript PhAgentTranscript::fromJson(const Json &json) {
  PhAgentTranscript transcript;
  for (const auto &item : json.value("entries", Json::array())) {
    PhAgentEntry entry;
    entry.kind = enumFromName(kKindNames, item.value("kind", std::string()),
                              PhAgentEntry::Kind::Notice);
    entry.text = item.value("text", std::string());
    if (item.contains("context"))
      entry.context = item["context"];
    if (item.contains("attachments"))
      entry.attachments = item["attachments"];
    entry.toolId = item.value("toolId", std::string());
    entry.toolName = item.value("toolName", std::string());
    if (item.contains("toolArgs"))
      entry.toolArgs = item["toolArgs"];
    if (item.contains("toolResult"))
      entry.toolResult = item["toolResult"];
    entry.toolStatus =
        enumFromName(kStatusNames, item.value("toolStatus", std::string()),
                     PhAgentEntry::ToolStatus::Failed);
    transcript._entries.push_back(std::move(entry));
  }
  transcript._contextTokens = json.value("contextTokens", 0);
  transcript._outputTokens = json.value("outputTokens", 0);
  transcript.endTurn(); // a turn cut off by exit left its tools running
  return transcript;
}
