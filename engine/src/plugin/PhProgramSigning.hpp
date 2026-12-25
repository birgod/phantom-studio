#pragma once

#include "reflection/PhApi.hpp"
#include "settings/PhSettings.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

// With what this machine signs the programs it exports, so that Windows and
// macOS say whose they are. This machine's and never the project's: what is run
// here is not for a project from somewhere else to say.
class PH_API PhSigningSettings : public PhSettings {
public:
  // The thumbprint of a certificate that Windows has, its key on a token or
  // not. On macOS the name of one in the keychain.
  std::string certificate;
  // On macOS: the profile of notarytool with which Apple is asked to look at
  // it. The rest of these is for Windows.
  std::string notary;
  // Asked for the time, which keeps the signature good after the certificate
  // has run out.
  std::string timestamp = "http://timestamp.digicert.com";
  // For a certificate that is somewhere else (a file, a service). The program,
  // Windows's signtool when empty, and what it is given: {file} is the
  // program to sign, {files} by itself all of them, and {secret:name} the
  // credential of that name.
  std::string tool;
  std::vector<std::string> arguments;
};

// How programs are signed, found out once for an export.
struct PH_API PhProgramSigner {
  std::string tool;
  std::vector<std::string> arguments; // with {file} or {files} in them

  // As the settings say; nothing, and what to do about it in `error`, when
  // they do not say enough.
  static std::optional<PhProgramSigner> of(const PhSigningSettings &settings,
                                           std::string &error);

  // Each set of arguments that signs `files` between them.
  std::vector<std::vector<std::string>>
  runsFor(const std::vector<std::filesystem::path> &files) const;
  // Returns the reason when one could not be signed, empty otherwise.
  std::string sign(const std::vector<std::filesystem::path> &files) const;

  // The same for one file as a command line: what comes before its path and
  // what comes after it.
  std::pair<std::string, std::string> commandLine() const;
};

// The programs and libraries under `folder` that nobody has signed. Those that
// somebody has keep their signature: it says whose they are.
PH_API std::vector<std::filesystem::path>
phUnsignedPrograms(const std::filesystem::path &folder);
