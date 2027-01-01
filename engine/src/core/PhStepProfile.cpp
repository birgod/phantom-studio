#include "core/PhStepProfile.hpp"

#include "core/PhHostClock.hpp"
#include "core/PhObject.hpp"
#include "core/PhObjectRegistry.hpp"

#include <algorithm>
#include <atomic>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <utility>

#if defined(__x86_64__) || defined(_M_X64)
#ifdef _MSC_VER
#include <intrin.h>
#else
#include <x86intrin.h>
#endif
#define PH_TICKS_ARE_THE_CPUS 1
#endif

namespace {

constexpr double kMs = 1e-6;
constexpr int64_t kWindowNs = 500'000'000;
// Told of a slow step.
constexpr size_t kHeaviest = 8;

std::atomic<int> g_watches{0};

// What the inside of a step is timed by, in no unit: a step knows how long it
// took by the clock, and that says what its ticks are worth.
//
// ⚠️ Not the clock itself. A system that has given up on the CPU's counter
// (Linux does when it finds it unsteady, for good until the next start) reads
// it from a chip on the board, at 2.5 us each: twice for each of 1000 objects
// is 5 ms of a step, all of it the measuring's.
int64_t ticks() {
#ifdef PH_TICKS_ARE_THE_CPUS
  return static_cast<int64_t>(__rdtsc());
#else
  return PhHostClock::now();
#endif
}

float toMs(int64_t ns) {
  return static_cast<float>(static_cast<double>(ns) * kMs);
}

// Those of `of` that `total` says are the heaviest, the heaviest first.
template <typename Total>
std::vector<uint32_t> heaviest(std::vector<uint32_t> &of, size_t count,
                               Total total) {
  const auto kept =
      of.begin() + static_cast<ptrdiff_t>(std::min(count, of.size()));
  std::partial_sort(of.begin(), kept, of.end(), [&](uint32_t a, uint32_t b) {
    return total(a) > total(b);
  });
  return {of.begin(), kept};
}

using Works = std::array<int64_t, kPhStepWorks>;

int64_t totalOf(const Works &works) { return works[0] + works[1] + works[2]; }

// An object as the stepping thread counts it: all that is touched of it each
// time it works. There are thousands, and they are gone through in a row.
struct Counted {
  uint64_t serial = 0;
  Works stepTicks{};
  Works windowNs{};
  int64_t longestNs = 0;
};

// What it goes by, for the few that are told of.
struct Named {
  std::string id;
  std::string name;
  std::string typeName;
};

} // namespace

struct PhStepProfile::State {
  mutable std::mutex mutex;
  std::deque<PhStepRecord> steps;
  std::deque<PhSlowStep> slow;
  std::vector<PhStepCost> costs;
  uint64_t lastNumber = 0;
  // What the GPU has done for the step under way, which has no record yet.
  uint64_t runningNumber = 0;
  int64_t runningGpuNs = 0;

  // The stepping thread's alone.
  std::vector<Counted> counted;
  std::vector<Named> names; // of each of `counted`
  std::unordered_map<uint64_t, uint32_t> bySerial;
  // Who did each kind of work the last time, in turn: nearly always the ones
  // that do in this step, which finds them without looking them up. By kind,
  // since a step may leave one out (an update that waits for the physics).
  std::array<std::vector<uint32_t>, kPhStepWorks> turns;
  std::vector<uint32_t> worked; // in the step under way, each once
  // Of what was done before the next step (Before), with `worked`.
  std::array<int64_t, kPhStepParts> partTicksBefore{};
  double solveMsBefore = 0.0;
  uint64_t renames = 0; // PhObjectRegistry::renames
  int64_t windowBeganNs = 0;
  int64_t lastEndNs = 0;
  uint32_t windowSteps = 0;

  // The record of a step that is still kept, under the lock.
  PhStepRecord *find(uint64_t number) {
    if (steps.empty() || number < steps.front().number ||
        number > steps.back().number)
      return nullptr;
    return &steps[number - steps.front().number];
  }

  void forgetCounted() {
    counted.clear();
    names.clear();
    bySerial.clear();
    turns = {};
    worked.clear();
    partTicksBefore = {};
    solveMsBefore = 0.0;
  }

