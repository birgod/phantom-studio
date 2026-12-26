#include "scene/PhTimelineRecording.hpp"

#include "PhEngine.hpp"
#include "animation/PhTimelinePlayer.hpp"
#include "command/PhCommandServer.hpp"
#include "core/PhNode.hpp"
#include "core/PhObject.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"

#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace {

// `timeline` with the takes in it; nothing when none of them has a place there.
std::optional<PhTimeline> withTakes(const PhTimeline &timeline,
                                    const std::vector<PhTimelineTake> &takes) {
  PhTimeline written = timeline;
  bool any = false;
  for (const PhTimelineTake &take : takes)
    any |= take.writeTo(written);
  return any ? std::optional(std::move(written)) : std::nullopt;
}

} // namespace

void phKeepRecorded(PhObject &component, PhScene *scene,
                    PhTimelinePlayer &player) {
  if (!player.hasRecorded())
    return;
  std::vector<PhTimelineTake> takes = player.takeRecorded();
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  const auto runtime =
      scenes && scene ? scenes->findRuntimeForSceneId(scene->id()) : nullptr;
  if (!runtime) {
    if (auto written = withTakes(player.timeline(), takes))
      player.setTimeline(std::move(*written));
    return;
  }
  if (const auto *node = dynamic_cast<const PhNode *>(&component);
      node && node->isStarted())
    runtime->keepThroughStop(component.id(), "timeline");
  // After this step: when the scene is just stopping, once it is as it was.
  runtime->postPropertyEdits(
      0,
      [id = component.id(), takes = std::move(takes)](
          PhScene &scene) -> std::vector<PhScenePropertyEdit> {
        PhObject *owner = scene.findObjectById(id);
        const auto timeline =
            owner ? owner->getProperty("timeline").getAs<PhTimeline>()
                  : nullptr;
        auto written = timeline ? withTakes(*timeline, takes) : std::nullopt;
        if (!written)
          return {};
        return {{PhRef<PhObject>(owner), "timeline",
                 PhVariant(std::make_shared<PhTimeline>(std::move(*written)))}};
      },
      PhEngine::instance().findSubsystem<PhCommandServer>(), false, "Record");
}