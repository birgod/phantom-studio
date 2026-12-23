#pragma once

#include <core/PhDiagnostic.hpp>
#include <core/PhRef.hpp>
#include <scene/3d/PhComponent3d.hpp>

#include <memory>
#include <string>

class PhNode3d;
class PhPsnSenderResource;

// Sends its node as a tracker of a PSN Sender: a lighting desk aims at a
// performer an animation, a body tracker or a person's hand moves through this
// scene. Where the node is at the end of every step, once everything has moved
// it, stopped or playing; not while the node or the component is off.
//
// The place is the node's from Origin (the stage's own zero; none: the
// world), whose x is right, y up and z the depth, as PosiStageNet has them.
class PhPsnTrackerComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPsnTrackerComponent3d();
  ~PhPsnTrackerComponent3d() override;

  PhPsnTrackerComponent3d(const PhPsnTrackerComponent3d &) = delete;
  PhPsnTrackerComponent3d &operator=(const PhPsnTrackerComponent3d &) = delete;

  PhRef<PhPsnSenderResource> sender() const;
  void setSender(PhRef<PhPsnSenderResource> sender);
  int trackerId() const;
  void setTrackerId(int id);
  // Empty: the node's name.
  const std::string &trackerName() const;
  void setTrackerName(const std::string &name);
  PhRef<PhNode3d> origin() const;
  void setOrigin(PhRef<PhNode3d> origin);

  PhDiagnostic status() const;

  bool hasLiveContent() const override;
  void lateUpdateContent() override;
  void onActiveInHierarchyChanged(bool active) override;

protected:
  void onUnload() override;

private:
  void withdraw();
};
