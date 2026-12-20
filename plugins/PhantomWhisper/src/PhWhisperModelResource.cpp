#include "PhWhisperModelResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <reflection/PhReflection.hpp>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace {
constexpr const char *kWhereToGet =
    "download a ggml model (ggml-base.bin, ggml-small.bin, ...) from "
    "huggingface.co/ggerganov/whisper.cpp";
} // namespace

PhWhisperFileKind phWhisperFileKind(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return PhWhisperFileKind::Missing;
  char header[24] = {};
  in.read(header, sizeof(header));
  if (in.gcount() >= 4 && std::memcmp(header, "PK\x03\x04", 4) == 0)
    return PhWhisperFileKind::PyTorch;
  if (in.gcount() < 14)
    return PhWhisperFileKind::Unknown;
  uint32_t magic, length;
  std::memcpy(&magic, header, 4);
  std::memcpy(&length, header + 4, 4);
  if (magic != 0x67676d6c) // "ggml"
    return PhWhisperFileKind::Unknown;
  // The length of the type's name ("silero-16k") -- a few bytes, where a
  // Whisper model has n_vocab (tens of thousands).
  if (length > 0 && length <= 16 &&
      std::string(header + 8, length).starts_with("silero"))
    return PhWhisperFileKind::VoiceDetector;
  return PhWhisperFileKind::Whisper;
}

std::string phWhisperFileProblem(const std::string &path,
                                 PhWhisperFileKind wanted) {
  const std::string name = std::filesystem::path(path).filename().string();
  switch (phWhisperFileKind(path)) {
  case PhWhisperFileKind::Missing:
    return "Whisper model not found: " + path;
  case PhWhisperFileKind::PyTorch:
    return name +
           " is a PyTorch checkpoint (the Transformers download), "
           "which whisper.cpp cannot read: " +
           kWhereToGet;
  case PhWhisperFileKind::Unknown:
    return name + " is not a whisper.cpp (ggml) model: " + kWhereToGet;
  case PhWhisperFileKind::VoiceDetector:
    return wanted == PhWhisperFileKind::VoiceDetector
               ? std::string()
               : name + " is a voice detector (Silero), not a Whisper "
                        "model: give it to a Silero Detector node";
  case PhWhisperFileKind::Whisper:
    return wanted == PhWhisperFileKind::Whisper
               ? std::string()
               : name + " is a Whisper model, not a voice detector: "
                        "download ggml-silero-v5.1.2.bin from "
                        "huggingface.co/ggml-org/whisper-vad";
  }
  return {};
}

std::string PhWhisperModelResource::kind() const {
  switch (_kind) {
  case PhWhisperFileKind::Whisper:
    return "Speech to text";
  case PhWhisperFileKind::VoiceDetector:
    return "Voice detector (Silero)";
  case PhWhisperFileKind::PyTorch:
    return "Not usable: a PyTorch checkpoint, not a ggml model";
  case PhWhisperFileKind::Unknown:
    return "Not usable: not a whisper.cpp (ggml) model";
  case PhWhisperFileKind::Missing:
    return "File not found";
  }
  return {};
}

void PhWhisperModelResource::sourceChanged() {
  _kind = phWhisperFileKind(filePath());
}

PH_REGISTRATION {
  PhType<PhWhisperModelResource>("WhisperModelResource")
      .module("Whisper")
      .type_meta(PhMeta::Category, "AI")
      .constructor<>()
      .base_class<PhAiModelResource>()
      .type_meta(PhMeta::Extensions, "bin")
      .readonly_property("kind", &PhWhisperModelResource::kind)
      .meta(PhMeta::Description,
            "What the file is: a Whisper model for a Whisper Transcriber "
            "node, a Silero model for a Silero Detector node -- or neither, "
            "and why.");
}
