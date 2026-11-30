#include "PhVrmFace.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <numbers>

namespace {

enum class Group : uint8_t { Blink, LookAt, Mouth, None };

Group groupOf(const PhVrmExpression &expression) {
  if (!expression.preset)
    return Group::None;
  const std::string &n = expression.name;
  if (n == "blink" || n == "blinkLeft" || n == "blinkRight")
    return Group::Blink;
  if (n == "lookUp" || n == "lookDown" || n == "lookLeft" || n == "lookRight")
    return Group::LookAt;
  if (n == "aa" || n == "ih" || n == "ou" || n == "ee" || n == "oh")
    return Group::Mouth;
  return Group::None;
}

PhVrmOverride overrideOf(const PhVrmExpression &expression, Group group) {
  switch (group) {
  case Group::Blink:
    return expression.overrideBlink;
  case Group::LookAt:
    return expression.overrideLookAt;
  case Group::Mouth:
    return expression.overrideMouth;
  case Group::None:
    break;
  }
  return PhVrmOverride::None;
}

constexpr float kDegrees = 180.0f / std::numbers::pi_v<float>;

std::string lowered(std::string_view name) {
  std::string out(name);
  std::ranges::transform(out, out.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return out;
}

} // namespace

std::string phVrmExpressionAlias(std::string_view name) {
  const std::string key = lowered(name);
  if (std::string preset = phVrmPresetOf0(key); !preset.empty())
    return preset;
  // A face's own left (a tracker's eyeBlinkLeft is the performer's left eye).
  static const std::pair<std::string_view, std::string_view> kArKit[] = {
      {"eyeblinkleft", "blinkLeft"},
      {"eyeblinkright", "blinkRight"},
      {"jawopen", "aa"},
      {"mouthfunnel", "oh"},
      {"mouthpucker", "ou"},
      {"mouthsmileleft", "happy"},
      {"mouthsmileright", "happy"}};
  for (const auto &[from, to] : kArKit)
    if (from == key)
      return std::string(to);
  return {};
}

std::vector<float> phVrmMixExpressions(const PhVrmModel &model,
                                       std::span<const float> asked) {
  const auto &expressions = model.expressions;
  std::vector<float> shown(expressions.size(), 0.0f);
  for (size_t e = 0; e < expressions.size() && e < asked.size(); ++e) {
    const float w = std::clamp(asked[e], 0.0f, 1.0f);
    shown[e] = expressions[e].binary ? (w > 0.5f ? 1.0f : 0.0f) : w;
  }
  for (Group group : {Group::Blink, Group::LookAt, Group::Mouth}) {
    // An expression of the group overriding its own is no override.
    bool blocked = false;
    float blend = 0.0f;
    for (size_t e = 0; e < expressions.size(); ++e) {
      if (shown[e] <= 0.0f || groupOf(expressions[e]) == group)
        continue;
      const PhVrmOverride mode = overrideOf(expressions[e], group);
      blocked = blocked || mode == PhVrmOverride::Block;
      if (mode == PhVrmOverride::Blend)
        blend += shown[e];
    }
    const float factor = blocked ? 0.0f : 1.0f - std::clamp(blend, 0.0f, 1.0f);
    if (factor >= 1.0f)
      continue;
    for (size_t e = 0; e < expressions.size(); ++e)
      if (groupOf(expressions[e]) == group)
        shown[e] = expressions[e].binary ? 0.0f : shown[e] * factor;
  }
  return shown;
}

float phVrmMapRange(const PhVrmRangeMap &map, float degrees) {
  const float off = std::abs(degrees);
  if (map.inputMax <= 0.0f)
    return off > 0.0f ? map.outputScale : 0.0f;
  return std::min(off, map.inputMax) / map.inputMax * map.outputScale;
}

PhVrmGaze phVrmGazeAt(const PhVrmModel &model, const Eigen::Vector3f &at) {
  const float x = at.dot(model.left().toEigen());
  const float y = at.y();
  const float z = at.dot(model.forward().toEigen());
  return {std::atan2(x, z) * kDegrees,
          std::atan2(-y, std::hypot(x, z)) * kDegrees};
}

PhVrmEyeTurns phVrmEyeTurns(const PhVrmLookAt &lookAt, PhVrmGaze gaze) {
  PhVrmEyeTurns turns;
  // Looking left, the left eye looks out and the right one in.
  if (gaze.yaw > 0.0f) {
    turns.leftYaw = phVrmMapRange(lookAt.horizontalOuter, gaze.yaw);
    turns.rightYaw = phVrmMapRange(lookAt.horizontalInner, gaze.yaw);
  } else {
    turns.leftYaw = -phVrmMapRange(lookAt.horizontalInner, gaze.yaw);
    turns.rightYaw = -phVrmMapRange(lookAt.horizontalOuter, gaze.yaw);
  }
  turns.pitch = gaze.pitch > 0.0f
                    ? phVrmMapRange(lookAt.verticalDown, gaze.pitch)
                    : -phVrmMapRange(lookAt.verticalUp, gaze.pitch);
  return turns;
}

Eigen::Quaternionf phVrmEyeRotation(const PhVrmModel &model, float yaw,
                                    float pitch) {
  const Eigen::Vector3f up = Eigen::Vector3f::UnitY();
  const Eigen::Vector3f forward = model.forward().toEigen();
  const Eigen::Vector3f left = model.left().toEigen();
  // Signed so that a yaw turns ahead towards the left and a pitch ahead
  // down, whichever way the avatar faces.
  const float yawSign = up.cross(forward).dot(left) > 0.0f ? 1.0f : -1.0f;
  const float pitchSign = left.cross(forward).dot(up) > 0.0f ? -1.0f : 1.0f;
  return Eigen::Quaternionf(
      Eigen::AngleAxisf(yawSign * yaw / kDegrees, up) *
      Eigen::AngleAxisf(pitchSign * pitch / kDegrees, left));
}

std::map<std::string, float> phVrmLookExpressions(const PhVrmLookAt &lookAt,
                                                  PhVrmGaze gaze) {
  // Expressions have no inner and outer: the outer range both ways.
  const float side =
      std::clamp(phVrmMapRange(lookAt.horizontalOuter, gaze.yaw), 0.0f, 1.0f);
  const float down =
      std::clamp(phVrmMapRange(lookAt.verticalDown, gaze.pitch), 0.0f, 1.0f);
  const float up =
      std::clamp(phVrmMapRange(lookAt.verticalUp, gaze.pitch), 0.0f, 1.0f);
  return {{"lookLeft", gaze.yaw > 0.0f ? side : 0.0f},
          {"lookRight", gaze.yaw < 0.0f ? side : 0.0f},
          {"lookDown", gaze.pitch > 0.0f ? down : 0.0f},
          {"lookUp", gaze.pitch < 0.0f ? up : 0.0f}};
}
