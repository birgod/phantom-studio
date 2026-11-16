#include "ai/PhAiChoices.hpp"

#include "PhEngine.hpp"
#include "ai/PhAiProvider.hpp"
#include "ai/PhAiServer.hpp"
#include "asset/PhAssetServer.hpp"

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
  if (auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>())
    if (const std::string path = assets->pathForId(model); !path.empty())
      return std::filesystem::path(path).stem().string();
  std::error_code ec;
  if (std::filesystem::is_regular_file(model, ec))
    return std::filesystem::path(model).filename().string();
  return model;
}

std::string phAiListChoices(const std::vector<std::string> &models,
                            const std::string &current) {
  return modelChoices(models, models.empty() ? std::string() : models.front(),
                      current);
}

std::string phAiModelChoices(const std::string &provider,
                             const std::string &current,
                             std::function<void()> whenKnown) {
  auto *server = PhEngine::getInstance().findSubsystem<PhAiServer>();
  if (!server)
    return modelChoices({}, {}, current);
  std::string name = provider;
  if (name.empty())
    if (auto fallback = server->getDefaultProvider())
      name = fallback->name();
  auto resolved = server->getProvider(name);
  return modelChoices(server->knownModelNames(name, std::move(whenKnown)),
                      resolved ? resolved->defaultModel() : std::string(),
                      current);
}
