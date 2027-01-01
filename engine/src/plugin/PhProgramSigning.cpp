#include "plugin/PhProgramSigning.hpp"

#include "core/PhObjectMeta.hpp"
#include "core/PhString.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhProcess.hpp"
#include "reflection/PhReflection.hpp"
#include "settings/PhCredentialSettings.hpp"
#include "settings/PhSettingsMeta.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>
#include <string_view>
#include <utility>

namespace fs = std::filesystem;

namespace {

constexpr std::string_view kFile = "{file}", kFiles = "{files}",
                           kSecret = "{secret:";
// A command line on Windows holds 32767 characters.
constexpr size_t kLongestRun = 24000;

// Windows's own, on the path or where its SDK puts it: the newest one there.
std::string findSignTool() {
  const std::string onPath = PhProcess::findProgram("signtool");
  if (std::error_code none; fs::exists(PhFilePath::fromUtf8(onPath), none))
    return onPath;
#if defined(_M_ARM64)
  constexpr const char *kMachine = "arm64";
#else
  constexpr const char *kMachine = "x64";
#endif
  const char *programs = std::getenv("ProgramFiles(x86)");
  if (!programs)
    return {};
  fs::path newest;
  std::error_code none;
  for (const auto &version : fs::directory_iterator(
           fs::path(programs) / "Windows Kits" / "10" / "bin", none)) {
    const fs::path tool = version.path() / kMachine / "signtool.exe";
    if (fs::exists(tool, none) && tool > newest)
      newest = tool;
  }
  return PhFilePath::toUtf8(newest);
}

// `argument` with the secrets it names in it.
std::string withSecrets(std::string argument, std::string &error) {
  for (size_t at; (at = argument.find(kSecret)) != std::string::npos;) {
    const size_t end = argument.find('}', at);
    if (end == std::string::npos)
      break;
    const std::string name =
        argument.substr(at + kSecret.size(), end - at - kSecret.size());
    const auto secret = phSecret(name);
    if (!secret) {
      error = phNoSecretMessage(name);
      return {};
    }
    // Not looked through again: it may hold anything.
    return argument.substr(0, at) + *secret +
           withSecrets(argument.substr(end + 1), error);
  }
  return argument;
}

std::string replaced(std::string text, std::string_view what,
                     const std::string &with) {
  for (size_t at = 0; (at = text.find(what, at)) != std::string::npos;
       at += with.size())
    text.replace(at, what.size(), with);
  return text;
}

// Whether a file is a program or a library for Windows, and has a signature.
struct Kind {
  bool isProgram = false;
  bool isSigned = false;
};
Kind kindOf(const fs::path &file) {
  constexpr size_t kPeOffset = 0x3C, kOptional = 24, kSecurity = 4;
  std::ifstream in(file, std::ios::binary);
  std::array<uint8_t, 4096> head{};
  in.read(reinterpret_cast<char *>(head.data()), head.size());
  const auto number = [&](size_t at) {
    uint32_t value = 0;
    if (at + sizeof(value) <= head.size())
      std::memcpy(&value, head.data() + at, sizeof(value));
    return value;
  };
  const size_t header = number(kPeOffset);
  if (head[0] != 'M' || head[1] != 'Z' || number(header) != 0x4550)
    return {};
  // The table of what is where begins later in a program of 64 bits.
  const bool isWide = (number(header + kOptional) & 0xFFFF) == 0x20B;
  const size_t table = header + kOptional + (isWide ? 112 : 96);
  return {true, number(table + kSecurity * 8 + 4) != 0};
}

} // namespace

std::optional<PhProgramSigner>
PhProgramSigner::of(const PhSigningSettings &settings, std::string &error) {
  PhProgramSigner signer{settings.tool, {}};
  if (settings.arguments.empty()) {
    if (settings.certificate.empty()) {
      error = "Signing needs a certificate: give the thumbprint of one this "
              "computer has in Settings > Export > Signing";
      return std::nullopt;
    }
    // As it is copied out of a window: "a1 b2 c3".
    std::string thumbprint;
    for (const char c : settings.certificate)
      if (PhString::isAsciiAlnum(static_cast<unsigned char>(c)))
        thumbprint += c;
    signer.arguments = {"sign", "/sha1", thumbprint, "/fd", "sha256"};
    if (!settings.timestamp.empty())
      for (const std::string &each :
           {std::string("/tr"), settings.timestamp, std::string("/td"),
            std::string("sha256")})
        signer.arguments.push_back(each);
    signer.arguments.emplace_back(kFiles);
  } else {
    bool hasFile = false;
    for (const std::string &argument : settings.arguments) {
      hasFile = hasFile || argument == kFiles ||
                argument.find(kFile) != std::string::npos;
      std::string problem;
      signer.arguments.push_back(withSecrets(argument, problem));
      if (!problem.empty()) {
        error = "Signing: " + problem;
        return std::nullopt;
      }
    }
    if (!hasFile) {
      error = "Signing: the arguments in Settings > Export > Signing do not "
              "say where the file goes ({file})";
      return std::nullopt;
    }
  }
  if (signer.tool.empty())
    signer.tool = findSignTool();
  if (signer.tool.empty()) {
    error = "Signing needs signtool, which is part of the Windows SDK "
            "(Signing Tools), or another tool in Settings > Export > Signing";
    return std::nullopt;
  }
  return signer;
}

