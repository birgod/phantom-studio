#include "graph/nodes/time/PhScheduleNode.hpp"

#include "core/PhCron.hpp"
#include "core/PhDateTime.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <chrono>
#include <cmath>
#include <map>
#include <optional>

namespace {

double nowSeconds() {
  return std::chrono::duration<double>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

PhVariant dateTimeOf(double unixSeconds) {
  return PhVariant(std::make_shared<PhDateTime>(PhDateTime::fromUnixSeconds(
      static_cast<int64_t>(std::floor(unixSeconds)))));
}

} // namespace

struct PhScheduleNode::Impl {
  std::string cron;
  double interval = 60.0;
  bool playing = false;
  // Unix seconds of the next time; negative while there is none.
  double due = -1.0;
  std::optional<PhCron> schedule;
  std::string error;

  // When it fires after `after`; negative for never.
  double nextAfter(double after) const {
    if (!cron.empty())
      return schedule ? static_cast<double>(schedule->next(
                            static_cast<int64_t>(std::floor(after))))
                      : -1.0;
    return interval > 0.0 ? after + interval : -1.0;
  }

  void read() {
    error.clear();
    schedule.reset();
    if (!cron.empty())
      schedule = PhCron::parse(cron, &error);
    else if (interval <= 0.0)
      error = "No schedule: write a cron schedule or an interval.";
    due = playing ? nextAfter(nowSeconds()) : -1.0;
  }
};

PhScheduleNode::PhScheduleNode() : _impl(std::make_unique<Impl>()) {
  setName("Schedule");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("time", "datetime");
  addOutput("unix", "number");
  addOutput("next", "datetime");
  addOutput("error", "string");
  addExecOutput("fired");
}

PhScheduleNode::~PhScheduleNode() = default;

const std::string &PhScheduleNode::cron() const { return _impl->cron; }
void PhScheduleNode::setCron(const std::string &cron) {
  if (_impl->cron == cron)
    return;
  _impl->cron = cron;
  _impl->read();
  findOutput("error")->setValue(PhVariant(_impl->error));
  notifyPropertyChanged("cron");
}

double PhScheduleNode::interval() const { return _impl->interval; }
void PhScheduleNode::setInterval(double seconds) {
  if (_impl->interval == seconds)
    return;
  _impl->interval = seconds;
  _impl->read();
  findOutput("error")->setValue(PhVariant(_impl->error));
  notifyPropertyChanged("interval");
}

void PhScheduleNode::onStart() {
  PhGraphNode::onStart();
  _impl->playing = triggerRole() != TriggerRole::GivesEvent;
  _impl->read();
  findOutput("error")->setValue(PhVariant(_impl->error));
}

void PhScheduleNode::onStop() {
  _impl->playing = false;
  _impl->due = -1.0;
}

bool PhScheduleNode::needsGraphTick() const { return _impl->playing; }

void PhScheduleNode::give(double unixSeconds) {
  findOutput("time")->setValue(dateTimeOf(unixSeconds));
  findOutput("unix")->setValue(PhVariant(unixSeconds));
}

void PhScheduleNode::startRun(const PhVariant &event) {
  using Values = std::map<std::string, PhVariant>;
  const auto values = event.getAs<Values>();
  const auto unix = values ? values->find("unix") : Values::const_iterator();
  give(values && unix != values->end() ? unix->second.toDouble()
                                       : nowSeconds());
  trigger("fired");
}

void PhScheduleNode::process() {
  if (!_impl->playing)
    return;
  const double now = nowSeconds();
  if (_impl->due >= 0.0 && now >= _impl->due) {
    const double at = _impl->due;
    // Once, however many went by unplayed.
    _impl->due = _impl->nextAfter(std::max(now, at));
    give(at);
    if (triggerRole() == TriggerRole::StartsRuns) {
      auto event = std::make_shared<std::map<std::string, PhVariant>>();
      (*event)["time"] = PhVariant(
          PhDateTime::fromUnixSeconds(static_cast<int64_t>(std::floor(at)))
              .toIso8601());
      (*event)["unix"] = PhVariant(at);
      startRunFor(PhVariant(std::move(event)));
    } else {
      trigger("fired");
    }
  }
  findOutput("next")->setValue(_impl->due >= 0.0 ? dateTimeOf(_impl->due)
                                                 : PhVariant());
}

PH_REGISTRATION {
  PhType<PhScheduleNode>("ScheduleNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Time")
      .type_meta(PhMeta::LiveOnly)
      .type_meta(PhMeta::StartsRuns)
      .type_meta(PhMeta::Description,
                 "Fires at the times of a cron schedule (0 9 * * 1-5 is 9:00 "
                 "on weekdays) or every so many seconds, by the clock in "
                 "local time. In a OneShot Graph Scene each time is a run of "
                 "its own. A "
                 "time passed while the project was not playing is not made "
                 "up for.")
      .property("cron", &PhScheduleNode::cron, &PhScheduleNode::setCron)
      .meta(PhMeta::Description,
            "Five fields, minute hour day month weekday: */15 * * * * every "
            "quarter hour, 30 8 1 * * at 8:30 on the 1st, @daily. Empty: "
            "every interval seconds.")
      .property("interval", &PhScheduleNode::interval,
                &PhScheduleNode::setInterval)
      .meta(PhMeta::Description,
            "Seconds between times, the first one interval after the "
            "start, when there is no cron schedule.")
      .meta(PhMeta::Min, 0.0);
}
