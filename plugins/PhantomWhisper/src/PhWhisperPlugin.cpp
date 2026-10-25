#include "PhWhisperPlugin.hpp"
#include "PhWhisperProvider.hpp"
#include <PhAiServer.hpp>
#include <PhEngine.hpp>
#include <PhLog.hpp>
#include <PhReflection.hpp>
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
  else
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
  if (auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>())
    server->registerProvider(PhWhisperProvider::shared());
  _impl->initialized = true;
  return true;
}

void PhWhisperPlugin::finalize() {
  if (!_impl->initialized)
    return;
  if (auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>())
    server->unregisterProvider("whisper");
  // The loaded model, before the unmap.
  PhWhisperProvider::release();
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