  uint32_t lookUp(const PhObject &object) {
    const uint64_t serial = object.serial();
    const auto [it, isNew] =
        bySerial.try_emplace(serial, static_cast<uint32_t>(counted.size()));
    if (isNew) {
      counted.push_back({.serial = serial});
      names.emplace_back();
    }
    Named &named = names[it->second];
    if (isNew || named.id != object.id())
      named = {object.id(), object.name(), object.typeName()};
    return it->second;
  }

  // Of `works`, in ns or in ticks, `part` being what each is worth in ns.
  PhStepCost told(uint32_t index, const Works &works, double part,
                  double longestNs) const {
    const Named &named = names[index];
    PhStepCost cost{named.id,
                    named.name,
                    named.typeName,
                    {},
                    static_cast<float>(longestNs * kMs)};
    for (size_t i = 0; i < kPhStepWorks; ++i)
      cost.workMs[i] =
          static_cast<float>(static_cast<double>(works[i]) * kMs * part);
    return cost;
  }

  // The window's costs, for another to begin.
  std::vector<PhStepCost> endWindow(int64_t now) {
    std::vector<uint32_t> all;
    all.reserve(counted.size());
    for (uint32_t i = 0; i < counted.size(); ++i)
      if (totalOf(counted[i].windowNs) != 0)
        all.push_back(i);
    std::vector<PhStepCost> costs;
    for (const uint32_t index : heaviest(all, kCosts, [&](uint32_t each) {
           return totalOf(counted[each].windowNs);
         }))
      costs.push_back(told(index, counted[index].windowNs, 1.0 / windowSteps,
                           static_cast<double>(counted[index].longestNs)));
    for (size_t i = 0; i < counted.size();) {
      Counted &each = counted[i];
      if (totalOf(each.windowNs) != 0) {
        each.windowNs = {};
        each.longestNs = 0;
        ++i;
        continue;
      }
      // One that did nothing for a whole window may be gone. The last takes its
      // place.
      bySerial.erase(each.serial);
      if (i + 1 < counted.size()) {
        each = counted.back();
        names[i] = std::move(names.back());
        bySerial[each.serial] = static_cast<uint32_t>(i);
      }
      counted.pop_back();
      names.pop_back();
      turns = {};
    }
    windowBeganNs = now;
    windowSteps = 0;
    return costs;
  }
};

struct PhStepProfile::Step::Running {
  std::shared_ptr<State> state;
  uint64_t number = 0;
  int64_t beganNs = 0;
  double frameMs = 0.0;
  PhStepPart part = PhStepPart::Edits;
  int64_t beganTicks = 0;
  int64_t partBegan = 0;
  std::array<int64_t, kPhStepParts> partTicks{};
  double solveMs = 0.0;
  double heldMs = 0.0;
  bool isAlone = false;
  std::array<size_t, kPhStepWorks> turn{}; // the next of State::turns
  Work *work = nullptr; // the innermost under way

  void go(PhStepPart to, int64_t now) {
    partTicks[static_cast<size_t>(part)] += now - partBegan;
    part = to;
    partBegan = now;
  }
};

namespace {

thread_local void *t_running = nullptr;

} // namespace

PhStepProfile::Watch::Watch() {
  g_watches.fetch_add(1, std::memory_order_relaxed);
}
PhStepProfile::Watch::~Watch() {
  g_watches.fetch_sub(1, std::memory_order_relaxed);
}
bool PhStepProfile::isWatched() {
  return g_watches.load(std::memory_order_relaxed) > 0;
}

PhStepProfile::PhStepProfile() : _state(std::make_shared<State>()) {}
PhStepProfile::~PhStepProfile() = default;

PhStepProfile::Step::Step(PhStepProfile &profile, double frameMs)
    : _outer(static_cast<Running *>(t_running)) {
  // A step within another's (a scene that is drawn for this one) is its own.
  t_running = nullptr;
  if (!isWatched())
    return;
  _running = std::make_unique<Running>();
  _running->state = profile._state;
  _running->frameMs = frameMs;
  State &state = *_running->state;
  {
    std::lock_guard lock(state.mutex);
    _running->number = ++state.lastNumber;
    state.runningNumber = _running->number;
    state.runningGpuNs = 0;
  }
  const int64_t now = PhHostClock::now();
  // Nobody asked meanwhile, or it did not step: what is counted is of then.
  if (now - state.lastEndNs > 2 * kWindowNs) {
    state.forgetCounted();
    state.windowBeganNs = now;
    state.windowSteps = 0;
  }
  // Looked up again, each is asked who it is.
  if (const uint64_t renames = PhObjectRegistry::renames();
      std::exchange(state.renames, renames) != renames)
    state.turns = {};
  _running->partTicks = std::exchange(state.partTicksBefore, {});
  _running->solveMs = std::exchange(state.solveMsBefore, 0.0);
  _running->beganNs = now;
  _running->beganTicks = ticks();
  _running->partBegan = _running->beganTicks;
  t_running = _running.get();
}

