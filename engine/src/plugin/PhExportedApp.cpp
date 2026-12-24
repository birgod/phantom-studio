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

} // namespace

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
                                 std::string *error) {
  std::error_code none;
  if (!std::filesystem::exists(folder / kPack, none))
    return true;
  auto pack = PhFilePack::open(folder / kPack, error);
  if (!pack)
    return false;
  PhFileMounts::mount(folder / kProject, std::move(pack),
                      userFolder / kProject);
  return true;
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