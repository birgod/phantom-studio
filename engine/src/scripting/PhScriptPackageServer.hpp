#pragma once

#include "core/PhSignal.hpp"
#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"
#include "scripting/PhScriptPackage.hpp"

#include <memory>
#include <string>
#include <vector>

// What PhScriptPackageServer tells, on the main thread.
struct PH_API PhScriptPackagesChangedEvent {
  std::string language;
};

// The libraries a project's scripts use, for every language at once: the
// editor's list, an agent and a script edit them here, and the language's
// tool runs on this server's thread, one job at a time.
//
// The languages plug in a PhScriptPackageBackend; one that is not loaded has
// no packages here.
class PH_API PhScriptPackageServer : public PhSubsystem {
public:
  PhScriptPackageServer();
  ~PhScriptPackageServer() override;

  PhScriptPackageServer(const PhScriptPackageServer &) = delete;
  PhScriptPackageServer &operator=(const PhScriptPackageServer &) = delete;

  bool initialize() override;
  void finalize() override;

  // From the language plugin's initialize(); removeBackend from its
  // finalize(), which waits for a job of that language to stop.
  void addBackend(std::shared_ptr<PhScriptPackageBackend> backend);
  void removeBackend(const std::string &language);

  std::vector<std::string> languages() const;
  std::vector<PhScriptPackage> packages(const std::string &language) const;
  // Adds a package by name, or changes the version of the one listed.
  bool add(const std::string &language, const std::string &name,
           const std::string &version);
  bool remove(const std::string &language, const std::string &name);
  // Works the versions out again, within the ranges listed.
  bool update(const std::string &language);
  PhScriptPackageStatus status(const std::string &language) const;
  // The versions the index offers, newest first. Asks the network.
  std::vector<std::string> versions(const std::string &language,
                                    const std::string &name);

  // Makes the installation match the list, on this server's thread. The
  // backend asks for it when its list changed (its settings were applied).
  void sync(const std::string &language);
  // True while a job runs or waits (for its turn, not for approval).
  bool busy() const;

  // Opening someone's project must not download and run their packages'
  // code unasked: when required, a job with work to do waits
  // (WaitingForApproval) until approve() for that project. The editor
  // requires it; the runtime runs what it was given.
  void setApprovalRequired(bool required);
  // The open project's packages may be installed.
  void approve();
  bool approved() const;

  PhSignal<PhScriptPackagesChangedEvent> &changed();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