void PhStepProfile::Step::letGo() {
  {
    State &state = *_running->state;
    std::lock_guard lock(state.mutex);
    // There is no number without a step.
    --state.lastNumber;
    state.runningNumber = 0;
  }
  t_running = nullptr;
  _running.reset();
}

void PhStepProfile::Step::forget() {
  if (!_running)
    return;
  State &state = *_running->state;
  for (const uint32_t index : state.worked)
    state.counted[index].stepTicks = {};
  state.worked.clear();
  letGo();
}

PhStepProfile::Before::Before(PhStepProfile &profile) {
  if (!t_running && isWatched())
    _step = std::make_unique<Step>(profile, 0.0);
}

PhStepProfile::Before::~Before() {
  if (!_step || !_step->_running)
    return;
  Step::Running &step = *_step->_running;
  step.go(step.part, ticks());
  step.state->partTicksBefore = step.partTicks;
  step.state->solveMsBefore = step.solveMs;
  step.state->lastEndNs = PhHostClock::now();
  _step->letGo();
}

void PhStepProfile::Step::isAlone() {
  if (_running)
    _running->isAlone = true;
}

PhStepProfile::Step::~Step() {
  t_running = _outer;
  if (!_running)
    return;
  Running &step = *_running;
  State &state = *step.state;
  const int64_t nowTicks = ticks();
  const int64_t now = PhHostClock::now();
  step.go(PhStepPart::Rest, nowTicks);
  const double tickNs =
      static_cast<double>(now - step.beganNs) /
      static_cast<double>(std::max<int64_t>(1, nowTicks - step.beganTicks));
  const auto toNs = [&](int64_t of) {
    return static_cast<int64_t>(static_cast<double>(of) * tickNs);
  };

  PhStepRecord record;
  record.number = step.number;
  record.beganNs = step.beganNs;
  record.frameMs = static_cast<float>(step.frameMs);
  record.solveMs = static_cast<float>(step.solveMs);
  record.heldMs = static_cast<float>(step.heldMs);
  record.isAlone = step.isAlone;
  int64_t tookNs = 0;
  for (size_t i = 0; i < kPhStepParts; ++i) {
    const int64_t ns = toNs(step.partTicks[i]);
    record.partMs[i] = toMs(ns);
    if (i != static_cast<size_t>(PhStepPart::Scenes) &&
        i != static_cast<size_t>(PhStepPart::Outputs))
      tookNs += ns;
  }
  record.stepMs = toMs(tookNs);

  PhSlowStep slow;
  if (record.isSlow()) {
    slow.step = record;
    const auto ticksOf = [&](uint32_t index) {
      return totalOf(state.counted[index].stepTicks);
    };
    for (const uint32_t index : heaviest(state.worked, kHeaviest, ticksOf))
      slow.heaviest.push_back(
          state.told(index, state.counted[index].stepTicks, tickNs,
                     static_cast<double>(ticksOf(index)) * tickNs));
  }

  if (step.isAlone) {
    for (Counted &object : state.counted) {
      object.windowNs = {};
      object.longestNs = 0;
    }
    state.windowSteps = 0;
  }
  for (const uint32_t index : state.worked) {
    Counted &object = state.counted[index];
    object.longestNs =
        std::max(object.longestNs, toNs(totalOf(object.stepTicks)));
    for (size_t i = 0; i < kPhStepWorks; ++i)
      object.windowNs[i] += toNs(std::exchange(object.stepTicks[i], 0));
  }
  state.worked.clear();
  ++state.windowSteps;
  state.lastEndNs = now;

  std::vector<PhStepCost> costs;
  const bool windowEnds =
      step.isAlone || now - state.windowBeganNs >= kWindowNs;
  if (windowEnds)
    costs = state.endWindow(now);

  std::lock_guard lock(state.mutex);
  record.gpuMs = toMs(state.runningGpuNs);
  state.runningNumber = 0;
  if (!state.steps.empty() && state.steps.back().number + 1 != record.number)
    state.steps.clear();
  state.steps.push_back(record);
  if (state.steps.size() > kSteps)
    state.steps.pop_front();
  if (record.isSlow()) {
    slow.step.gpuMs = record.gpuMs;
    state.slow.push_front(std::move(slow));
    if (state.slow.size() > kSlowSteps)
      state.slow.pop_back();
  }
  if (windowEnds)
    state.costs = std::move(costs);
}

