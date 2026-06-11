#pragma once

#include <string>
#include <vector>

struct PhViewportConfig {
  std::string sync_mode = "latest_frame";
  bool show_fps = true;
};

struct PhPanelsConfig {
  bool scene_tree = true;
  bool resource_browser = true;
  bool node_graph = true;
};

struct PhScenesConfig {
  std::vector<std::string> open; // asset paths, in viewport tab order
  std::string active;
  std::vector<std::string> expanded; // outliner stable keys
};

struct PhLayoutTemplateConfig {
  std::string name;
  std::string state; // base64 ADS dock state
};

struct PhLayoutConfig {
  std::string current; // base64 ADS dock state, auto-saved
  std::vector<PhLayoutTemplateConfig> templates;
};

struct PhEditorConfig {
  std::string theme = "dark";
  PhViewportConfig viewport;
  PhPanelsConfig panels;
  PhScenesConfig scenes;
  PhLayoutConfig layout;
};
