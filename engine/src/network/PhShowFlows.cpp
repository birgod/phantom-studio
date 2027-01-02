#include "network/PhShowFlows.hpp"

#include "PhEngine.hpp"
#include "core/PhShowClock.hpp"
#include "network/PhShowBytes.hpp"
#include "network/PhShowGroup.hpp"
#include "network/PhShowPlayback.hpp"

#include <utility>

namespace {

constexpr std::string_view kBegins = "flow";

// From this machine's clock to the leader's.
int64_t offsetTo(const PhShowGroup &group) {
  const int64_t here = PhShowClock::now();
  return group.leaderTime(here) - here;
}

PhSceneDirector *director() {
  return PhEngine::instance().findSubsystem<PhSceneDirector>();
}

} // namespace

uint64_t PhShowFlows::keyOf(std::string_view path) {
  return phShowKey("flow " + std::string(path));
}

std::string PhShowFlows::toBytes(const PhSceneFlowLead &lead,
                                 int64_t offsetNs) {
  PhShowWriter bytes(kBegins);
  bytes.text(lead.stateId)
      .text(lead.wayId)
      .number(lead.turn)
      .number(static_cast<uint8_t>(lead.isStarted))
      .number(lead.takenNs != 0 ? lead.takenNs + offsetNs : int64_t{0})
      .text(lead.heldId);
  return bytes.take();
}

std::optional<PhSceneFlowLead> PhShowFlows::fromBytes(std::string_view bytes,
                                                      int64_t offsetNs) {
  if (!bytes.starts_with(kBegins))
    return std::nullopt;
  PhShowReader reader(bytes.substr(kBegins.size()));
  PhSceneFlowLead lead;
  lead.stateId = reader.text();
  lead.wayId = reader.text();
  lead.turn = reader.number<uint64_t>();
  lead.isStarted = reader.number<uint8_t>() != 0;
  lead.takenNs = reader.number<int64_t>();
  if (lead.takenNs != 0)
    lead.takenNs += offsetNs;
  lead.heldId = reader.text();
  return reader.isWhole() ? std::optional(std::move(lead)) : std::nullopt;
}

void PhShowFlows::lead(PhShowGroup &group, const Paths &flows) {
  PhSceneDirector *all = director();
  if (!all)
    return;
  all->setLeading(true);
  all->follow({});
  const int64_t offset = offsetTo(group);
  std::set<uint64_t> told;
  for (const auto &[flowId, lead] : all->leads())
    if (const auto path = flows.find(flowId); path != flows.end()) {
      const uint64_t key = keyOf(path->second);
      if (group.share(key, toBytes(lead, offset)))
        told.insert(key);
    }
  for (const uint64_t key : _told)
    if (!told.contains(key))
      group.share(key, {});
  _told = std::move(told);
}

void PhShowFlows::follow(const PhShowGroup &group, const Paths &flows) {
  PhSceneDirector *all = director();
  if (!all)
    return;
  all->setLeading(false);
  std::map<std::string, PhSceneFlowLead> leads;
  // One whose leader is gone goes on by itself.
  if (group.state() == PhShowGroupState::Following && group.isClockKnown()) {
    const auto shared = group.shared();
    const int64_t offset = -offsetTo(group);
    for (const auto &[flowId, path] : flows) {
      const uint64_t key = keyOf(path);
      for (const PhShowValues &values : shared)
        if (values.key == key)
          if (auto lead = fromBytes(*values.bytes, offset))
            leads[flowId] = std::move(*lead);
    }
  }
  all->follow(std::move(leads));
}

void PhShowFlows::leave() {
  _told.clear();
  if (PhSceneDirector *all = director()) {
    all->setLeading(false);
    all->follow({});
  }
}