PhStepProfile::Part::Part(PhStepPart part) : _step(t_running) {
  if (!_step)
    return;
  auto &step = *static_cast<Step::Running *>(_step);
  _before = step.part;
  step.go(part, ticks());
}

PhStepProfile::Part::~Part() {
  if (_step)
    static_cast<Step::Running *>(_step)->go(_before, ticks());
}

void PhStepProfile::enter(PhStepPart part) {
  if (t_running)
    static_cast<Step::Running *>(t_running)->go(part, ticks());
}

void PhStepProfile::solved(double ms) {
  if (t_running)
    static_cast<Step::Running *>(t_running)->solveMs += ms;
}

void PhStepProfile::held(double ms) {
  if (t_running)
    static_cast<Step::Running *>(t_running)->heldMs += ms;
}

PhStepProfile::Work::Work(const PhObject &object, PhStepWork work)
    : _step(t_running) {
  if (!_step)
    return;
  auto &step = *static_cast<Step::Running *>(_step);
  State &state = *step.state;
  std::vector<uint32_t> &turns = state.turns[static_cast<size_t>(work)];
  const size_t turn = step.turn[static_cast<size_t>(work)]++;
  if (turn < turns.size() &&
      state.counted[turns[turn]].serial == object.serial()) {
    _counted = turns[turn];
  } else {
    _counted = state.lookUp(object);
    if (turn < turns.size())
      turns[turn] = _counted;
    else
      turns.push_back(_counted);
  }
  _work = work;
  _outer = step.work;
  step.work = this;
  _began = ticks();
}

PhStepProfile::Work::~Work() {
  if (!_step)
    return;
  const int64_t took = ticks() - _began;
  auto &step = *static_cast<Step::Running *>(_step);
  Counted &counted = step.state->counted[_counted];
  if (totalOf(counted.stepTicks) == 0)
    step.state->worked.push_back(_counted);
  // Never nothing: it is what says the object is listed.
  counted.stepTicks[static_cast<size_t>(_work)] +=
      std::max<int64_t>(1, took - _inner);
  step.work = _outer;
  if (_outer)
    _outer->_inner += took;
}

PhStepProfile::GpuShare PhStepProfile::gpuShare() {
  GpuShare share;
  if (t_running) {
    auto &step = *static_cast<Step::Running *>(t_running);
    share._state = step.state;
    share._number = step.number;
  }
  return share;
}

void PhStepProfile::GpuShare::add(int64_t ns) const {
  const auto state = std::static_pointer_cast<State>(_state.lock());
  if (!state)
    return;
  std::lock_guard lock(state->mutex);
  if (state->runningNumber == _number)
    state->runningGpuNs += ns;
  else if (PhStepRecord *record = state->find(_number))
    record->gpuMs += toMs(ns);
  for (PhSlowStep &slow : state->slow)
    if (slow.step.number == _number) {
      slow.step.gpuMs += toMs(ns);
      break;
    } else if (slow.step.number < _number) {
      break;
    }
}

std::vector<PhStepRecord> PhStepProfile::steps(uint64_t after) const {
  std::lock_guard lock(_state->mutex);
  const auto &steps = _state->steps;
  const auto from =
      std::ranges::upper_bound(steps, after, {}, &PhStepRecord::number);
  return {from, steps.end()};
}

std::vector<PhStepCost> PhStepProfile::costs() const {
  std::lock_guard lock(_state->mutex);
  return _state->costs;
}

std::vector<PhSlowStep> PhStepProfile::slowSteps() const {
  std::lock_guard lock(_state->mutex);
  return {_state->slow.begin(), _state->slow.end()};
}

void PhStepProfile::clear() {
  std::lock_guard lock(_state->mutex);
  _state->steps.clear();
  _state->slow.clear();
  _state->costs.clear();
}
