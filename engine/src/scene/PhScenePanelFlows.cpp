#include "scene/PhScenePanelFlows.hpp"

#include "PhEngine.hpp"
#include "resource/control/PhControlPanelResource.hpp"
#include "scene/PhSceneDirector.hpp"

#include <utility>

namespace {

class Flows final : public PhPanelFlows {
public:
  std::string options() override {
    const auto *all = director();
    return all ? all->flowOptions() : std::string();
  }

  std::optional<Now> now(const std::string &flow) override {
    const auto *all = director();
    const auto info = all ? find(*all, flow) : std::nullopt;
    if (!info)
      return std::nullopt;
    Now now;
    for (PhSceneFlowTally &state : all->tallies(info->flowId))
      now.states.emplace_back(std::move(state.stateId), std::move(state.state));
    now.on = info->stateId;
    now.next = info->nextId;
    now.seconds = info->seconds;
    now.isHeld = info->isHeld;
    now.isReady = info->phase == PhSceneFlowPhase::Ready;
    now.isLed = all->isFollowing(info->flowId);
    now.problem = info->problem;
    return now;
  }

  bool ask(const std::string &flow, Ask what,
           const std::string &stateId) override {
    auto *all = director();
    const auto info = all ? find(*all, flow) : std::nullopt;
    if (!info)
      return false;
    switch (what) {
    case Ask::GoTo:
      return all->goTo(stateId, info->flowId);
    case Ask::Prepare:
      return all->prepare(stateId, info->flowId);
    case Ask::Take:
      return all->take(info->flowId);
    case Ask::LetGo:
      return all->letGo(info->flowId);
    }
    return false;
  }

private:
  static PhSceneDirector *director() {
    return PhEngine::instance().findSubsystem<PhSceneDirector>();
  }
  // With its asset's id, or, for none, the first that is in no other.
  static std::optional<PhSceneFlowInfo> find(const PhSceneDirector &all,
                                             const std::string &flow) {
    const auto asset = flow.empty() ? std::nullopt : all.findSceneAsset(flow);
    for (PhSceneFlowInfo &info : all.flows())
      if (flow.empty() ? info.within.empty()
                       : asset && asset->sceneId == info.flowId)
        return std::move(info);
    return std::nullopt;
  }
};

} // namespace

PhPanelFlows &phScenePanelFlows() {
  static Flows flows;
  return flows;
}
