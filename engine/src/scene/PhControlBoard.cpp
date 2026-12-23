#include "scene/PhControlBoard.hpp"

#include <unordered_map>
#include <utility>

namespace {

struct Board {
  std::mutex mutex;
  std::unordered_map<std::string, std::weak_ptr<const PhControlState>> controls;
};

// Never destroyed: a scene can go after the statics have (as with
// PhPointerRoutes).
Board &board() {
  static Board *instance = new Board;
  return *instance;
}

} // namespace

PhControlState::Reading PhControlState::reading() const {
  std::lock_guard lock(_mutex);
  return _reading;
}

std::shared_ptr<const PhAudioEventLog> PhControlState::notes() const {
  std::lock_guard lock(_mutex);
  return _notes;
}

void PhControlState::setValue(const PhVariant &value) {
  std::lock_guard lock(_mutex);
  _reading.value = value;
  ++_reading.changes;
}

void PhControlState::begin(const PhVariant &value) {
  std::lock_guard lock(_mutex);
  _reading.value = value;
}

void PhControlState::press() {
  std::lock_guard lock(_mutex);
  ++_reading.presses;
  _reading.held = true;
}

void PhControlState::release() {
  std::lock_guard lock(_mutex);
  ++_reading.releases;
  _reading.held = false;
}

void PhControlState::setNotes(std::shared_ptr<const PhAudioEventLog> notes) {
  std::lock_guard lock(_mutex);
  _notes = std::move(notes);
}

void PhControlBoard::post(const std::string &id,
                          const std::shared_ptr<PhControlState> &state) {
  if (id.empty())
    return;
  Board &all = board();
  std::lock_guard lock(all.mutex);
  std::erase_if(all.controls,
                [](const auto &entry) { return entry.second.expired(); });
  all.controls[id] = state;
}

std::shared_ptr<const PhControlState>
PhControlBoard::find(const std::string &id) {
  Board &all = board();
  std::lock_guard lock(all.mutex);
  const auto found = all.controls.find(id);
  return found == all.controls.end() ? nullptr : found->second.lock();
}
