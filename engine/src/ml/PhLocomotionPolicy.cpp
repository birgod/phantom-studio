#include "ml/PhLocomotionPolicy.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <numbers>
#include <set>
#include <sstream>

#include <yaml-cpp/yaml.h>

namespace {

const std::set<std::string> kVectorTerms = {"base_ang_vel", "projected_gravity",
                                            "velocity_command"};
const std::set<std::string> kJointTerms = {"joint_pos_rel", "joint_vel",
                                           "last_action"};
// The gait clock: sin and cos of its phase.
const std::string kGaitTerm = "gait_phase";

std::vector<std::string> splitCommas(const std::string &text) {
  std::vector<std::string> out;
  std::stringstream in(text);
  for (std::string item; std::getline(in, item, ',');)
    if (!item.empty())
      out.push_back(item);
  return out;
}

std::pair<float, float> range(const YAML::Node &node) {
  if (!node || !node.IsSequence() || node.size() != 2)
    return {0.0f, 0.0f};
  return {node[0].as<float>(), node[1].as<float>()};
}

} // namespace

int PhPolicySpec::observationSize() const {
  int size = 0;
  for (const PhPolicyTerm &term : terms)
    size += term.size;
  return size * history;
}

bool phReadPolicySpec(const std::map<std::string, std::string> &meta,
                      PhPolicySpec &spec, std::string &error) {
  const auto field = [&](const char *key) -> const std::string * {
    const auto it = meta.find(key);
    return it == meta.end() ? nullptr : &it->second;
  };
  const std::string *yaml = field("policy_io_yaml");
  const std::string *joints = field("joint_names");
  const std::string *pose = field("default_pose_rad");
  if (!yaml || !joints || !pose) {
    error = "the model carries no policy contract (policy_io_yaml, "
            "joint_names, default_pose_rad): export it with its I/O file";
    return false;
  }
  spec = {};
  try {
    spec.joints = splitCommas(*joints);
    for (const std::string &value : splitCommas(*pose))
      spec.defaultPose.push_back(std::stof(value));
    if (spec.joints.empty() || spec.joints.size() != spec.defaultPose.size()) {
      error = std::format("{} joints but {} default angles", spec.joints.size(),
                          spec.defaultPose.size());
      return false;
    }
    const int jointCount = static_cast<int>(spec.joints.size());
    const YAML::Node io = YAML::Load(*yaml);
    const YAML::Node obs = io["observations"];
    spec.history = obs["history"].as<int>(1);
    for (const YAML::Node &t : obs["terms"]) {
      PhPolicyTerm term{t["name"].as<std::string>(), t["size"].as<int>(),
                        t["scale"].as<float>(1.0f)};
      const bool vector = kVectorTerms.contains(term.name);
      const bool joint = kJointTerms.contains(term.name);
      const bool gait = term.name == kGaitTerm;
      if (!vector && !joint && !gait) {
        error = std::format("observation term '{}' is not one this runtime "
                            "builds",
                            term.name);
        return false;
      }
      const int expected = vector ? 3 : gait ? 2 : jointCount;
      if (term.size != expected) {
        error = std::format("observation term '{}' has {} values, not {}",
                            term.name, term.size, expected);
        return false;
      }
      spec.terms.push_back(std::move(term));
    }
    const YAML::Node action = io["action"];
    spec.actionScale = action["scale"].as<float>(1.0f);
    spec.actionClip = action["clip"].as<float>(0.0f);
    if (action["size"].as<int>(jointCount) != jointCount) {
      error = "the action is not one value a joint";
      return false;
    }
    const YAML::Node control = io["control"];
    spec.period = control["sim_dt_s"].as<double>(0.005) *
                  control["decimation"].as<int>(4);
    if (const YAML::Node gait = io["gait"])
      spec.gaitPeriod = gait["period_s"].as<double>(0.0);
    const YAML::Node commands = io["commands"];
    spec.commandX = range(commands["lin_vel_x_m_s"]);
    spec.commandY = range(commands["lin_vel_y_m_s"]);
    spec.commandYaw = range(commands["ang_vel_z_rad_s"]);
  } catch (const std::exception &e) {
    error = std::string("the policy contract does not read: ") + e.what();
    return false;
  }
  if (spec.terms.empty() || spec.history < 1 || spec.period <= 0.0) {
    error = "policy_io_yaml has no observation terms, history or period";
    return false;
  }
  const bool clocked =
      std::any_of(spec.terms.begin(), spec.terms.end(),
                  [](const PhPolicyTerm &t) { return t.name == kGaitTerm; });
  if (clocked && spec.gaitPeriod <= 0.0) {
    error = "gait_phase needs gait.period_s in policy_io_yaml";
    return false;
  }
  int stated = 0;
  if (const std::string *size = field("obs_size");
      size &&
      std::from_chars(size->data(), size->data() + size->size(), stated).ec ==
          std::errc() &&
      stated != spec.observationSize()) {
    error = std::format("the model says {} observations, its I/O file {}",
                        *size, spec.observationSize());
    return false;
  }
  return true;
}

