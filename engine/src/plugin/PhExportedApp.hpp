#pragma once

#include "reflection/PhApi.hpp"

#include <filesystem>
#include <optional>
#include <string>

// What an export made as an application says of itself, in a file beside its
// program (phantom-app.toml). The runtime that finds one is that application:
// it goes by this name, keeps its settings under it and not with Phantom
// Studio's, and runs the project beside it and no other.
struct PH_API PhExportedApp {
  static constexpr const char *kFile = "phantom-app.toml";
  // Which hardware its outputs and its sound went to where it was made: what
  // a machine it is new to begins with (PhSettingsServer::setUserDefaults).
  static constexpr const char *kUserDefaults = "phantom-defaults.toml";

  std::string name; // of its program and of the folder its settings are in
  std::string company;
  std::string version;
  // Whether this machine's settings may have it serve MCP, which is how a show
  // is looked into and changed from outside.
  bool remoteManagement = false;

  // The one in `folder`; empty when there is none.
  static std::optional<PhExportedApp> read(const std::filesystem::path &folder);
  bool write(const std::filesystem::path &folder) const;

  // Why neither a program nor a folder can be called this on every system, for
  // a person to read; empty when they can.
  static std::string problemWithName(const std::string &name);
};

// The program that runs projects, to start another of it: PhantomRuntime
// beside this one, and in an exported application the application itself.
PH_API std::string phRuntimeProgram();