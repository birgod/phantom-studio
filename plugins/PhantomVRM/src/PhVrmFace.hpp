#pragma once

#include "PhVrmModel.hpp"

#include <map>
#include <span>
#include <string>
#include <vector>

#include <Eigen/Geometry>

// The face as VRM 1.0 works it out, knowing no node: what the expressions
// show, and where the eyes turn.

// The VRM 1.0 expression a device's name stands for, where it is not one
// itself: VRM 0.x's, as performer apps send them over VMC ("A", "Joy",
// "Blink_L"), and ARKit's, as face trackers measure (eyeBlinkLeft, jawOpen,
// mouthSmileRight), as near as VRM's presets come. Case does not matter;
// empty for none.
std::string phVrmExpressionAlias(std::string_view name);

// What each of the model's expressions shows (in its order) when `asked` is
// asked of them: 0..1, a binary one snapped at 0.5, and the blink, look-at and
// mouth expressions held at 0 by one that blocks them or faded by those that
// blend over them. A binary expression overridden at all shows nothing.
std::vector<float> phVrmMixExpressions(const PhVrmModel &model,
                                       std::span<const float> asked);

// `degrees` off ahead (either way) through a range map.
float phVrmMapRange(const PhVrmRangeMap &map, float degrees);

// Where a point is from between the eyes, in degrees: yaw towards the
// avatar's left, pitch down. `at` is in the look-at frame -- the root's axes
// turned as the head has turned from its rest.
struct PhVrmGaze {
  float yaw = 0.0f;
  float pitch = 0.0f;
};
PhVrmGaze phVrmGazeAt(const PhVrmModel &model, const Eigen::Vector3f &at);

// How far each eye turns for a gaze (bone type), in degrees as the gaze is:
// each eye's outer range when it looks out, its inner when in.
struct PhVrmEyeTurns {
  float leftYaw = 0.0f;
  float rightYaw = 0.0f;
  float pitch = 0.0f;
};
PhVrmEyeTurns phVrmEyeTurns(const PhVrmLookAt &lookAt, PhVrmGaze gaze);
// The rotation that turns an eye so, in the look-at frame.
Eigen::Quaternionf phVrmEyeRotation(const PhVrmModel &model, float yaw,
                                    float pitch);

// The look expressions for a gaze (expression type): lookLeft or lookRight,
// lookUp or lookDown, 0..1.
std::map<std::string, float> phVrmLookExpressions(const PhVrmLookAt &lookAt,
                                                  PhVrmGaze gaze);
