#include "reflection/PhRegistrationBlock.hpp"

#include "reflection/PhTypeRegistry.hpp"

#include <algorithm>
#include <mutex>
#include <utility>
#include <vector>

namespace {

struct Record {
  const PhRegistrationBlock *registration;
  PhRegistrationBlock::Function function;
  std::string owner;
  uint64_t arrival;
  bool inForce = false;
};

struct Records {
  std::mutex mutex;
  // In the order the blocks arrived.
  std::vector<Record> all;
  uint64_t arrivals = 0;
};

// Never destroyed: a library gives its blocks back as it is unmapped, which may
// be as late as the process's own static destructors.
Records &records() {
  static auto *records = new Records();
  return *records;
}

// Whose blocks arrive, and whose block runs, on this thread.
thread_local const std::string *t_collecting = nullptr;
thread_local const std::string *t_running = nullptr;

} // namespace

PhRegistrationBlock::PhRegistrationBlock(Function function) {
  if (!t_collecting) {
    function();
    return;
  }
  _owned = true;
  auto &kept = records();
  const std::lock_guard lock(kept.mutex);
  kept.all.push_back({this, function, *t_collecting, kept.arrivals++});
}

PhRegistrationBlock::~PhRegistrationBlock() {
  if (!_owned)
    return;
  auto &kept = records();
  const std::lock_guard lock(kept.mutex);
  std::erase_if(kept.all, [this](const Record &record) {
    return record.registration == this;
  });
}

PhRegistrationBlock::Scope::Scope(std::string owner)
    : _owner(std::move(owner)), _outer(std::exchange(t_collecting, &_owner)) {
  auto &kept = records();
  const std::lock_guard lock(kept.mutex);
  _firstArrival = kept.arrivals;
}

PhRegistrationBlock::Scope::~Scope() {
  t_collecting = _outer;
  auto &kept = records();
  const std::lock_guard lock(kept.mutex);
  // Blocks came although some were kept: the library is another build of the
  // same plugin, and the one still in the process is not what runs.
  const auto arrived = [this](const Record &record) {
    return record.owner == _owner && record.arrival >= _firstArrival;
  };
  if (std::ranges::any_of(kept.all, arrived))
    std::erase_if(kept.all, [&](const Record &record) {
      return record.owner == _owner && !arrived(record);
    });
}

std::string PhRegistrationBlock::run(const std::string &owner) {
  // Outside the lock: a block is any code.
  std::vector<Function> functions;
  {
    auto &kept = records();
    const std::lock_guard lock(kept.mutex);
    for (Record &record : kept.all)
      if (record.owner == owner && !std::exchange(record.inForce, true))
        functions.push_back(record.function);
  }
  const std::string *outer = std::exchange(t_running, &owner);
  std::string refusal;
  try {
    for (const Function function : functions)
      function();
  } catch (const PhTypeRegistry::Taken &taken) {
    refusal = taken.what();
  }
  t_running = outer;
  if (!refusal.empty())
    withdraw(owner);
  return refusal;
}

void PhRegistrationBlock::withdraw(const std::string &owner) {
  if (owner.empty())
    return;
  {
    auto &kept = records();
    const std::lock_guard lock(kept.mutex);
    for (Record &record : kept.all)
      if (record.owner == owner)
        record.inForce = false;
  }
  PhTypeRegistry::withdraw(owner);
}

void PhRegistrationBlock::setAside(const std::string &owner, bool aside) {
  PhTypeRegistry::setAside(owner, aside);
}

const std::string &PhRegistrationBlock::currentOwner() {
  static const auto *none = new std::string();
  return t_running ? *t_running : *none;
}
