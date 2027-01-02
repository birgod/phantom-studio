#include "scene/PhSceneWiring.hpp"

#include "core/PhShowClock.hpp"

#include <algorithm>
#include <map>
#include <mutex>
#include <utility>

namespace {

// Who has not asked for so long is stopped, hidden or stuck, and holds up
// nobody.
constexpr int64_t kLooksNs = 1'000'000'000;

// What an input last said of itself.
struct Looking {
  PhScenePicture inHand;
  int64_t lastNs = 0;
};

struct Table {
  std::mutex mutex;
  // By the scene and the input: a copy of a scene has the same inputs.
  using Key = std::pair<std::string, std::string>;
  std::map<Key, PhScenePicture> wires;
  std::map<Key, Looking> inputs;
};

// Never destroyed: an input goes with its scene, which can be after statics.
Table &table() {
  static Table *instance = new Table;
  return *instance;
}

} // namespace

void PhSceneWiring::publish(std::vector<Wire> wires) {
  Table &t = table();
  std::lock_guard lock(t.mutex);
  t.wires.clear();
  for (Wire &wire : wires)
    t.wires[{std::move(wire.sceneId), std::move(wire.inputId)}] =
        std::move(wire.picture);
}

std::optional<PhScenePicture>
PhSceneWiring::look(const std::string &sceneId, const std::string &inputId,
                    const PhScenePicture &inHand) {
  Table &t = table();
  std::lock_guard lock(t.mutex);
  t.inputs[{sceneId, inputId}] = {inHand, PhShowClock::now()};
  const auto it = t.wires.find({sceneId, inputId});
  return it != t.wires.end() ? std::optional(it->second) : std::nullopt;
}

void PhSceneWiring::leave(const std::string &sceneId,
                          const std::string &inputId) {
  Table &t = table();
  std::lock_guard lock(t.mutex);
  t.inputs.erase({sceneId, inputId});
}

bool PhSceneWiring::isInHand(const std::string &sceneId) {
  Table &t = table();
  std::lock_guard lock(t.mutex);
  const int64_t now = PhShowClock::now();
  return std::ranges::all_of(t.inputs, [&](const auto &each) {
    const auto &[input, looking] = each;
    if (input.first != sceneId || now - looking.lastNs >= kLooksNs)
      return true;
    const auto wire = t.wires.find(input);
    return wire == t.wires.end() ||
           // Of its own scene it shows nothing, and waits for nothing.
           wire->second.sceneId == sceneId ||
           wire->second.isSame(looking.inHand);
  });
}