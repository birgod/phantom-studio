#include "ai/PhAiTypes.hpp"

const char *phAiRoleName(PhAiRole role) {
  switch (role) {
  case PhAiRole::System:
    return "system";
  case PhAiRole::User:
    return "user";
  case PhAiRole::Assistant:
    return "assistant";
  case PhAiRole::Tool:
    return "tool";
  }
  return "user";
}

PhAiRole phAiRoleFromName(const std::string &name) {
  if (name == "system")
    return PhAiRole::System;
  if (name == "assistant")
    return PhAiRole::Assistant;
  if (name == "tool")
    return PhAiRole::Tool;
  return PhAiRole::User;
}

PhArchive phAiMessageToJson(const PhAiMessage &message) {
  PhArchive json = PhArchive::object(
      {{"role", phAiRoleName(message.role)}, {"content", message.content}});
  if (!message.toolCalls.isNull())
    json["toolCalls"] = message.toolCalls;
  if (!message.toolCallId.empty())
    json["toolCallId"] = message.toolCallId;
  if (!message.providerContent.isNull())
    json["providerContent"] = message.providerContent;
  if (!message.images.empty()) {
    PhArchive images = PhArchive::array();
    for (const auto &image : message.images)
      images.push(PhArchive::object(
          {{"mimeType", image.mimeType}, {"base64", image.base64}}));
    json["images"] = std::move(images);
  }
  if (!message.documents.empty()) {
    PhArchive documents = PhArchive::array();
    for (const auto &document : message.documents)
      documents.push(PhArchive::object({{"mimeType", document.mimeType},
                                        {"base64", document.base64},
                                        {"name", document.name}}));
    json["documents"] = std::move(documents);
  }
  return json;
}

PhAiMessage phAiMessageFromJson(const PhArchive &json) {
  PhAiMessage message;
  message.role = phAiRoleFromName(json.value("role", std::string()));
  message.content = json.value("content", std::string());
  message.toolCalls = json["toolCalls"];
  message.toolCallId = json.value("toolCallId", std::string());
  message.providerContent = json["providerContent"];
  for (const auto &image : json["images"].elements())
    message.images.push_back({image.value("mimeType", std::string()),
                              image.value("base64", std::string())});
  for (const auto &document : json["documents"].elements())
    message.documents.push_back({document.value("mimeType", std::string()),
                                 document.value("base64", std::string()),
                                 document.value("name", std::string())});
  return message;
}
