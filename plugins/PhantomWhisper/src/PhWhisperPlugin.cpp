#include "PhWhisperPlugin.hpp"

#include <core/PhLog.hpp>
#include <reflection/PhReflection.hpp>
#include "PhWhisperRuntime.hpp"

#include <string>

#include <whisper.h>

namespace {
// whisper.cpp and its ggml narrate every load on stderr. What they say goes to
// the log instead; only problems are worth more than debug.
void logFromWhisper(ggml_log_level level, const char *text, void *) {
  std::string line = text ? text : "";
  while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
    line.pop_back();
  if (line.empty())
    return;
  if (level == GGML_LOG_LEVEL_ERROR)
    PH_LOG_ERROR("Whisper: {}", line);
  else if (level == GGML_LOG_LEVEL_WARN)
    PH_LOG_WARN("Whisper: {}", line);
  // Silero narrates each of its decisions, some thirty a second, for as long as
  // a microphone is on.
  else if (!line.starts_with("whisper_vad_detect_speech_no_reset:"))
    PH_LOG_DEBUG("Whisper: {}", line);
}
} // namespace

struct PhWhisperPlugin::Impl {
  bool initialized = false;
};

PhWhisperPlugin::PhWhisperPlugin() : _impl(std::make_unique<Impl>()) {}

PhWhisperPlugin::~PhWhisperPlugin() = default;

bool PhWhisperPlugin::initialize() {
  if (_impl->initialized)
    return false;
  whisper_log_set(logFromWhisper, nullptr);
  _impl->initialized = true;
  return true;
}

void PhWhisperPlugin::finalize() {
  if (!_impl->initialized)
    return;
  // The loaded model, before the unmap.
  PhWhisperRuntime::release();
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhWhisperPlugin>("WhisperPlugin")
      .module("Whisper")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhWhisperPlugin::initialize)
      .method("finalize", &PhWhisperPlugin::finalize);
}
