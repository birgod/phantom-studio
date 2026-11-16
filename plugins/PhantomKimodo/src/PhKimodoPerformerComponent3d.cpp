#include "PhKimodoPerformerComponent3d.hpp"

#include <reflection/PhReflection.hpp>
#include <scene/3d/PhNode3d.hpp>
#include "PhKimodoPerformance.hpp"
#include "PhKimodoRuntime.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <format>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace {

// Workers of performers that stopped while generating: they finish that part
// and end; the plugin joins them before it goes.
std::mutex gRetiringMutex;
std::vector<std::jthread> gRetiring;

} // namespace

struct PhKimodoPerformerComponent3d::Impl {
  // Settings, on the scene's thread.
  std::string prompt;
  std::string idlePrompt = "a person stands still and breathes calmly";
  double seconds = 3.0;
  int diffusionSteps = 10;
  double lead = 1.0;
  int seed = 0;

  // Shared with the worker.
  struct Shared {
    std::mutex mutex;
    std::condition_variable wake;
    PhKimodoPerformerComponent3d *owner = nullptr;
    PhKimodoPerformance performance;
    std::deque<std::string> queue;
    PhDiagnostic status = PhDiagnostic::info("Not playing.");
    // A copy of the settings, as of the last change.
    std::string idlePrompt;
    double seconds = 3.0;
    int diffusionSteps = 10;
    double lead = 1.0;
    uint64_t seed = 0;
    PhKimodoConfig config;
  };
  std::shared_ptr<Shared> shared = std::make_shared<Shared>();
  std::jthread worker;

  // The figure's joints by the performance's joint index; resolved once the
  // first part says what the joints are.
  std::vector<PhNode3d *> nodes;
  int root = -1;
  PhKimodoPerformance::Pose pose;

  void sync() {
    const std::lock_guard lock(shared->mutex);
    shared->idlePrompt = idlePrompt;
    shared->seconds = seconds;
    shared->diffusionSteps = diffusionSteps;
    shared->lead = lead;
    shared->wake.notify_all();
  }

  static void say(Shared &s, PhDiagnostic status) {
    PhKimodoPerformerComponent3d *owner = nullptr;
    {
      const std::lock_guard lock(s.mutex);
      s.status = std::move(status);
      owner = s.owner;
    }
    if (owner)
      owner->notifyPropertyChanged("status");
  }

  static void run(std::stop_token stop, std::shared_ptr<Shared> s) {
    const auto runtime = PhKimodoRuntime::instance();
    while (!stop.stop_requested()) {
      PhKimodoRequest request;
      PhKimodoConfig config;
      PhBvhTake base;
      std::string prompt;
      {
        std::unique_lock lock(s->mutex);
        const auto needed = [&] {
          return s->performance.empty() || s->performance.ahead() < s->lead;
        };
        s->wake.wait(lock, [&] {
          return stop.stop_requested() ||
                 (needed() && (!s->queue.empty() || !s->idlePrompt.empty()));
        });
        if (stop.stop_requested())
          return;
        if (!s->queue.empty()) {
          prompt = s->queue.front();
          s->queue.pop_front();
        } else {
          prompt = s->idlePrompt;
        }
        request.segments = {{prompt, s->seconds}};
        request.seed = s->seed++;
        request.diffusionSteps = s->diffusionSteps;
        config = s->config;
        base = s->performance.last();
      }
      say(*s, PhDiagnostic::info(std::format("Generating \"{}\"...", prompt)));

      PhKimodoPlacement placement;
      const bool continues = base.frameCount() > 0;
      if (continues)
        request.constraints = {phKimodoPoseConstraint(
            base, 0, 0.0, PhKimodoConstraintKind::FullBody, true, &placement)};
      PhKimodoResult result = runtime->generate(config, request);
      if (!result.error.empty()) {
        say(*s, PhDiagnostic::error(result.error));
        // Not again at once: the same error would come back.
        std::unique_lock lock(s->mutex);
        s->wake.wait_for(lock, std::chrono::seconds(5),
                         [&] { return stop.stop_requested(); });
        continue;
      }
      if (continues)
        phKimodoPlace(result.take, placement);
      {
        const std::lock_guard lock(s->mutex);
        s->performance.append(result.take, continues);
      }
      say(*s, PhDiagnostic::ok(std::format("Playing \"{}\".", prompt)));
    }
  }

  void stopWorker() {
    if (!worker.joinable())
      return;
    worker.request_stop();
    shared->wake.notify_all();
    // A generation is not cut short: it ends on its own, and is joined when
    // the plugin goes.
    const std::lock_guard lock(gRetiringMutex);
    gRetiring.push_back(std::move(worker));
  }
};

