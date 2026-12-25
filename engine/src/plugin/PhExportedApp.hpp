#pragma once

#include "os/PhPackKey.hpp"
#include "reflection/PhApi.hpp"

#include <filesystem>
#include <optional>
#include <string>

struct PhEngineConfig;

// What an export made as an application says of itself, in a file beside its
// program (phantom-app.toml). The runtime that finds one is that application:
// it goes by this name, keeps its settings under it and not with Phantom
// Studio's, and runs the project beside it and no other.
struct PH_API PhExportedApp {
  static constexpr const char *kFile = "phantom-app.toml";
  // Which hardware its outputs and its sound went to where it was made: what
  // a machine it is new to begins with (PhSettingsServer::setUserDefaults).
  static constexpr const char *kUserDefaults = "phantom-defaults.toml";
  // Its project: what is packed, and the folder the rest is in. The pack is
  // read as if it were that folder too.
  static constexpr const char *kPack = "project.phpack";
  static constexpr const char *kProject = "project";
  // Whose works are in it, for whoever gets it.
  static constexpr const char *kCredits = "credits.txt";
  // The key of the pack, for one that does not have it in its program: the
  // secret it is given as at launch, and what the name of its file ends in.
  static constexpr const char *kKeySecret = "project-key";
  static constexpr const char *kKeyExtension = ".phkey";

  std::string name; // of its program and of the folder its settings are in
  std::string company;
  std::string version;
  // Whether this machine's settings may have it serve MCP, which is how a show
  // is looked into and changed from outside.
  bool remoteManagement = false;
  // Whether whoever runs it can set its screens and projectors up there
  // (PhSiteSetup).
  bool siteSetup = true;

  // One name for it that no other has, in letters every system takes, by which
  // a desktop keeps programs apart: "app.company.show".
  std::string identifier() const;
  // What files it is handed on in are called, before what they end in:
  // "Show-1.2".
  std::string fileName() const;

  // The one in `folder`; empty when there is none.
  static std::optional<PhExportedApp> read(const std::filesystem::path &folder);
  bool write(const std::filesystem::path &folder) const;
  // Whether `folder` holds one and nothing else: with its program, or as a
  // bundle of macOS.
  static bool isIn(const std::filesystem::path &folder);

  // Puts the pack in `folder` in the place of the project (PhFileMounts), with
  // what is written to it kept under `userFolder`. True without a pack: the
  // project is all in its folder then. False, and why, for one that is damaged
  // or that `key` does not open.
  static bool mountProject(const std::filesystem::path &folder,
                           const std::filesystem::path &userFolder,
                           std::string *error = nullptr,
                           const PhPackKey *key = nullptr);
  // The key given to the application called `name` where it runs: with the
  // launch, as a file in `userFolder`, or as one beside its program, in
  // `folder` or, for a bundle that is the resources of, beside that. Nothing,
  // and what to do about it in `error`, when there is none.
  static std::optional<PhPackKey>
  findKey(const std::string &name, const PhEngineConfig &launch,
          const std::filesystem::path &folder,
          const std::filesystem::path &userFolder, std::string &error);
  // The one in a file. Nothing when there is no such file or it is no key,
  // which `error` then says.
  static std::optional<PhPackKey> readKey(const std::filesystem::path &file,
                                          std::string &error);

  // Why neither a program nor a folder can be called this on every system, for
  // a person to read; empty when they can.
  static std::string problemWithName(const std::string &name);
};

// The program that runs projects, to start another of it: PhantomRuntime
// beside this one, and in an exported application the application itself.
PH_API std::string phRuntimeProgram();