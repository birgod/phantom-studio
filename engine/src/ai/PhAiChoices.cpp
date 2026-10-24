#include "PhAiChoices.hpp"
#include "PhAiProvider.hpp"
#include "PhAiServer.hpp"
#include "PhEngine.hpp"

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
  std::string choices = "\tDefault";
  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  PhAiProvider *resolved = !server            ? nullptr
                           : provider.empty() ? server->getDefaultProvider()
                                              : server->getProvider(provider);
  const auto models = resolved ? resolved->transcriptionModelNames()
                               : std::vector<std::string>{};
  if (!models.empty())
    choices += " (" + models.front() + ")";
  bool listed = current.empty();
  for (const auto &model : models) {
    listed = listed || model == current;
    choices += "\n" + model;
  }
  if (!listed)
    choices += "\n" + current;
  return choices;
}

std::string phAiModelChoices(const std::string &provider,
                             const std::string &current,
                             std::function<void()> whenKnown) {
  std::string choices = "\tDefault";
  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  if (!server)
    return current.empty() ? choices : choices + "\n" + current;
  std::string name = provider;
  if (name.empty())
    if (auto *fallback = server->getDefaultProvider())
      name = fallback->name();
  if (auto *resolved = server->getProvider(name); resolved) {
    const std::string fallbackModel = resolved->defaultModel();
    if (!fallbackModel.empty())
      choices += " (" + fallbackModel + ")";
  }
  bool listed = current.empty();
  for (const auto &model :
       server->knownModelNames(name, std::move(whenKnown))) {
    if (model.empty())
      continue;
    listed = listed || model == current;
    choices += "\n" + model;
  }
  if (!listed)
    choices += "\n" + current;
  return choices;
}
