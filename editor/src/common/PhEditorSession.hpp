#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

// Persisted editor view for a single scene, keyed by asset path. One scene has
// exactly one kind, and only that kind's fields are meaningful:
//   "3d"    -> position (camera) + target (orbit pivot / lookAt) +
//              orthographic + quality
//   "composite" -> offset (canvas pan) + zoom
//   "graph" -> offset (canvas pan) + zoom (node-graph world scale)
struct PhSceneViewState {
  std::string scene; // asset path
  std::string kind;  // "3d" | "composite" | "2d" | "graph"
  std::array<float, 3> position{{0.0f, 0.0f, 0.0f}};
  std::array<float, 3> target{{0.0f, 0.0f, 0.0f}};
  std::array<float, 2> offset{{0.0f, 0.0f}};
  float zoom = 1.0f;
  // All of a "composite" or "2d" is seen, in whatever room there is.
  bool fitted = false;
  bool orthographic = false;
  std::string quality; // "high" | "fast"; empty: by itself (PhViewQuality)
};

struct PhScenesConfig {
  std::vector<std::string> open; // asset paths, in viewport tab order
  std::string active;
  std::vector<std::string> expanded; // outliner stable keys
  std::vector<PhSceneViewState>
      views; // editor view (camera/pan/zoom) per scene
};

struct PhAssetsConfig {
  std::vector<std::string> expanded; // absolute folder/container paths
  // Distinguishes an older session with no asset-tree state from a tree the
  // user deliberately left fully collapsed.
  bool treeStateSaved = false;
};

// A layout saved by name, of a session from before a workbench had its own
// arrangement. Read, never written: it becomes a workbench (PhDockWorkbenches).
struct PhLayoutTemplateConfig {
  std::string name;
  std::string state; // QFlexDock layout (JSON)
};

// How a workbench of docked panels was left, by its id.
struct PhDockArrangementConfig {
  std::string workbench;
  std::string state; // QFlexDock layout (JSON), auto-saved
};

struct PhLayoutConfig {
  std::string workbench; // the one of docked panels last worked in
  std::vector<PhDockArrangementConfig> arrangements;
  std::vector<PhLayoutTemplateConfig> templates;
};

// Where the editor was left, restored on reopen: which scenes were open and
// how the docks were arranged.
//
// Not settings. Nobody chooses these, they are simply what was happening, so
// they belong to this user on this machine for this project -- never committed,
// never shown in the settings window. Anything a person deliberately decides
// belongs in a PhSettings section instead.
struct PhEditorSession {
  PhScenesConfig scenes;
  PhAssetsConfig assets;
  PhLayoutConfig layout;
};
