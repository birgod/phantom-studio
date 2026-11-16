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

nlohmann::json phAiMessageToJson(const PhAiMessage &message) {
  nlohmann::json json = {{"role", phAiRoleName(message.role)},
                         {"content", message.content}};
  if (!message.toolCalls.is_null())
    json["toolCalls"] = message.toolCalls;
  if (!message.toolCallId.empty())
    json["toolCallId"] = message.toolCallId;
  if (!message.providerContent.is_null())
    json["providerContent"] = message.providerContent;
  if (!message.images.empty()) {
    nlohmann::json images = nlohmann::json::array();
    for (const auto &image : message.images)
      images.push_back(
          {{"mimeType", image.mimeType}, {"base64", image.base64}});
    json["images"] = std::move(images);
  }
  if (!message.documents.empty()) {
    nlohmann::json documents = nlohmann::json::array();
    for (const auto &document : message.documents)
      documents.push_back({{"mimeType", document.mimeType},
                           {"base64", document.base64},
                           {"name", document.name}});
    json["documents"] = std::move(documents);
  }
  return json;
}

PhAiMessage phAiMessageFromJson(const nlohmann::json &json) {
  PhAiMessage message;
  message.role = phAiRoleFromName(json.value("role", std::string()));
  message.content = json.value("content", std::string());
  if (json.contains("toolCalls"))
    message.toolCalls = json["toolCalls"];
  message.toolCallId = json.value("toolCallId", std::string());
  if (json.contains("providerContent"))
    message.providerContent = json["providerContent"];
  for (const auto &image : json.value("images", nlohmann::json::array()))
    message.images.push_back({image.value("mimeType", std::string()),
                              image.value("base64", std::string())});
  for (const auto &document : json.value("documents", nlohmann::json::array()))
    message.documents.push_back({document.value("mimeType", std::string()),
                                 document.value("base64", std::string()),
                                 document.value("name", std::string())});
  return message;
}
