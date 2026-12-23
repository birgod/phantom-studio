#pragma once

#include "core/PhRef.hpp"
#include "graph/PhGraphNode.hpp"
#include "math/PhTween.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhSnapshotsResource;

// Brings a snapshot back when triggered, at once or over `duration`. `done`
// comes as everything has got there; a trigger meanwhile starts out from where
// things are, and `done` then comes once, for the last.
class PH_API PhRecallSnapshotNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRecallSnapshotNode();
  ~PhRecallSnapshotNode() override;

  PhRef<PhSnapshotsResource> snapshots() const;
  void setSnapshots(PhRef<PhSnapshotsResource> snapshots);
  // Which, unless the `name` pin says.
  const std::string &snapshot() const;
  void setSnapshot(const std::string &name);
  std::string snapshotOptions() const;

  double duration() const;
  void setDuration(double seconds);
  PhTweenEasing easing() const;
  void setEasing(PhTweenEasing easing);

  void process() override;
  bool needsGraphTick() const override;
  std::string failureMessage() const override;

protected:
  void onStart() override;
  void onStop() override;
};

// Stores a snapshot when triggered, in place of the one of that name.
class PH_API PhStoreSnapshotNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhStoreSnapshotNode();
  ~PhStoreSnapshotNode() override;

  PhRef<PhSnapshotsResource> snapshots() const;
  void setSnapshots(PhRef<PhSnapshotsResource> snapshots);
  const std::string &snapshot() const;
  void setSnapshot(const std::string &name);
  std::string snapshotOptions() const;

  void process() override;
  std::string failureMessage() const override;

protected:
  void onStart() override;
};

// Goes between the snapshots with `position`: 0 is the first, 1.5 halfway from
// the second to the third. While it does not move it leaves things alone.
class PH_API PhMorphSnapshotsNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMorphSnapshotsNode();
  ~PhMorphSnapshotsNode() override;

  PhRef<PhSnapshotsResource> snapshots() const;
  void setSnapshots(PhRef<PhSnapshotsResource> snapshots);

  void process() override;
  std::string failureMessage() const override;

protected:
  void onStart() override;
};
