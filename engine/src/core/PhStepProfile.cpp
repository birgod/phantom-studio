#include "core/PhStepProfile.hpp"

#include "core/PhHostClock.hpp"
#include "core/PhObject.hpp"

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

template <typename T, typename Heavier>
void keepHeaviest(std::vector<T> &of, size_t count, Heavier heavier) {
  const size_t kept = std::min(count, of.size());
  std::partial_sort(of.begin(), of.begin() + static_cast<ptrdiff_t>(kept),
                    of.end(), heavier);
  of.resize(kept);
}

// An object as the stepping thread counts it.
struct Counted {
  std::string id;
  std::string name;
  std::string typeName;
  std::array<int64_t, kPhStepWorks> stepTicks{};
  std::array<int64_t, kPhStepWorks> windowNs{};
  int64_t longestNs = 0;

  int64_t stepTotal() const {
    return stepTicks[0] + stepTicks[1] + stepTicks[2];
  }

  // Of `ns`, or of ticks, `part` being what each is worth.
  PhStepCost told(const std::array<int64_t, kPhStepWorks> &ns, double part,
                  double longest) const {
    PhStepCost cost{id, name, typeName, {}, static_cast<float>(longest * kMs)};
    for (size_t i = 0; i < kPhStepWorks; ++i)
      cost.workMs[i] =
          static_cast<float>(static_cast<double>(ns[i]) * kMs * part);
    return cost;
  }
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

  // The stepping thread's alone. By address, and by id where the address was
  // another object's before.
  std::unordered_map<const PhObject *, Counted> counted;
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
  std::vector<Counted *> worked;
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
    state.counted.clear();
    state.windowBeganNs = now;
    state.windowSteps = 0;
  }
  _running->beganNs = now;
  _running->beganTicks = ticks();
  _running->partBegan = _running->beganTicks;
  t_running = _running.get();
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
    for (const Counted *object : step.worked)
      slow.heaviest.push_back(
          object->told(object->stepTicks, tickNs,
                       static_cast<double>(object->stepTotal()) * tickNs));
    keepHeaviest(slow.heaviest, kHeaviest,
                 [](const PhStepCost &a, const PhStepCost &b) {
                   return a.totalMs() > b.totalMs();
                 });
  }

  for (Counted *object : step.worked) {
    object->longestNs = std::max(object->longestNs, toNs(object->stepTotal()));
    for (size_t i = 0; i < kPhStepWorks; ++i)
      object->windowNs[i] += toNs(std::exchange(object->stepTicks[i], 0));
  }
  ++state.windowSteps;
  state.lastEndNs = now;

  std::vector<PhStepCost> costs;
  const bool windowEnds = now - state.windowBeganNs >= kWindowNs;
  if (windowEnds) {
    std::vector<const Counted *> heaviest;
    heaviest.reserve(state.counted.size());
    for (const auto &[_, object] : state.counted)
      heaviest.push_back(&object);
    const auto windowTotal = [](const Counted *object) {
      return object->windowNs[0] + object->windowNs[1] + object->windowNs[2];
    };
    keepHeaviest(heaviest, kCosts, [&](const Counted *a, const Counted *b) {
      return windowTotal(a) > windowTotal(b);
    });
    costs.reserve(heaviest.size());
    for (const Counted *object : heaviest)
      costs.push_back(object->told(object->windowNs, 1.0 / state.windowSteps,
                                   static_cast<double>(object->longestNs)));
    // One that did nothing for a whole window may be gone.
    std::erase_if(state.counted, [&](const auto &entry) {
      return windowTotal(&entry.second) == 0;
    });
    for (auto &[_, object] : state.counted) {
      object.windowNs = {};
      object.longestNs = 0;
    }
    state.windowBeganNs = now;
    state.windowSteps = 0;
  }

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

PhStepProfile::Work::Work(const PhObject &object, PhStepWork work)
    : _step(t_running) {
  if (!_step)
    return;
  auto &step = *static_cast<Step::Running *>(_step);
  auto &counted = step.state->counted;
  auto it = counted.find(&object);
  if (it == counted.end() || it->second.id != object.id()) {
    // ⚠️ Replaced in place where another object was here before: what it did in
    // this very step may be listed already.
    if (it == counted.end())
      it = counted.emplace(&object, Counted{}).first;
    it->second.id = object.id();
    it->second.name = object.name();
    it->second.typeName = object.typeName();
  }
  _cost = &it->second;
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
  auto &counted = *static_cast<Counted *>(_cost);
  if (counted.stepTotal() == 0)
    step.worked.push_back(&counted);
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
