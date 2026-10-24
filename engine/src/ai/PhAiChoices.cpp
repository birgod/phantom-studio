#include "PhAiChoices.hpp"
#include "PhAiProvider.hpp"
#include "PhAiServer.hpp"
#include "PhAssetServer.hpp"
#include "PhEngine.hpp"
#include <filesystem>

namespace {
// "\tDefault (<the default>)" and a line per model, the current one among
// them however it came to be.
std::string modelChoices(const std::vector<std::string> &models,
                         const std::string &fallback,
                         const std::string &current) {
  std::string choices = "\tDefault";
  if (!fallback.empty())
    choices += " (" + phAiModelLabel(fallback) + ")";
  bool listed = current.empty();
  auto line = [](const std::string &model) {
    const std::string label = phAiModelLabel(model);
    return "\n" + model + (label == model ? "" : "\t" + label);
  };
  for (const auto &model : models) {
    if (model.empty())
      continue;
    listed = listed || model == current;
    choices += line(model);
  }
  if (!listed)
    choices += line(current);
  return choices;
}
} // namespace

std::string phAiModelLabel(const std::string &model) {
  if (model.empty())
    return model;
  if (auto *assets = PhEngine::getInstance().getSubsystem<PhAssetServer>())
    if (const std::string path = assets->pathForId(model); !path.empty())
      return std::filesystem::path(path).stem().string();
  std::error_code ec;
  if (std::filesystem::is_regular_file(model, ec))
    return std::filesystem::path(model).filename().string();
  return model;
}

std::string phAiProviderChoices(PhAiNeed need) {
  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  std::string choices = "\tDefault";
  if (!server)
    return choices;
  if (auto *fallback = server->getDefaultProvider(need))
    choices += " (" + fallback->displayName() + ")";
  for (const auto &name : server->getProviderNames())
    if (auto *provider = server->getProvider(name);
        provider && provider->can(need))
      choices += "\n" + name + "\t" + provider->displayName();
  return choices;
}

std::string phAiTranscriptionModelChoices(const std::string &provider,
                                          const std::string &current) {
  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  PhAiProvider *resolved =
      server ? server->resolveProvider(provider, PhAiNeed::Transcription)
             : nullptr;
  const auto models = resolved ? resolved->transcriptionModelNames()
                               : std::vector<std::string>{};
  return modelChoices(models, models.empty() ? std::string() : models.front(),
                      current);
}

std::string phAiVoiceModelChoices(const std::string &provider,
                                  const std::string &current) {
  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  PhAiProvider *resolved =
      server && !provider.empty() ? server->getProvider(provider) : nullptr;
  const auto models =
      resolved ? resolved->voiceModelNames() : std::vector<std::string>{};
  return modelChoices(models, models.empty() ? std::string() : models.front(),
                      current);
}

std::string phAiSpeechModelChoices(const std::string &provider,
                                   const std::string &current) {
  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  PhAiProvider *resolved =
      server ? server->resolveProvider(provider, PhAiNeed::Speech) : nullptr;
  const auto models =
      resolved ? resolved->speechModelNames() : std::vector<std::string>{};
  return modelChoices(models, models.empty() ? std::string() : models.front(),
                      current);
}

std::string phAiSpeechVoiceChoices(const std::string &provider,
                                   const std::string &model,
                                   const std::string &current,
                                   std::function<void()> whenKnown) {
  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  PhAiProvider *resolved =
      server ? server->resolveProvider(provider, PhAiNeed::Speech) : nullptr;
  const auto voices = resolved ? server->knownVoices(resolved->name(), model,
                                                     std::move(whenKnown))
                               : std::vector<PhAiVoice>{};
  std::string choices = "\tDefault";
  if (!voices.empty())
    choices += " (" + voices.front().name + ")";
  bool listed = current.empty();
  for (const auto &voice : voices) {
    if (voice.id.empty())
      continue;
    listed = listed || voice.id == current;
    choices +=
        "\n" + voice.id +
        (voice.name.empty() || voice.name == voice.id ? std::string()
                                                      : "\t" + voice.name);
  }
  if (!listed)
    choices += "\n" + current;
  return choices;
}

std::string phAiModelChoices(const std::string &provider,
                             const std::string &current,
                             std::function<void()> whenKnown) {
  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  if (!server)
    return modelChoices({}, {}, current);
  std::string name = provider;
  if (name.empty())
    if (auto *fallback = server->getDefaultProvider())
      name = fallback->name();
  auto *resolved = server->getProvider(name);
  return modelChoices(server->knownModelNames(name, std::move(whenKnown)),
                      resolved ? resolved->defaultModel() : std::string(),
                      current);
}
