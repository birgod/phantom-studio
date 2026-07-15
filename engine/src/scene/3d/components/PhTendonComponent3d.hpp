#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhVector.hpp"
#include <memory>
#include <string>

// A 2-point spatial tendon (string/cable) tying an anchor on body A to an anchor
// on body B, constraining their distance to [minLength, maxLength]. Used e.g.
// for the strings tethering balloons to a weight. The bodies are referenced by
// their rigid-body ids (serialized as plain strings, so they survive save/load
// without needing intra-scene reference resolution).
class PH_API PhTendonComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTendonComponent3d();
  ~PhTendonComponent3d() override;

  PhTendonComponent3d(const PhTendonComponent3d &) = delete;
  PhTendonComponent3d &operator=(const PhTendonComponent3d &) = delete;

  const std::string &getBodyAId() const;
  void setBodyAId(const std::string &id);
  PhVector3f getLocalAnchorA() const;
  void setLocalAnchorA(const PhVector3f &anchor);

  const std::string &getBodyBId() const;
  void setBodyBId(const std::string &id);
  PhVector3f getLocalAnchorB() const;
  void setLocalAnchorB(const PhVector3f &anchor);

  float getMinLength() const;
  void setMinLength(float length);
  float getMaxLength() const;
  void setMaxLength(float length);

  // Draw the cable as a line between the two world anchors, with a marker at
  // each end (the attachment points).
  void renderGizmo(const PhEditorDrawContext &context) override;
};
