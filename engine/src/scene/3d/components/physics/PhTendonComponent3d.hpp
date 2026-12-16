#pragma once

#include "math/PhVector.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhPhysicsSettingsResource.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <string>
#include <vector>

// A 2-point spatial tendon (string/cable) tying an anchor on body A to an
// anchor on body B, constraining their distance to [minLength, maxLength]. Used
// e.g. for the strings tethering balloons to a weight. The bodies are
// referenced by their rigid-body ids (serialized as plain strings, so they
// survive save/load without needing intra-scene reference resolution).
class PH_API PhTendonComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTendonComponent3d();
  ~PhTendonComponent3d() override;

  PhTendonComponent3d(const PhTendonComponent3d &) = delete;
  PhTendonComponent3d &operator=(const PhTendonComponent3d &) = delete;

  // Ordered path of the cable. Two entries is a straight cord between them;
  // more route it through waypoints.
  const std::vector<PhPhysicsTendonAttachment> &getAttachments() const;
  void setAttachments(std::vector<PhPhysicsTendonAttachment> attachments);

  // Joint coordinates this tendon couples, as a weighted sum. Set instead of
  // attachments: a tendon measures either a path or joint coordinates.
  const std::vector<PhPhysicsTendonJointTerm> &getJointTerms() const;
  void setJointTerms(std::vector<PhPhysicsTendonJointTerm> terms);

  float getMinLength() const;
  void setMinLength(float length);
  float getMaxLength() const;
  void setMaxLength(float length);

  // A spring along the tendon: it pulls the length back into the rest band
  // [springMinLength, springMaxLength] and is slack inside it.
  float getStiffness() const;
  void setStiffness(float stiffness);
  float getDamping() const;
  void setDamping(float damping);
  float getSpringMinLength() const;
  void setSpringMinLength(float length);
  float getSpringMaxLength() const;
  void setSpringMaxLength(float length);
  // How far the length may leave the rest band before the band moves with it
  // and the stretch stays. Zero keeps the spring elastic.
  float getSpringYield() const;
  void setSpringYield(float yield);

  // Which tension the tendon's own force sets, where capstan friction at its
  // attachments makes it differ along the path.
  PhPhysicsTendonTensionReference getTensionReference() const;
  void setTensionReference(PhPhysicsTendonTensionReference reference);

  // Backend-specific tuning of how the length limits are enforced.
  PhRef<PhPhysicsSettingsResource> getSettings() const;
  void setSettings(PhRef<PhPhysicsSettingsResource> settings);
  // The same for the capstan friction.
  PhRef<PhPhysicsSettingsResource> getFrictionSettings() const;
  void setFrictionSettings(PhRef<PhPhysicsSettingsResource> settings);

  // Draw the cable as a polyline through its world anchors, with a marker at
  // each attachment point.
  void renderGizmo(const PhEditorDrawContext &context) override;
};
