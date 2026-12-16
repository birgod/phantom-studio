#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <stop_token>
#include <string>
#include <vector>

// Provider-neutral AI data types shared across the AI subsystem, graph nodes,
// and provider plugins. Kept JSON-friendly for transport and serialization.

enum class PhAiRole { System, User, Assistant, Tool };

PH_API const char *phAiRoleName(PhAiRole role);
PH_API PhAiRole phAiRoleFromName(const std::string &name);

// An image attached to a message for vision models. `base64` is the encoded
// image bytes (PNG/JPEG) without a "data:" prefix; `mimeType` is e.g.
// "image/png". Providers format it into their own multimodal shape.
struct PhAiImage {
  std::string mimeType;
  std::string base64;
};

// A file attached for the model to read (a PDF). `base64` is the encoded
// bytes without a "data:" prefix. Providers that cannot read documents say so
// with supportsDocuments(), so the caller can tell the user rather than send a
// message with a hole in it.
struct PhAiDocument {
  std::string mimeType;
  std::string base64;
  std::string name;
};

// One conversation turn. toolCalls carries assistant-requested tool uses;
// toolCallId is set on Tool-result turns that answer them; images attach visual
// content to user turns for vision-capable providers.
struct PhAiMessage {
  PhAiRole role = PhAiRole::User;
  std::string content;
  PhArchive toolCalls; // [{ id, name, arguments }]
  std::string toolCallId;
  std::vector<PhAiImage> images;
  std::vector<PhAiDocument> documents;
  // The provider's own form of the message, sent back verbatim on the next
  // request (Claude's thinking blocks and OpenAI's reasoning items must return
  // unchanged).
  PhArchive providerContent;
};

PH_API PhArchive phAiMessageToJson(const PhAiMessage &message);
PH_API PhAiMessage phAiMessageFromJson(const PhArchive &json);

// A tool the model may call. inputSchema is a JSON Schema object.
struct PhAiToolSpec {
  std::string name;
  std::string description;
  PhArchive inputSchema;
};

// A completion request handed to a provider.
struct PhAiRequest {
  std::string model;
  std::vector<PhAiMessage> messages;
  std::vector<PhAiToolSpec> tools;
  float temperature = 1.0f;
  int maxTokens = 0; // 0 = provider default
  // The shape the reply must have, a JSON Schema; null for free text. Sent
  // only to a provider that supportsSchema(); phCompleteShaped tells the
  // others in words and checks every reply either way.
  PhArchive schema;
  // Asked when the turn is cancelled: the provider ends what is in flight
  // (phAiHttpDefaults) rather than waiting minutes for a reply no one reads.
  std::stop_token stop;
};

// A provider's reply.
struct PhAiResponse {
  bool ok = false;
  PhAiMessage message; // assistant turn (may contain toolCalls)
  std::string errorMessage;
  int promptTokens = 0;
  int completionTokens = 0;
};
