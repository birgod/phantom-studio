#include "core/PhReadAhead.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <map>
#include <mutex>
#include <set>
#include <stop_token>
#include <thread>
#include <utility>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

// Pieces ahead at most, of one and of all that share a pool: past that it is
// room taken for nothing.
constexpr size_t kAhead = 240;
constexpr size_t kAheadOfAll = 4800;
// One that has not been asked for so long is not being shown.
constexpr auto kShown = std::chrono::seconds(2);

} // namespace

struct PhReadAhead::Impl {
  struct Held {
    Item item;
    size_t bytes = 0;
  };

  size_t count = 0;
  Reader reader;
  uint64_t turn = 0; // another with each source and each release
  std::map<size_t, Held> held;
  size_t heldBytes = 0;
  std::set<size_t> reading, broken;
  size_t readers = 0; // at it, those for what was let go of too
  size_t firstBroken = 0;
  std::string error;

  // What was asked for last: from there on, so many.
  size_t from = 0, most = 0;
  bool isBackwards = false, goesRound = false;
  Clock::time_point asked;

  // The one that is so many on; SIZE_MAX past the end.
  size_t at(size_t step) const {
    if (!goesRound && (isBackwards ? step > from : from + step >= count))
      return SIZE_MAX;
    return isBackwards ? (from + count - step) % count : (from + step) % count;
  }
  // How many on it is; SIZE_MAX for one that is not wanted.
  size_t rankOf(size_t index) const {
    size_t step = 0;
    if (isBackwards)
      step = index <= from ? from - index
             : goesRound   ? from + count - index
                           : SIZE_MAX;
    else
      step = index >= from ? index - from
             : goesRound   ? index + count - from
                           : SIZE_MAX;
    return step < most ? step : SIZE_MAX;
  }
  bool isIdle(size_t index) const {
    return !held.contains(index) && !reading.contains(index) &&
           !broken.contains(index);
  }
  // The soonest that is still to be read, and no later than `before`.
  size_t nextStep(size_t before) const {
    for (size_t step = 0; step < std::min(most, before); ++step) {
      const size_t index = at(step);
      if (index == SIZE_MAX)
        break;
      if (isIdle(index))
        return step;
    }
    return SIZE_MAX;
  }

  void empty() {
    ++turn;
    held.clear();
    heldBytes = 0;
    reading.clear();
    broken.clear();
    error.clear();
    most = 0;
  }
};

struct PhReadAhead::Pool::Impl {
  using Member = PhReadAhead::Impl;

  size_t room;
  size_t threads;
  mutable std::mutex mutex;
  std::condition_variable_any wake;
  std::condition_variable over; // one was read
  std::vector<std::shared_ptr<Member>> members;
  size_t heldBytes = 0, heldCount = 0;
  // Last, to be over before the rest goes.
  std::vector<std::jthread> readers;

  std::pair<std::shared_ptr<Member>, size_t> next() const {
    std::shared_ptr<Member> who;
    size_t soonest = SIZE_MAX;
    for (const auto &member : members)
      if (const size_t step = member->nextStep(soonest); step < soonest) {
        soonest = step;
        who = member;
        if (step == 0)
          break;
      }
    return {who, who ? who->at(soonest) : SIZE_MAX};
  }

  void read(const std::stop_token &stop) {
    std::unique_lock lock(mutex);
    while (wake.wait(lock, stop, [&] { return next().first != nullptr; }) &&
           !stop.stop_requested()) {
      const auto [member, index] = next();
      const uint64_t turn = member->turn;
      const auto reader = member->reader;
      member->reading.insert(index);
      ++member->readers;
      lock.unlock();
      Read read;
      try {
        read = reader(index);
      } catch (const std::exception &failed) {
        read.error = failed.what();
      }
      lock.lock();
      --member->readers;
      if (turn == member->turn) {
        member->reading.erase(index);
        if (read.item) {
          member->heldBytes += read.bytes;
          heldBytes += read.bytes;
          ++heldCount;
          member->held.emplace(index, Member::Held{read.item, read.bytes});
          makeRoom();
        } else {
          if (member->broken.empty()) {
            member->error =
                read.error.empty() ? "it could not be read" : read.error;
            member->firstBroken = index;
          }
          member->broken.insert(index);
        }
      }
      over.notify_all();
    }
  }

  // Without what is wanted last, or not at all; never the first two of one
  // that is shown.
  void makeRoom() {
    const auto now = Clock::now();
    while (heldBytes > room) {
      Member *whose = nullptr;
      size_t which = 0, worst = 0;
      for (const auto &member : members) {
        const bool isShown = now - member->asked < kShown;
        for (const auto &[index, item] : member->held) {
          const size_t rank = isShown ? member->rankOf(index) : SIZE_MAX;
          if (rank < 2 || (whose && rank <= worst))
            continue;
          whose = member.get();
          which = index;
          worst = rank;
          if (rank == SIZE_MAX)
            break;
        }
        if (whose && worst == SIZE_MAX)
          break;
      }
      if (!whose)
        return;
      const auto it = whose->held.find(which);
      whose->heldBytes -= it->second.bytes;
      heldBytes -= it->second.bytes;
      --heldCount;
      whose->held.erase(it);
      // What comes after it has no room either.
      whose->most = std::min(whose->most, worst);
    }
  }

