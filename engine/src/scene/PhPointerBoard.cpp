#include "scene/PhPointerBoard.hpp"

#include <algorithm>
#include <unordered_map>
#include <utility>

namespace {

struct Board {
  std::mutex mutex;
  std::unordered_map<std::string, std::weak_ptr<PhPointerWatch>> watches;
};

// Never destroyed: a scene can go after the statics have (as with
// PhControlBoard).
Board &board() {
  static Board *instance = new Board;
  return *instance;
}

} // namespace

PhPointerWatch::Reading PhPointerWatch::reading() const {
  std::lock_guard lock(_mutex);
  return _reading;
}

void PhPointerWatch::hear(const std::string &node,
                          const PhPointerReport &report) {
  const bool over = std::ranges::find(report.over, node) != report.over.end();
  const bool held = std::ranges::find(report.held, node) != report.held.end();
  std::lock_guard lock(_mutex);
  if (over) {
    _reading.position = report.position;
    _reading.normal = report.normal;
    _reading.uv = report.uv;
    _reading.copy = report.copy;
    _reading.part = report.over.front();
    _reading.scrolled += report.scroll;
  } else if (held) {
    _reading.position = report.grabbed;
  }
  if (held)
    _reading.drag = report.grabbed - report.pressedAt;
  if (over ? _over.insert(report.pointer).second
           : _over.erase(report.pointer) != 0)
    ++(over ? _reading.entries : _reading.exits);
  if (held ? _holding.insert(report.pointer).second
           : _holding.erase(report.pointer) != 0)
    ++(held ? _reading.presses : _reading.releases);
  _reading.over = !_over.empty();
  _reading.held = !_holding.empty();
}

std::shared_ptr<const PhPointerWatch>
PhPointerBoard::watch(const std::string &node) {
  if (node.empty())
    return nullptr;
  Board &all = board();
  std::lock_guard lock(all.mutex);
  std::erase_if(all.watches,
                [](const auto &entry) { return entry.second.expired(); });
  auto &known = all.watches[node];
  auto watch = known.lock();
  if (!watch) {
    watch = std::make_shared<PhPointerWatch>();
    known = watch;
  }
  return watch;
}

bool PhPointerBoard::isWatched() {
  Board &all = board();
  std::lock_guard lock(all.mutex);
  return std::ranges::any_of(
      all.watches, [](const auto &entry) { return !entry.second.expired(); });
}

void PhPointerBoard::report(const PhPointerReport &report) {
  std::vector<std::pair<std::string, std::shared_ptr<PhPointerWatch>>> watches;
  {
    Board &all = board();
    std::lock_guard lock(all.mutex);
    for (const auto &[node, watch] : all.watches)
      if (auto alive = watch.lock())
        watches.emplace_back(node, std::move(alive));
  }
  // To every one: a node the pointer has left is one it is not over.
  for (const auto &[node, watch] : watches)
    watch->hear(node, report);
}
