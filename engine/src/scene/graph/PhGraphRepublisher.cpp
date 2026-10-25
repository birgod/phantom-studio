#include "PhGraphRepublisher.hpp"
#include "PhEngine.hpp"
#include "PhGraphNode.hpp"
#include "PhGraphScene.hpp"
#include "PhSceneRuntime.hpp"
#include "PhSceneServer.hpp"

std::function<void()> phGraphRepublisher(const PhGraphNode &node) {
  const PhGraphScene *graph = node.getGraph();
  return [sceneId = graph ? graph->getId() : std::string()] {
    if (auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>())
      if (auto runtime = scenes->getRuntimeForSceneId(sceneId))
        runtime->postTask([](PhScene &) {});
  };
}