  void empty(Member &member) {
    heldBytes -= member.heldBytes;
    heldCount -= member.held.size();
    member.empty();
  }
};

PhReadAhead::Pool::Pool(size_t room, unsigned threads)
    : _impl(std::make_unique<Impl>()) {
  _impl->room = room;
  _impl->threads = std::max(threads, 1u);
}

PhReadAhead::Pool::~Pool() {
  for (auto &reader : _impl->readers)
    reader.request_stop();
  _impl->readers.clear();
}

void PhReadAhead::Pool::setRoom(size_t bytes) {
  const std::lock_guard lock(_impl->mutex);
  _impl->room = bytes;
}

size_t PhReadAhead::Pool::heldBytes() const {
  const std::lock_guard lock(_impl->mutex);
  return _impl->heldBytes;
}

PhReadAhead::PhReadAhead(std::shared_ptr<Pool> pool)
    : _pool(std::move(pool)), _impl(std::make_shared<Impl>()) {
  const std::lock_guard lock(_pool->_impl->mutex);
  _pool->_impl->members.push_back(_impl);
}

PhReadAhead::~PhReadAhead() {
  auto &pool = *_pool->_impl;
  std::unique_lock lock(pool.mutex);
  pool.empty(*_impl);
  std::erase(pool.members, _impl);
  pool.over.wait(lock, [&] { return _impl->readers == 0; });
}

void PhReadAhead::setSource(size_t count, Reader reader) {
  auto &pool = *_pool->_impl;
  const std::lock_guard lock(pool.mutex);
  pool.empty(*_impl);
  _impl->count = count;
  _impl->reader = std::move(reader);
}

size_t PhReadAhead::count() const {
  const std::lock_guard lock(_pool->_impl->mutex);
  return _impl->count;
}

PhReadAhead::Item PhReadAhead::get(size_t index, bool isBackwards,
                                   bool goesRound) {
  auto &pool = *_pool->_impl;
  Impl &d = *_impl;
  Item found;
  {
    const std::lock_guard lock(pool.mutex);
    if (index >= d.count || !d.reader)
      return nullptr;
    if (const auto it = d.held.find(index); it != d.held.end())
      found = it->second.item;
    const auto now = Clock::now();
    d.asked = now;
    const size_t shown = static_cast<size_t>(
        std::ranges::count_if(pool.members, [&](const auto &member) {
          return now - member->asked < kShown;
        }));
    // As many as there will be room for, if they are like those there are; and
    // not quite, or the last would be read and dropped again and again.
    const size_t each =
        pool.heldCount == 0
            ? 0
            : std::max<size_t>(pool.heldBytes / pool.heldCount, 1);
    const size_t fit =
        each ? pool.room / each * 4 / 5 / shown : size_t(pool.threads);
    d.from = index;
    d.isBackwards = isBackwards;
    d.goesRound = goesRound;
    d.most = std::min({d.count, kAhead, std::max<size_t>(fit, 2),
                       std::max<size_t>(kAheadOfAll / shown, 2)});
    if (d.nextStep(SIZE_MAX) == SIZE_MAX)
      return found;
    if (pool.readers.size() < pool.threads &&
        pool.readers.size() < d.count + pool.members.size() - 1)
      pool.readers.emplace_back(
          [&pool](const std::stop_token &stop) { pool.read(stop); });
  }
  pool.wake.notify_all();
  return found;
}

PhReadAhead::Item PhReadAhead::find(size_t index) const {
  const std::lock_guard lock(_pool->_impl->mutex);
  const auto it = _impl->held.find(index);
  return it != _impl->held.end() ? it->second.item : nullptr;
}

bool PhReadAhead::isBroken(size_t index) const {
  const std::lock_guard lock(_pool->_impl->mutex);
  return _impl->broken.contains(index);
}

size_t PhReadAhead::brokenIndex() const {
  const std::lock_guard lock(_pool->_impl->mutex);
  return _impl->firstBroken;
}

std::string PhReadAhead::error() const {
  const std::lock_guard lock(_pool->_impl->mutex);
  return _impl->error;
}

size_t PhReadAhead::heldBytes() const {
  const std::lock_guard lock(_pool->_impl->mutex);
  return _impl->heldBytes;
}

void PhReadAhead::release() {
  const std::lock_guard lock(_pool->_impl->mutex);
  _pool->_impl->empty(*_impl);
}
