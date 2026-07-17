#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

struct PhViewportConfig {
  std::string sync_mode = "latest_frame";
  bool show_fps = true;
};

// Persisted editor view for a single scene, keyed by asset path. One scene has
// exactly one kind, and only that kind's fields are meaningful:
//   "3d"    -> position (camera) + target (orbit pivot / lookAt) + orthographic
//   "2d"    -> offset (canvas pan) + zoom
//   "graph" -> offset (canvas pan) + zoom (node-graph world scale)
struct PhSceneViewState {
  std::string scene; // asset path
  std::string kind;  // "3d" | "2d" | "graph"
  std::array<float, 3> position{{0.0f, 0.0f, 0.0f}};
  std::array<float, 3> target{{0.0f, 0.0f, 0.0f}};
  std::array<float, 2> offset{{0.0f, 0.0f}};
  float zoom = 1.0f;
  bool orthographic = false;
};

struct PhPanelsConfig {
  bool scene_tree = true;
  bool resource_browser = true;
  bool node_graph = true;
};

// Local MCP server the editor hosts so external AI tools (Claude Code etc.)
// operate the live project over HTTP. Bound to loopback.
struct PhMcpConfig {
  bool enabled = true;
  uint16_t port = 8765;
  std::string token;              // empty = no auth (localhost only)
  std::vector<std::string> tools; // empty = expose all tools
};

struct PhScenesConfig {
  std::vector<std::string> open; // asset paths, in viewport tab order
  std::string active;
  std::vector<std::string> expanded; // outliner stable keys
  std::vector<PhSceneViewState>
      views; // editor view (camera/pan/zoom) per scene
};

struct PhLayoutTemplateConfig {
  std::string name;
  std::string state; // base64 ADS dock state
};

struct PhLayoutConfig {
  std::string current; // base64 ADS dock state, auto-saved
  std::vector<PhLayoutTemplateConfig> templates;
};

// A persisted canvas video output, keyed by scene asset path + canvas node id
// (both stable across save/load). Restored after its scene reopens.
struct PhCanvasOutputState {
  std::string scene;           // asset path
  std::string canvasId;        // stable canvas node id
  std::string sink = "window"; // sink type
  uint32_t display = 0;        // SDL_DisplayID (0 = default)
  bool fullscreen = false;
  int width = 1280;
  int height = 720;
  // Normalized source crop of the canvas to present, in 0..1 (video-wall
  // tiling). Default = whole canvas.
  float cropX = 0.0f;
  float cropY = 0.0f;
  float cropW = 1.0f;
  float cropH = 1.0f;
  // Normalized placement within the (display-shared) window, in 0..1.
  // Default = whole window.
  float dstX = 0.0f;
  float dstY = 0.0f;
  float dstW = 1.0f;
  float dstH = 1.0f;
  // Soft-edge blend per edge (L/R/T/B): width (normalized 0..1; 0 = off) and
  // ramp gamma. Default off.
  float blendL = 0.0f;
  float blendR = 0.0f;
  float blendT = 0.0f;
  float blendB = 0.0f;
  float blendGammaL = 2.2f;
  float blendGammaR = 2.2f;
  float blendGammaT = 2.2f;
  float blendGammaB = 2.2f;
};

struct PhEditorConfig {
  std::string theme = "dark";
  PhViewportConfig viewport;
  PhPanelsConfig panels;
  PhMcpConfig mcp;
  PhScenesConfig scenes;
  PhLayoutConfig layout;
  std::vector<PhCanvasOutputState> outputs;
};