PhKimodoPerformerComponent3d::PhKimodoPerformerComponent3d()
    : _impl(std::make_shared<Impl>()) {
  setName("Kimodo Performer");
  _impl->shared->owner = this;
  _impl->sync();
}

PhKimodoPerformerComponent3d::~PhKimodoPerformerComponent3d() {
  {
    const std::lock_guard lock(_impl->shared->mutex);
    _impl->shared->owner = nullptr;
  }
  _impl->stopWorker();
}

void PhKimodoPerformerComponent3d::joinAll() {
  std::vector<std::jthread> retiring;
  {
    const std::lock_guard lock(gRetiringMutex);
    retiring.swap(gRetiring);
  }
  for (auto &worker : retiring)
    if (worker.joinable())
      worker.join();
}

const std::string &PhKimodoPerformerComponent3d::getPrompt() const {
  return _impl->prompt;
}
void PhKimodoPerformerComponent3d::setPrompt(const std::string &prompt) {
  if (_impl->prompt == prompt)
    return;
  _impl->prompt = prompt;
  notifyPropertyChanged("prompt");
  if (!prompt.empty())
    perform(prompt);
}

const std::string &PhKimodoPerformerComponent3d::getIdlePrompt() const {
  return _impl->idlePrompt;
}
void PhKimodoPerformerComponent3d::setIdlePrompt(const std::string &prompt) {
  if (_impl->idlePrompt == prompt)
    return;
  _impl->idlePrompt = prompt;
  _impl->sync();
  notifyPropertyChanged("idlePrompt");
}

double PhKimodoPerformerComponent3d::getSeconds() const {
  return _impl->seconds;
}
void PhKimodoPerformerComponent3d::setSeconds(double seconds) {
  seconds = std::clamp(seconds, 1.0, PhKimodoRuntime::kMaxSegmentSeconds);
  if (_impl->seconds == seconds)
    return;
  _impl->seconds = seconds;
  _impl->sync();
  notifyPropertyChanged("seconds");
}

int PhKimodoPerformerComponent3d::getDiffusionSteps() const {
  return _impl->diffusionSteps;
}
void PhKimodoPerformerComponent3d::setDiffusionSteps(int steps) {
  steps = std::max(0, steps);
  if (_impl->diffusionSteps == steps)
    return;
  _impl->diffusionSteps = steps;
  _impl->sync();
  notifyPropertyChanged("diffusionSteps");
}

double PhKimodoPerformerComponent3d::getLead() const { return _impl->lead; }
void PhKimodoPerformerComponent3d::setLead(double seconds) {
  seconds = std::clamp(seconds, 0.0, 30.0);
  if (_impl->lead == seconds)
    return;
  _impl->lead = seconds;
  _impl->sync();
  notifyPropertyChanged("lead");
}

int PhKimodoPerformerComponent3d::getSeed() const { return _impl->seed; }
void PhKimodoPerformerComponent3d::setSeed(int seed) {
  seed = std::max(0, seed);
  if (_impl->seed == seed)
    return;
  _impl->seed = seed;
  notifyPropertyChanged("seed");
}

void PhKimodoPerformerComponent3d::perform(const std::string &prompt) {
  if (prompt.empty())
    return;
  {
    const std::lock_guard lock(_impl->shared->mutex);
    _impl->shared->queue.push_back(prompt);
    _impl->shared->wake.notify_all();
  }
  notifyPropertyChanged("queued");
}

void PhKimodoPerformerComponent3d::clearQueue() {
  {
    const std::lock_guard lock(_impl->shared->mutex);
    _impl->shared->queue.clear();
  }
  notifyPropertyChanged("queued");
}

int PhKimodoPerformerComponent3d::getQueued() const {
  const std::lock_guard lock(_impl->shared->mutex);
  return static_cast<int>(_impl->shared->queue.size());
}

PhDiagnostic PhKimodoPerformerComponent3d::getStatus() const {
  const std::lock_guard lock(_impl->shared->mutex);
  return _impl->shared->status;
}

void PhKimodoPerformerComponent3d::onStart() {
  _impl->stopWorker();
  // A fresh start: what a worker still finishing for the last run writes
  // goes to the old state, which no one reads. Prompts waiting carry over.
  auto fresh = std::make_shared<Impl::Shared>();
  {
    const std::lock_guard lock(_impl->shared->mutex);
    _impl->shared->owner = nullptr;
    fresh->queue = _impl->shared->queue;
  }
  fresh->owner = this;
  fresh->config = phKimodoConfig();
  fresh->seed = static_cast<uint64_t>(_impl->seed);
  _impl->shared = std::move(fresh);
  _impl->sync();
  _impl->nodes.clear();
  _impl->root = -1;
  _impl->worker = std::jthread(Impl::run, _impl->shared);
}

