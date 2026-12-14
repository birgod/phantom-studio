#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

// A library a project's scripts use, from the language's package index (PyPI,
// NuGet, crates.io). What a person asks for: the version the tool settles on
// is the lock file's, committed beside it, so every machine and every export
// installs the same one.
struct PH_API PhScriptPackage {
  std::string name;
  // A range in the language's own spelling (">=2,<3", "13.*", "1.0"). Empty:
  // the newest when it is first locked.
  std::string version;
  // Rust's features, Python's extras.
  std::vector<std::string> features;
  // Empty: the language's index. Otherwise the name of one of the project's
  // indexes, a git URL or a path in the project.
  std::string source;

  bool operator==(const PhScriptPackage &) const = default;
};

// An index of the project's own, beside the language's or in its place: a
// company's. The project names it and the secret it takes; the secret is
// each machine's (CredentialSettings), never the project's.
struct PH_API PhScriptPackageIndex {
  // Letters, digits, '-' and '_': the tools take it as a key and in the name
  // of an environment variable.
  std::string name;
  std::string url;
  // The secret's name: "user:password", or a token alone. Empty: none.
  std::string credential;
  // Only this index, not the language's: a mirror of it. Also what keeps a
  // public package of the same name from being taken for the company's.
  bool replacesDefault = false;

  bool operator==(const PhScriptPackageIndex &) const = default;
};

// The indexes a tool is run with, their secrets read on the main thread. A
// tool gets a secret in its environment only, and what it says comes back
// with the secret taken out.
struct PH_API PhScriptPackageIndexes {
  std::vector<PhScriptPackageIndex> list;
  // By index name. Missing: no secret on this machine for its credential.
  std::map<std::string, std::string> secrets;

  const PhScriptPackageIndex *find(const std::string &name) const;
  // The first thing that keeps them from being used: a name a tool cannot
  // take, a secret this machine does not have, a secret over plain http.
  // Empty when none.
  std::string problem() const;
  // The secret as a user and a password: a token alone is the user.
  static std::pair<std::string, std::string> userOf(const std::string &secret);
  // `url` with the index's secret in it (https://user:password@host/...),
  // percent-encoded; `url` itself when it has none.
  std::string urlWithSecret(const PhScriptPackageIndex &index) const;
  // `text` with every secret, as it is and as a URL carries it, made "****".
  std::string redacted(std::string text) const;

  bool operator==(const PhScriptPackageIndexes &) const = default;
};

// One package as the lock has it.
struct PH_API PhScriptPackageVersion {
  std::string name;
  std::string version;

  bool operator==(const PhScriptPackageVersion &) const = default;
};

enum class PhScriptPackageState : uint8_t {
  Ready,     // installed as listed, or nothing listed
  Resolving, // working out versions: the lock is written
  Installing,
  Failed,
  // Installed, but scripts still hold the versions before: they are used once
  // the program starts again.
  RestartNeeded,
  // Would download and install, and waits for someone to say it may
  // (PhScriptPackageServer::approve).
  WaitingForApproval,
};

struct PH_API PhScriptPackageStatus {
  PhScriptPackageState state = PhScriptPackageState::Ready;
  PhDiagnostic diagnostic;
  // What the lock settled on, dependencies included.
  std::vector<PhScriptPackageVersion> locked;
  // The end of what the tool said, when it failed.
  std::string output;
};

// What a backend is asked to make true.
struct PH_API PhScriptPackageJob {
  std::filesystem::path project;
  std::vector<PhScriptPackage> packages;
  // Work the versions out again even where the lock already answers.
  bool resolve = false;
  PhScriptPackageIndexes indexes;
};

// One language's packages: the language plugin implements it and hands it to
// PhScriptPackageServer. The tool is the language's own (pip, dotnet, cargo);
// what is common -- when to run it, its state, the UI and the export -- is not.
class PH_API PhScriptPackageBackend {
public:
  using Progress =
      std::function<void(PhScriptPackageState, const std::string &message)>;

  virtual ~PhScriptPackageBackend() = default;

  // The language's name, as PhScriptingServer knows it ("python").
  virtual std::string language() const = 0;

  // The project's list, kept where the language keeps it (its Project
  // settings). Main thread. Writing it makes the backend ask for a sync.
  virtual std::vector<PhScriptPackage> packages() const = 0;
  virtual bool setPackages(const std::vector<PhScriptPackage> &packages) = 0;
  // The project's own indexes, from the same settings. Main thread.
  virtual std::vector<PhScriptPackageIndex> indexes() const = 0;

  // Whether `job` is already true on disk: nothing to download, no tool to
  // run. On the server's thread; reads files only.
  virtual bool upToDate(const PhScriptPackageJob &job) = 0;

  // Makes the project's installation match `job`: the lock when the list
  // changed, then what the lock names. On the server's thread; `progress`
  // says what it is doing. Stops early when `stop` is asked.
  virtual PhScriptPackageStatus sync(const PhScriptPackageJob &job,
                                     std::stop_token stop,
                                     const Progress &progress) = 0;

  // The versions the index offers for `name`, newest first. Any thread;
  // asks the network. Empty with `error` set when it could not.
  virtual std::vector<std::string>
  versions(const std::string &name, const PhScriptPackageIndexes &indexes,
           std::string &error) = 0;
};
