#include "scene/graph/PhGraphRepublisher.hpp"

#include "PhEngine.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphScene.hpp"

std::function<void()> phGraphRepublisher(const PhGraphNode &node) {
  const PhGraphScene *graph = node.getGraph();
  return [sceneId = graph ? graph->getId() : std::string()] {
    if (auto *scenes = PhEngine::getInstance().findSubsystem<PhSceneServer>())
      if (auto runtime = scenes->getRuntimeForSceneId(sceneId))
        runtime->postTask([](PhScene &) {});
  };
}