void PhKimodoPerformerComponent3d::onStop() {
  _impl->stopWorker();
  Impl::say(*_impl->shared, PhDiagnostic::info("Not playing."));
}

void PhKimodoPerformerComponent3d::onUpdate(double deltaTime) {
  PhNode3d *figure = getNode();
  if (!figure)
    return;
  {
    const std::lock_guard lock(_impl->shared->mutex);
    auto &performance = _impl->shared->performance;
    performance.advance(deltaTime);
    if (!performance.pose(_impl->pose))
      return;
    if (_impl->nodes.empty()) {
      // The figure's joints, by the names the performance's have.
      const auto &joints = performance.joints();
      _impl->nodes.resize(joints.size(), nullptr);
      for (size_t j = 0; j < joints.size(); ++j) {
        _impl->nodes[j] = figure->findChild(joints[j].name, true);
        if (joints[j].parent < 0)
          _impl->root = static_cast<int>(j);
      }
    }
    // More room for the next part.
    if (performance.ahead() < _impl->lead)
      _impl->shared->wake.notify_all();
  }
  for (size_t j = 0; j < _impl->nodes.size(); ++j) {
    PhNode3d *node = _impl->nodes[j];
    if (!node || j >= _impl->pose.rotations.size())
      continue;
    node->transform().setRotation(_impl->pose.rotations[j]);
    if (static_cast<int>(j) == _impl->root)
      node->transform().setPosition(_impl->pose.root);
  }
}

PH_REGISTRATION {
  PhType<PhKimodoPerformerComponent3d>("KimodoPerformerComponent3d")
      .module("Kimodo")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Kinematics")
      .type_meta(PhMeta::Description,
                 "Moves the figure with motion Kimodo generates as it plays: "
                 "each prompt is the next part, continuing from where the "
                 "motion is. Put it on a figure made from a Kimodo motion and "
                 "retarget a character onto that figure.")
      .property("prompt", &PhKimodoPerformerComponent3d::getPrompt,
                &PhKimodoPerformerComponent3d::setPrompt)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Write a prompt to perform it next (a graph's Set Property, from "
            "an LLM's answer, say). In English.")
      .property("idlePrompt", &PhKimodoPerformerComponent3d::getIdlePrompt,
                &PhKimodoPerformerComponent3d::setIdlePrompt)
      .meta(PhMeta::Description,
            "What the figure does while no prompt waits. Empty: it holds its "
            "last pose.")
      .property("seconds", &PhKimodoPerformerComponent3d::getSeconds,
                &PhKimodoPerformerComponent3d::setSeconds)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 10.0)
      .meta(PhMeta::Description,
            "How long each part is: shorter answers sooner, longer looks "
            "steadier.")
      .property("diffusionSteps",
                &PhKimodoPerformerComponent3d::getDiffusionSteps,
                &PhKimodoPerformerComponent3d::setDiffusionSteps)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 200)
      .meta(PhMeta::Description,
            "Denoising steps per part: fewer keeps up better, more is finer. "
            "0: the Kimodo settings'.")
      .property("lead", &PhKimodoPerformerComponent3d::getLead,
                &PhKimodoPerformerComponent3d::setLead)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 30.0)
      .meta(PhMeta::Description,
            "How far ahead of playing the next part starts being generated, "
            "in seconds of motion. Further keeps a slow GPU from stopping, "
            "and a new prompt waits behind more.")
      .property("seed", &PhKimodoPerformerComponent3d::getSeed,
                &PhKimodoPerformerComponent3d::setSeed)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Where the parts' seeds start: the same prompts from the same "
            "seed make the same performance.")
      .readonly_property("queued", &PhKimodoPerformerComponent3d::getQueued)
      .meta(PhMeta::Transient, true)
      .readonly_property("status", &PhKimodoPerformerComponent3d::getStatus)
      .meta(PhMeta::Transient, true)
      .method("perform", &PhKimodoPerformerComponent3d::perform)
      .meta(PhMeta::Description, "Performs `prompt` after those waiting.")
      .method("clearQueue", &PhKimodoPerformerComponent3d::clearQueue)
      .meta(PhMeta::Description, "Forgets the prompts waiting.");
}
