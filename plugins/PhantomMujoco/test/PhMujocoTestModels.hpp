#pragma once

#include <filesystem>
#include <string>

// MuJoCo's own model tree (data/model), vendored unmodified from the release
// this plugin links. Reading models from here keeps what the tests exercise
// equal to what that MuJoCo accepts; a copy pasted into a test goes stale the
// day the dependency moves.
inline std::filesystem::path phMujocoModelRoot() { return PH_MUJOCO_MODEL_DIR; }

inline std::string phMujocoModel(const std::filesystem::path &relative) {
  return (phMujocoModelRoot() / relative).string();
}
