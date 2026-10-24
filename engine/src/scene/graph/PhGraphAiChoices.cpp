#include "PhGraphAiChoices.hpp"
#include "PhEngine.hpp"
#include "PhGraphNode.hpp"
#include "PhGraphScene.hpp"
#include "PhSceneRuntime.hpp"
#include "PhSceneServer.hpp"

std::string phGraphModelChoices(const PhGraphNode &node,
                                const std::string &provider,
                                const std::string &current) {
  const PhGraphScene *graph = node.getGraph();
  return phAiModelChoices(
      provider, current, [sceneId = graph ? graph->getId() : std::string()] {
        if (auto *scenes =
                PhEngine::getInstance().getSubsystem<PhSceneServer>())
          if (auto runtime = scenes->getRuntimeForSceneId(sceneId))
            runtime->postTask([](PhScene &) {});
      });
}
