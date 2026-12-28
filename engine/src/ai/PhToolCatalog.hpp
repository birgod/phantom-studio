#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

// A registry of callable tools, expressed in MCP shape (name + description +
// JSON-Schema input). The single tool surface shared by the MCP server (for
// external AI tools) and in-process agent sessions / graph nodes. Handlers may
// throw to signal execution failure.
class PH_API PhToolCatalog {
public:
  using Json = PhArchive;
  using Handler = std::function<Json(const Json &args)>;

  struct Tool {
    std::string name;
    std::string description;
    Json inputSchema; // JSON Schema object
    Handler handler;
    // Only reads state, so it runs without asking the user. Published to MCP
    // clients as annotations.readOnlyHint.
    bool readOnly = false;
    // For a tool whose calls differ (object_call): whether this call only
    // reads, so it too runs without asking. The MCP hint stays false.
    std::function<bool(const Json &args)> readOnlyWhen = {};
    // Runs on the caller's thread rather than the engine's: for a tool that
    // waits (object_events), which on the engine's thread would stop it.
    bool anyThread = false;
    // For a tool whose calls differ (object_call): whether this call waits.
    std::function<bool(const Json &args)> anyThreadWhen = {};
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
  // The same for one call: also true when the tool vouches for these args.
  bool isReadOnly(const std::string &name, const Json &args) const;
  // Whether this call runs on the caller's thread (Tool::anyThread).
  bool isForAnyThread(const std::string &name, const Json &args) const;

  // MCP tools/list payload: [{ name, description, inputSchema }, ...].
  Json listJson() const;

  // Run a tool's handler. Throws std::out_of_range if the tool is unknown and
  // propagates any exception the handler throws.
  Json call(const std::string &name, const Json &args) const;

  // Register the reflection-backed generic tools (engine_list_types,
  // engine_describe_type, object_get, object_set, object_call) that let an AI
  // introspect and drive anything reflected: a live object or asset by id, an
  // engine subsystem by name, or a settings section. What a subsystem answers
  // (the open scenes, the assets, the plugins, the physics backends) is its
  // reflected methods, so it needs no tool of its own.
  void installReflectionTools();

  // Register command_execute: edits as undoable commands.
  void installCommandTools();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