PhPolicyObservation::PhPolicyObservation(PhPolicySpec spec)
    : _spec(std::move(spec)) {}

void PhPolicyObservation::reset() { _history.clear(); }

bool PhPolicyObservation::build(
    const std::map<std::string, std::vector<float>> &values,
    std::vector<float> &observation, std::string &error) {
  std::map<std::string, std::vector<float>> scaled;
  for (const PhPolicyTerm &term : _spec.terms) {
    const auto it = values.find(term.name);
    if (it == values.end() ||
        static_cast<int>(it->second.size()) != term.size) {
      error = std::format("no {} values for '{}'", term.size, term.name);
      return false;
    }
    std::vector<float> v = it->second;
    for (float &x : v)
      x *= term.scale;
    scaled[term.name] = std::move(v);
  }
  for (auto &[name, v] : scaled) {
    auto &h = _history[name];
    if (h.empty())
      h.assign(_spec.history, v); // the first sample fills the history
    else {
      h.pop_front();
      h.push_back(v);
    }
  }
  observation.clear();
  observation.reserve(_spec.observationSize());
  for (const PhPolicyTerm &term : _spec.terms)
    for (const auto &sample : _history[term.name])
      observation.insert(observation.end(), sample.begin(), sample.end());
  return true;
}

std::vector<float> phPolicyClipAction(const PhPolicySpec &spec,
                                      const std::vector<float> &action) {
  std::vector<float> clipped(action.size());
  for (size_t i = 0; i < action.size(); ++i) {
    float a = std::isfinite(action[i]) ? action[i] : 0.0f;
    if (spec.actionClip > 0.0f)
      a = std::clamp(a, -spec.actionClip, spec.actionClip);
    clipped[i] = a;
  }
  return clipped;
}

std::vector<float> phPolicyGaitPhase(const PhPolicySpec &spec, uint64_t steps) {
  if (spec.gaitPeriod <= 0.0)
    return {0.0f, 1.0f};
  const double cycles =
      static_cast<double>(steps) * spec.period / spec.gaitPeriod;
  const double angle = 2.0 * std::numbers::pi * (cycles - std::floor(cycles));
  return {static_cast<float>(std::sin(angle)),
          static_cast<float>(std::cos(angle))};
}

std::vector<float> phPolicyTargets(const PhPolicySpec &spec,
                                   const std::vector<float> &action) {
  const std::vector<float> clipped = phPolicyClipAction(spec, action);
  std::vector<float> targets(spec.defaultPose);
  for (size_t i = 0; i < targets.size() && i < clipped.size(); ++i)
    targets[i] += spec.actionScale * clipped[i];
  return targets;
}

void PhGravityEstimate::update(const PhVector3f &gyro, const PhVector3f &accel,
                               float dt) {
  constexpr float kOneG = 9.81f;
  // How fast the accelerometer pulls the estimate back, per second.
  constexpr float kPull = 2.0f;
  const float g = accel.norm();
  const bool trusted = std::abs(g - kOneG) < 0.2f * kOneG;
  if (!_valid) {
    if (!trusted)
      return;
    _gravity = -accel / g;
    _valid = true;
    return;
  }
  // The body turns by gyro; gravity, fixed in the world, turns the other way.
  _gravity -= gyro.cross(_gravity) * dt;
  if (trusted)
    _gravity += (-accel / g - _gravity) * std::min(1.0f, kPull * dt);
  _gravity.normalize();
}
