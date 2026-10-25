#include "PhGraphAiModel.hpp"
#include "PhAiServer.hpp"
#include "PhAssetServer.hpp"
#include "PhEngine.hpp"
#include "PhGraphNode.hpp"
#include "PhGraphScene.hpp"
#include "PhSceneRuntime.hpp"
#include "PhSceneServer.hpp"

namespace {
PhAiProvider *resolve(const std::string &provider, PhAiNeed need,
                      PhGraphAiModel::List list) {
  auto *server = PhEngine::getInstance().getSubsystem<PhAiServer>();
  if (!server)
    return nullptr;
  // The built-in voice detector is no provider at all.
  if (list == PhGraphAiModel::List::VoiceDetector)
    return provider.empty() ? nullptr : server->getProvider(provider);
  return server->resolveProvider(provider, need);
}
} // namespace

std::string PhGraphAiModel::field(const std::string &provider) const {
  PhAiProvider *resolved = resolve(provider, _need, _list);
  if (!resolved)
    return _list == List::VoiceDetector ? std::string() : std::string("name");
  // A file is chosen as an asset even before the project has one: the row
  // says where it goes.
  if (resolved->modelsAreLocal())
    return "asset";
  // A voice that says it all (a VOICEVOX engine's) leaves no model to choose.
  if (_list == List::Speech && resolved->speechModelNames().empty())
    return {};
  return _list == List::VoiceDetector ? std::string() : std::string("name");
}

std::string PhGraphAiModel::request(const std::string &provider) const {
  const std::string shown = field(provider);
  if (shown == "asset")
    return asset ? asset->getId() : std::string();
  return shown == "name" ? name : std::string();
}

std::string PhGraphAiModel::nameChoices(const PhGraphNode &node,
                                        const std::string &provider) const {
  switch (_list) {
  case List::Transcription:
    return phAiTranscriptionModelChoices(provider, name);
  case List::VoiceDetector:
    return phAiVoiceModelChoices(provider, name);
  case List::Speech:
    return phAiSpeechModelChoices(provider, name);
  case List::Conversation:
    break;
  }
  return phGraphModelChoices(node, provider, name);
}

std::string PhGraphAiModel::assetChoices(const std::string &provider) const {
  PhAiProvider *resolved = resolve(provider, _need, _list);
  std::vector<std::string> models;
  std::string fallback;
  if (resolved) {
    models = _list == List::Transcription ? resolved->transcriptionModelNames()
             : _list == List::VoiceDetector ? resolved->voiceModelNames()
             : _list == List::Speech        ? resolved->speechModelNames()
                                            : resolved->modelNames();
    fallback = _list == List::Conversation
                   ? resolved->defaultModel()
                   : (models.empty() ? std::string() : models.front());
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
