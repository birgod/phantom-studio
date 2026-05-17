#pragma once

#include <string>
#include <vector>

struct PhRenderConfig {
  bool vsync = false;
};

struct PhResourceServerConfig {
  std::string root = "data";
  bool hot_reload = false;
};

struct PhSceneServerConfig {
  std::vector<std::string> startup_scenes;
};

struct PhEngineConfig {
  int target_fps = 60;
  PhSceneServerConfig scene_server;
  PhResourceServerConfig resource_server;
  PhRenderConfig render;
};

struct PhPluginConfig {
  std::vector<std::string> enabled;
};

struct PhProjectConfigRefs {
  std::string engine = "engine.toml";
  std::string editor = "editor.toml";
  std::string plugins = "plugins.toml";
};

struct PhProjectPaths {
  std::string assets = "assets";
  std::string data = "data";
  std::string scenes = "scenes";
  std::string graphs = "graphs";
};

struct PhProjectConfig {
  std::string name = "MyProject";
  std::string version = "0.1.0";
  PhProjectConfigRefs config;
  PhProjectPaths paths;
};
