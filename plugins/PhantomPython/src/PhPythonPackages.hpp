#pragma once

#include <scripting/PhScriptPackage.hpp>

#include <filesystem>
#include <string>
#include <vector>

// Python's packages: pip, the one the plugin carries, locks the project's list
// into pylock.<platform>.toml (PEP 751) at the project root and installs what
// it names into <project>/.phantom/python/<platform>, which goes on sys.path.
// An export carries that folder, so the exported program never runs pip.
//
// The lock is per platform because pip settles on the wheels of the machine
// it runs on; the first machine of a platform to install writes that one.
class PhPythonPackages : public PhScriptPackageBackend {
public:
  // `python` runs pip; empty installs nothing.
  explicit PhPythonPackages(std::filesystem::path python);
  ~PhPythonPackages() override;

  // The one the plugin registered, for its settings section; null when none.
  static PhPythonPackages *current();

  std::string language() const override { return "python"; }
  std::vector<PhScriptPackage> packages() const override;
  bool setPackages(const std::vector<PhScriptPackage> &packages) override;
  std::vector<PhScriptPackageIndex> indexes() const override;
  bool upToDate(const PhScriptPackageJob &job) override;
  PhScriptPackageStatus sync(const PhScriptPackageJob &job,
                             std::stop_token stop,
                             const Progress &progress) override;
  std::vector<std::string> versions(const std::string &name,
                                    const PhScriptPackageIndexes &indexes,
                                    std::string &error) override;

  // Main thread, before scripts run: what is installed and still matches
  // the list goes on sys.path at once, rather than once the server's thread
  // has looked. The server's sync does the rest.
  void settle();

  // Where a project's packages go on this platform, and its lock.
  static std::filesystem::path folderOf(const std::filesystem::path &project);
  static std::filesystem::path lockOf(const std::filesystem::path &project);
  // How pip is asked for `package`: "numpy[extra]>=2", "x @ file:///...".
  // A source naming one of the project's indexes is no URL: pip looks in
  // every index for every package.
  static std::string
  requirementOf(const PhScriptPackage &package,
                const std::filesystem::path &project,
                const std::vector<PhScriptPackageIndex> &indexes = {});
  // pip's environment for `indexes`: PIP_INDEX_URL and PIP_EXTRA_INDEX_URL,
  // with their secrets. Nothing when there are none.
  static std::vector<std::pair<std::string, std::string>>
  environmentOf(const PhScriptPackageIndexes &indexes);

private:
  std::filesystem::path _python;
};
