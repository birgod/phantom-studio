#include "plugin/PhExportedApp.hpp"

#include "PhEngine.hpp"
#include "core/PhString.hpp"
#include "os/PhFileMounts.hpp"
#include "os/PhFilePack.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhProcess.hpp"
#include "serialization/PhArchiveFile.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <string_view>

namespace {

constexpr size_t kLongestName = 64;

std::string lowered(std::string_view text) {
  std::string lower(text);
  std::ranges::transform(lower, lower.begin(), [](unsigned char c) {
    return PhString::toAsciiLower(c);
  });
  return lower;
}

// The devices of DOS, which Windows still finds under any extension.
bool isDevice(std::string_view name) {
  const std::string stem = lowered(name.substr(0, name.find('.')));
  if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul")
    return true;
  return stem.size() == 4 &&
         (stem.starts_with("com") || stem.starts_with("lpt")) &&
         stem.back() >= '1' && stem.back() <= '9';
}

// `text` as a part of an identifier. What it loses of a name in other letters
// it has in a number, so that two of those are not one.
std::string identifierPart(std::string_view text) {
  std::string part;
  uint32_t number = 2166136261u; // FNV-1a
  bool isWhole = true;
  for (const unsigned char c : text) {
    number = (number ^ c) * 16777619u;
    if (PhString::isAsciiAlnum(c))
      part += static_cast<char>(PhString::toAsciiLower(c));
    else if (c >= 0x80)
      isWhole = false;
    else if (!part.empty() && part.back() != '-')
      part += '-';
  }
  while (part.ends_with('-'))
    part.pop_back();
  if (isWhole && !part.empty())
    return part;
  return std::format("{}{}x{:08x}", part, part.empty() ? "" : "-", number);
}

// The folder a bundle is in that has these resources; empty when they are no
// bundle's.
std::filesystem::path besideBundle(const std::filesystem::path &resources) {
  const std::filesystem::path contents = resources.parent_path();
  const std::filesystem::path bundle = contents.parent_path();
  return resources.filename() == "Resources" &&
                 contents.filename() == "Contents" &&
                 bundle.extension() == ".app"
             ? bundle.parent_path()
             : std::filesystem::path();
}

} // namespace

std::string PhExportedApp::identifier() const {
  return "app." + (company.empty() ? "" : identifierPart(company) + ".") +
         identifierPart(name);
}

std::string PhExportedApp::fileName() const {
  std::string file = name;
  if (!version.empty())
    file += '-';
  for (const char c : version)
    file += PhString::isAsciiAlnum(static_cast<unsigned char>(c)) || c == '.' ||
                    c == '-' || c == '+'
                ? c
                : '_';
  return file;
}

bool PhExportedApp::isIn(const std::filesystem::path &folder) {
  std::error_code error;
  if (std::filesystem::exists(folder / kFile, error))
    return true;
  // Only where there is nothing else: applications lie side by side in a
  // folder that is no export.
  bool isThere = false;
  for (const auto &entry : std::filesystem::directory_iterator(folder, error)) {
    const std::filesystem::path name = entry.path().filename();
    if (name == ".DS_Store" || name == kCredits)
      continue;
    if (isThere || name.extension() != ".app" ||
        !std::filesystem::exists(
            entry.path() / "Contents" / "Resources" / kFile, error))
      return false;
    isThere = true;
  }
  return isThere;
}

std::optional<PhExportedApp>
PhExportedApp::read(const std::filesystem::path &folder) {
  const std::filesystem::path file = folder / kFile;
  std::error_code error;
  if (!std::filesystem::exists(file, error))
    return std::nullopt;
  const auto document =
      PhArchiveFile::read(PhFilePath::toUtf8(file), PhArchive::Format::TOML);
  const PhArchive *app = document ? document->find("app") : nullptr;
  if (!app)
    return std::nullopt;
  PhExportedApp found;
  found.name = app->value("name", "");
  found.company = app->value("company", "");
  found.version = app->value("version", "");
  found.remoteManagement = app->value("remoteManagement", false);
  found.siteSetup = app->value("siteSetup", true);
  if (!problemWithName(found.name).empty())
    return std::nullopt;
  return found;
}

