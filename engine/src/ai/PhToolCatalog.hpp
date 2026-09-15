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
  // introspect and drive any reflected, id-addressable object.
  void installReflectionTools();

  // Register the scene discovery tools (scene_list, scene_objects) that let an
  // AI enumerate the open scenes and their object trees via the engine's
  // PhSceneServer and the readonly per-scene object directory snapshot.
  void installSceneTools();

  // Register the settings tools (settings_list, settings_get, settings_set).
  //
  // Settings need their own tools rather than riding on object_get/object_set:
  // a section is not a PhObject and is deliberately absent from the object
  // registry, precisely because a section can hold a credential. These tools
  // are the only way in, and they withhold any property marked PhMeta::Secret.
  void installSettingsTools();

  // Register the plugin tools (plugin_list, plugin_describe).
  //
  // Read-only on purpose: enabling a plugin loads code, and disabling one
  // cannot take effect until a restart, so neither belongs behind a tool call.
  // What an AI needs here is the answer to "why is this not working" and "what
  // does this build actually have" -- both of which are reads.
  void installPluginTools();

  // Register the asset tools: asset_list (enumerate project assets) and
  // asset_thumbnail (render an asset preview and return it as an MCP image
  // content block, so an AI can *see* the asset). GPU-backed thumbnails run on
  // the caller's thread — install where tool calls are marshaled to a
  // GPU-safe thread.
  void installAssetTools();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
