#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// Fires at the times of a cron schedule ("0 9 * * 1-5"), or every so many
// seconds, by the wall clock in local time. Out: "time" (when it fired),
// "unix", "next" (when it fires next), "error" (a schedule that does not read)
// and "fired" (exec). In a workflow (PerEvent) each time starts a run.
//
// A time passed while nothing played (the machine asleep, the project shut) is
// not made up for.
class PH_API PhScheduleNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScheduleNode();
  ~PhScheduleNode() override;

  // Five cron fields; when empty, every interval() seconds.
  const std::string &cron() const;
  void setCron(const std::string &cron);
  double interval() const;
  void setInterval(double seconds);

  void process() override;
  bool needsGraphTick() const override;
  void startRun(const PhVariant &event) override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void give(double unixSeconds);
};
