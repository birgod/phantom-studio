#include "PhGraphAiModel.hpp"
#include "PhAiServer.hpp"
#include "PhAssetServer.hpp"
#include "PhEngine.hpp"
#include "PhGraphNode.hpp"
#include "PhGraphScene.hpp"
#include "PhSceneRuntime.hpp"
#include "PhSceneServer.hpp"

namespace {
PhAiProvider *resolve(const std::string &provider, PhAiNeed need) {
  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  return server ? server->resolveProvider(provider, need) : nullptr;
}
} // namespace

std::string PhGraphAiModel::field(const std::string &provider) const {
  PhAiProvider *resolved = resolve(provider, _need);
  return resolved && resolved->modelsAreLocal() ? "asset" : "name";
}

std::string PhGraphAiModel::request(const std::string &provider) const {
  if (field(provider) == "asset")
    return asset ? asset->getId() : std::string();
  return name;
}

std::string PhGraphAiModel::nameChoices(const PhGraphNode &node,
                                        const std::string &provider) const {
  return phGraphModelChoices(node, provider, name);
}

std::string PhGraphAiModel::assetChoices(const std::string &provider) const {
  PhAiProvider *resolved = resolve(provider, _need);
  std::vector<std::string> models;
  std::string fallback;
  if (resolved) {
    models = resolved->modelNames();
    fallback = resolved->defaultModel();
  }
  std::string choices = "\tDefault";
  if (!fallback.empty())
    choices += " (" + phAiModelLabel(fallback) + ")";
  auto *assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  for (const auto &model : models)
    if (assets && assets->getById(model))
      choices += "\n" + model + "\t" + phAiModelLabel(model);
  return choices;
}

std::function<void()> phGraphRepublisher(const PhGraphNode &node) {
  const PhGraphScene *graph = node.getGraph();
  return [sceneId = graph ? graph->getId() : std::string()] {
    if (auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>())
      if (auto runtime = scenes->getRuntimeForSceneId(sceneId))
        runtime->postTask([](PhScene &) {});
  };
}

std::string phGraphModelChoices(const PhGraphNode &node,
                                const std::string &provider,
                                const std::string &current) {
  return phAiModelChoices(provider, current, phGraphRepublisher(node));
}
