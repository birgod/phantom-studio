#include "ai/PhAiOptions.hpp"

#include "PhEngine.hpp"
#include "ai/PhAiProvider.hpp"
#include "ai/PhAiServer.hpp"
#include "asset/PhAssetServer.hpp"

#include <filesystem>

namespace {
// "\tDefault (<the default>)" and a line per model, the current one among
// them however it came to be.
std::string modelOptions(const std::vector<std::string> &models,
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
  if (auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>())
    if (const std::string path = assets->pathForId(model); !path.empty())
      return std::filesystem::path(path).stem().string();
  std::error_code ec;
  if (std::filesystem::is_regular_file(model, ec))
    return std::filesystem::path(model).filename().string();
  return model;
}

std::string phAiListOptions(const std::vector<std::string> &models,
                            const std::string &current) {
  return modelOptions(models, models.empty() ? std::string() : models.front(),
                      current);
}

std::string phAiModelOptions(const std::string &provider,
                             const std::string &current,
                             std::function<void()> whenKnown) {
  auto *server = PhEngine::instance().findSubsystem<PhAiServer>();
  if (!server)
    return modelOptions({}, {}, current);
  std::string name = provider;
  if (name.empty())
    if (auto fallback = server->findDefaultProvider())
      name = fallback->name();
  auto resolved = server->findProvider(name);
  return modelOptions(server->knownModelNames(name, std::move(whenKnown)),
                      resolved ? resolved->defaultModel() : std::string(),
                      current);
}