bool PhExportedApp::write(const std::filesystem::path &folder) const {
  PhArchive document = PhArchive::object();
  PhArchive &app = document["app"];
  app["name"] = name;
  app["company"] = company;
  app["version"] = version;
  app["remoteManagement"] = remoteManagement;
  app["siteSetup"] = siteSetup;
  return PhArchiveFile::write(PhFilePath::toUtf8(folder / kFile),
                              std::move(document), PhArchive::Format::TOML);
}

bool PhExportedApp::mountProject(const std::filesystem::path &folder,
                                 const std::filesystem::path &userFolder,
                                 std::string *error, const PhPackKey *key) {
  std::error_code none;
  if (!std::filesystem::exists(folder / kPack, none))
    return true;
  auto pack = PhFilePack::open(folder / kPack, error, key);
  if (!pack)
    return false;
  PhFileMounts::mount(folder / kProject, std::move(pack),
                      userFolder / kProject);
  return true;
}

std::optional<PhPackKey>
PhExportedApp::readKey(const std::filesystem::path &file, std::string &error) {
  // Longer than any key with a line of its own around every digit.
  constexpr size_t kLongest = 256;
  std::ifstream in(file, std::ios::binary);
  if (!in)
    return std::nullopt;
  std::string text(kLongest + 1, '\0');
  in.read(text.data(), static_cast<std::streamsize>(text.size()));
  text.resize(static_cast<size_t>(in.gcount()));
  auto key = PhPackKey::fromText(text);
  if (!key)
    error = std::format("{} is not a key", PhFilePath::toUtf8(file));
  return key;
}

std::optional<PhPackKey>
PhExportedApp::findKey(const std::string &name, const PhEngineConfig &launch,
                       const std::filesystem::path &folder,
                       const std::filesystem::path &userFolder,
                       std::string &error) {
  error.clear();
  if (const auto given = launch.secret(kKeySecret)) {
    auto key = PhPackKey::fromText(*given);
    if (!key)
      error = std::format("The secret {} it was started with is not a key",
                          kKeySecret);
    return key;
  }
  const std::string file = name + kKeyExtension;
  for (const std::filesystem::path &place :
       {userFolder, folder, besideBundle(folder)}) {
    if (place.empty())
      continue;
    auto key = readKey(place / PhFilePath::fromUtf8(file), error);
    if (key || !error.empty())
      return key;
  }
  error = std::format("Its key is missing. Put the file {} beside the program "
                      "or, to keep it when the program is replaced, into\n{}",
                      file, PhFilePath::toUtf8(userFolder));
  return std::nullopt;
}

std::string PhExportedApp::problemWithName(const std::string &name) {
  if (name.empty())
    return "A name is missing";
  if (name.size() > kLongestName)
    return std::format("'{}' is too long for a name", name);
  if (name.find_first_of("<>:\"/\\|?*") != std::string::npos ||
      std::ranges::any_of(name, [](unsigned char c) { return c < 0x20; }))
    return std::format("'{}' has a character no file name takes "
                       "(< > : \" / \\ | ? *)",
                       name);
  if (name.front() == ' ' || name.front() == '.' || name.back() == ' ' ||
      name.back() == '.')
    return std::format("'{}' begins or ends with a space or a full stop", name);
  if (isDevice(name))
    return std::format("'{}' is the name of a device on Windows", name);
  // Its settings would be Phantom Studio's.
  if (const std::string lower = lowered(name);
      lower == "phantomstudio" || lower == "phantomruntime")
    return std::format("'{}' is this program's own name", name);
  return {};
}

std::string phRuntimeProgram() {
  if (!PhEngine::instance().config().application.empty())
    return PhProcess::currentProgram();
  return PhProcess::siblingProgram("PhantomRuntime");
}