#include "core/PhActivity.hpp"

#include "core/PhHostClock.hpp"

#include <algorithm>
#include <map>
#include <mutex>
#include <utility>

namespace {

struct Activities {
  std::mutex mutex;
  uint64_t lastId = 0;
  std::map<uint64_t, PhActivity::Info> all; // by id, so in the order they began
};

// Never destroyed: a thread may finish its work after everything else.
Activities &activities() {
  static Activities *const kept = new Activities;
  return *kept;
}

} // namespace

PhActivity::PhActivity(std::string title) {
  Activities &there = activities();
  std::lock_guard lock(there.mutex);
  _id = ++there.lastId;
  there.all.emplace(_id, Info{.id = _id,
                              .title = std::move(title),
                              .part = -1.0,
                              .beganNs = PhHostClock::now()});
}

PhActivity::~PhActivity() {
  Activities &there = activities();
  std::lock_guard lock(there.mutex);
  there.all.erase(_id);
}

void PhActivity::setPart(double part) {
  Activities &there = activities();
  std::lock_guard lock(there.mutex);
  there.all.at(_id).part = std::min(part, 1.0);
}

std::vector<PhActivity::Info> PhActivity::current() {
  Activities &there = activities();
  std::lock_guard lock(there.mutex);
  std::vector<Info> infos;
  infos.reserve(there.all.size());
  for (const auto &[id, info] : there.all)
    infos.push_back(info);
  return infos;
}