std::vector<std::vector<std::string>>
PhProgramSigner::runsFor(const std::vector<fs::path> &files) const {
  const bool takesAll = std::ranges::find(arguments, kFiles) != arguments.end();
  std::vector<std::vector<std::string>> runs;
  for (size_t next = 0; next < files.size();) {
    std::vector<std::string> together;
    size_t length = 0;
    do {
      together.push_back(PhFilePath::toUtf8(files[next++]));
      length += together.back().size() + 3;
    } while (takesAll && next < files.size() && length < kLongestRun);
    std::vector<std::string> run;
    for (const std::string &argument : arguments)
      if (argument == kFiles)
        run.insert(run.end(), together.begin(), together.end());
      else
        run.push_back(replaced(argument, kFile, together.front()));
    runs.push_back(std::move(run));
  }
  return runs;
}

std::string PhProgramSigner::sign(const std::vector<fs::path> &files) const {
  for (const auto &run : runsFor(files)) {
    PhProcess process;
    if (!process.start(tool, run))
      return tool + " did not start";
    process.closeStdin();
    // Of all it says, what went wrong.
    std::string said, last;
    for (std::string line; process.readLine(line);) {
      if (line.empty())
        continue;
      last = line;
      if (PhString::toLower(line).find("error") != std::string::npos)
        said += (said.empty() ? "" : " ") + line;
    }
    if (const int code = process.wait(); code != 0)
      return !said.empty()   ? said
             : !last.empty() ? last
                             : std::format("{} ended with {}", tool, code);
  }
  return {};
}

std::pair<std::string, std::string> PhProgramSigner::commandLine() const {
  std::string line = '"' + tool + '"';
  for (const std::string &argument : arguments)
    line += " \"" + (argument == kFiles ? std::string(kFile) : argument) + '"';
  const size_t at = line.find(kFile);
  if (at == std::string::npos)
    return {line, {}};
  return {line.substr(0, at), line.substr(at + kFile.size())};
}

std::vector<fs::path> phUnsignedPrograms(const fs::path &folder) {
  std::vector<fs::path> found;
  std::error_code none;
  for (auto it = fs::recursive_directory_iterator(folder, none);
       !none && it != fs::recursive_directory_iterator(); it.increment(none))
    if (it->is_regular_file(none))
      if (const Kind kind = kindOf(it->path());
          kind.isProgram && !kind.isSigned)
        found.push_back(it->path());
  std::ranges::sort(found);
  return found;
}

PH_REGISTRATION {
  PhType<PhSigningSettings>("SigningSettings")
      .module("Plugin")
      .base<PhSettings>()
      .constructor<>()
      .typeMeta(PhMeta::SettingsScope, "User")
      .typeMeta(PhMeta::SettingsDomain, "Runtime")
      .typeMeta(PhMeta::Category, "Export")
      .typeMeta(PhMeta::Description,
                "With what this machine signs the applications it exports, "
                "for exports that ask for it.")
      .property("certificate", &PhSigningSettings::certificate)
      .meta(PhMeta::Description,
            "The thumbprint of a code signing certificate that Windows has "
            "(certmgr.msc > Personal > Certificates > its details). On macOS "
            "the name of one in the keychain: Developer ID Application: ...")
      .property("notary", &PhSigningSettings::notary)
      .meta(PhMeta::Description,
            "On macOS, the profile with which Apple is asked to notarize it, "
            "so that a Mac opens it without a warning: the name given to "
            "xcrun notarytool store-credentials. Not notarized when empty.")
      .property("timestamp", &PhSigningSettings::timestamp)
      .meta(PhMeta::Description,
            "The server asked for the time of the signature on Windows, which "
            "keeps it good after the certificate has run out. None when "
            "empty.")
      .property("tool", &PhSigningSettings::tool)
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::Description,
            "The program that signs on Windows; signtool of the Windows SDK "
            "when empty.")
      .property("arguments", &PhSigningSettings::arguments)
      .meta(PhMeta::Description,
            "What that is given, for a certificate in a file or with a "
            "service, in place of the certificate above. {file} is the "
            "program to sign, {files} by itself all of them, {secret:name} "
            "the credential of that name.");
}
