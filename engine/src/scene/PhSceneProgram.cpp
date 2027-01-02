#include "scene/PhSceneProgram.hpp"

#include "core/PhShowClock.hpp"

#include <algorithm>
#include <mutex>
#include <utility>

namespace {

// Who has not asked for so long is stopped, hidden or stuck, and holds up
// nobody.
constexpr int64_t kLooksNs = 1'000'000'000;

struct Shown {
  std::string flowId;
  std::string flowAsset;
  PhProgram program;
};

// What a viewer last said of itself.
struct Looking {
  const PhProgramViewer *viewer = nullptr;
  std::string sceneId;
  std::vector<std::string> flowIds; // the one, and those within it
  bool isPreview = false;
  int64_t lastNs = 0;
  std::vector<PhScenePicture> inHand;

  bool isOf(const std::string &flow) const {
    return std::ranges::find(flowIds, flow) != flowIds.end() &&
           PhShowClock::now() - lastNs < kLooksNs;
  }
};

struct Table {
  std::mutex mutex;
  std::vector<Shown> flows; // as they began
  std::vector<Looking> viewers;

  // ⚠️ Found anew each time: the others come and go in the same list.
  Looking *find(const PhProgramViewer *viewer) {
    const auto it = std::ranges::find(viewers, viewer, &Looking::viewer);
    return it != viewers.end() ? &*it : nullptr;
  }

  // What the flow shows, with what those within it show in their place. Adds
  // whom it came by to `met`; one that is met again shows nothing.
  PhProgram shown(const std::string &flowId,
                  std::vector<std::string> &met) const {
    if (std::ranges::find(met, flowId) != met.end())
      return {};
    met.push_back(flowId);
    const auto it = std::ranges::find(flows, flowId, &Shown::flowId);
    if (it == flows.end())
      return {};
    PhProgram program = it->program;
    const auto within = [&](const PhScenePicture &picture) {
      return shown(std::string(picture.flowId), met);
    };
    if (!program.next.flowId.empty()) {
      const PhProgram its = within(program.next);
      program.next = its.on.isEmpty() ? its.next : its.on;
    }
    if (!program.before.flowId.empty())
      program.before = within(program.before).on;
    if (program.on.flowId.empty())
      return program;
    PhProgram its = within(program.on);
    // Two changes at once are not shown: the inner one is over when this is.
    if (!program.before.isEmpty()) {
      program.on = its.on;
      return program;
    }
    if (!program.next.isEmpty())
      its.next = program.next;
    return its;
  }
};

// Never destroyed: a viewer goes with its scene, which can be after statics.
Table &table() {
  static Table *instance = new Table;
  return *instance;
}

} // namespace

double PhProgram::progress(int64_t nowNs) const {
  const double seconds = change.pictureSeconds();
  if (before.isEmpty() && on.isEmpty())
    return 1.0;
  return seconds > 0.0
             ? std::clamp(static_cast<double>(nowNs - beginNs) * 1e-9 / seconds,
                          0.0, 1.0)
             : 1.0;
}

PhProgramViewer::PhProgramViewer(std::string sceneId) {
  Table &t = table();
  std::lock_guard lock(t.mutex);
  t.viewers.push_back({.viewer = this, .sceneId = std::move(sceneId)});
}

PhProgramViewer::~PhProgramViewer() {
  Table &t = table();
  std::lock_guard lock(t.mutex);
  std::erase_if(t.viewers,
                [this](const Looking &each) { return each.viewer == this; });
}

std::optional<PhProgram> PhProgramViewer::look(const std::string &flowAsset,
                                               bool isPreview) {
  Table &t = table();
  std::lock_guard lock(t.mutex);
  const auto it = std::ranges::find_if(t.flows, [&](const Shown &each) {
    return flowAsset.empty() || each.flowAsset == flowAsset;
  });
  std::optional<PhProgram> program;
  std::vector<std::string> met;
  if (it != t.flows.end())
    program = t.shown(it->flowId, met);
  if (Looking *looking = t.find(this)) {
    looking->flowIds = std::move(met);
    looking->isPreview = isPreview;
    looking->lastNs = PhShowClock::now();
  }
  return program;
}

void PhProgramViewer::setInHand(std::vector<PhScenePicture> pictures) {
  Table &t = table();
  std::lock_guard lock(t.mutex);
  if (Looking *looking = t.find(this))
    looking->inHand = std::move(pictures);
}

void PhSceneProgram::publish(const std::string &flowId,
                             const std::string &flowAsset, PhProgram program) {
  Table &t = table();
  std::lock_guard lock(t.mutex);
  const auto it = std::ranges::find(t.flows, flowId, &Shown::flowId);
  if (it == t.flows.end()) {
    t.flows.push_back({flowId, flowAsset, std::move(program)});
    return;
  }
  it->flowAsset = flowAsset;
  it->program = std::move(program);
}

void PhSceneProgram::forget(const std::string &flowId) {
  Table &t = table();
  std::lock_guard lock(t.mutex);
  std::erase_if(t.flows,
                [&](const Shown &each) { return each.flowId == flowId; });
}

void PhSceneProgram::forgetAll() {
  Table &t = table();
  std::lock_guard lock(t.mutex);
  t.flows.clear();
}

std::optional<PhProgram> PhSceneProgram::find(const std::string &flowId) {
  Table &t = table();
  std::lock_guard lock(t.mutex);
  const auto it = flowId.empty()
                      ? t.flows.begin()
                      : std::ranges::find(t.flows, flowId, &Shown::flowId);
  if (it == t.flows.end())
    return std::nullopt;
  std::vector<std::string> met;
  return t.shown(it->flowId, met);
}

std::vector<std::string> PhSceneProgram::viewersOf(const std::string &flowId) {
  Table &t = table();
  std::lock_guard lock(t.mutex);
  std::vector<std::string> scenes;
  for (const Looking &each : t.viewers)
    if (each.isOf(flowId) && !each.isPreview &&
        std::ranges::find(scenes, each.sceneId) == scenes.end())
      scenes.push_back(each.sceneId);
  return scenes;
}

bool PhSceneProgram::isInHand(const std::string &flowId,
                              const PhScenePicture &picture) {
  Table &t = table();
  std::lock_guard lock(t.mutex);
  return std::ranges::all_of(t.viewers, [&](const Looking &each) {
    return !each.isOf(flowId) ||
           (!picture.flowId.empty() && each.isOf(picture.flowId)) ||
           std::ranges::any_of(each.inHand, [&](const PhScenePicture &held) {
             return held.isSame(picture);
           });
  });
}
