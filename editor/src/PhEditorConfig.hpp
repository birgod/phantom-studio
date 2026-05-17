#pragma once

#include <string>

struct PhViewportConfig {
  std::string sync_mode = "latest_frame";
  bool show_fps = true;
};

struct PhPanelsConfig {
  bool scene_tree = true;
  bool resource_browser = true;
  bool node_graph = true;
};

struct PhEditorConfig {
  std::string theme = "dark";
  PhViewportConfig viewport;
  PhPanelsConfig panels;
};
