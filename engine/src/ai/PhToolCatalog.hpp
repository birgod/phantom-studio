#pragma once

#include "PhApi.hpp"
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

// A registry of callable tools, expressed in MCP shape (name + description +
// JSON-Schema input). The single tool surface shared by the MCP server (for
// external AI tools) and in-process agent sessions / graph nodes. Handlers may
// throw to signal execution failure.
class PH_API PhToolCatalog {
public:
  using Json = nlohmann::json;
  using Handler = std::function<Json(const Json &args)>;

  struct Tool {
    std::string name;
    std::string description;
    Json inputSchema; // JSON Schema object
    Handler handler;
    // Only reads state, so it runs without asking the user. Published to MCP
    // clients as annotations.readOnlyHint.
    bool readOnly = false;
  };

  PhToolCatalog();
  ~PhToolCatalog();

  void add(Tool tool);
  bool remove(const std::string &name);
  bool has(const std::string &name) const;
  const Tool *find(const std::string &name) const;
  std::vector<std::string> names() const;
  size_t size() const;
  // False for unknown tools: what the catalog cannot vouch for needs approval.
  bool isReadOnly(const std::string &name) const;

  // MCP tools/list payload: [{ name, description, inputSchema }, ...].
  Json listJson() const;

  // Run a tool's handler. Throws std::out_of_range if the tool is unknown and
  // propagates any exception the handler throws.
  Json call(const std::string &name, const Json &args) const;

  // Register the reflection-backed generic tools (engine_list_types,
  // engine_describe_type, object_get, object_set, object_call) that let an AI
  // introspect and drive anything reflected: a live object or asset by id, or
  // an engine subsystem by name. What a subsystem answers (the open scenes, the
  // assets, the plugins, the physics backends) is its reflected methods, so it
  // needs no tool of its own.
  void installReflectionTools();

  // Register the scene tools: scene_objects (a scene's whole object tree in one
  // call, read from the published directory snapshot rather than the live
  // scene), scene_render, graph_port_value and command_execute.
  void installSceneTools();

  // Register the settings tools (settings_list, settings_get, settings_set).
  //
  // Settings need their own tools rather than riding on object_get/object_set:
  // a section is not a PhObject and is deliberately absent from the object
  // registry, precisely because a section can hold a credential. These tools
  // are the only way in, and they withhold any property marked PhMeta::Secret.
  void installSettingsTools();

  // Register the tools that show an asset as an image: asset_thumbnail (the
  // preview) and mesh_render (a mesh drawn with an exact pixel-to-local
  // mapping). GPU-backed thumbnails run on the caller's thread -- install where
  // tool calls are marshaled to a GPU-safe thread.
  void installAssetTools();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
