#include "plugin/PhMacApplication.hpp"

#include "os/PhFilePath.hpp"
#include "os/PhProcess.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <format>
#include <fstream>
#include <random>
#include <string_view>
#include <system_error>
#include <thread>

namespace fs = std::filesystem;

namespace {

constexpr const char *kCodesign = "/usr/bin/codesign";

// What a program that Apple is to pass has to say it does: scripts and pages
// are compiled as they run, plugins are other people's libraries, and cameras
// and microphones are sources.
constexpr std::string_view kEntitlements =
    R"(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>com.apple.security.cs.allow-jit</key>
    <true/>
    <key>com.apple.security.cs.allow-unsigned-executable-memory</key>
    <true/>
    <key>com.apple.security.cs.disable-library-validation</key>
    <true/>
    <key>com.apple.security.device.audio-input</key>
    <true/>
    <key>com.apple.security.device.camera</key>
    <true/>
</dict>
</plist>
)";

std::string escaped(std::string_view text) {
  std::string out;
  for (const char c : text)
    if (c == '&')
      out += "&amp;";
    else if (c == '<')
      out += "&lt;";
    else if (c == '>')
      out += "&gt;";
    else
      out += c;
  return out;
}

// "1.2 beta" as macOS compares versions: "1.2".
std::string numbersOf(const std::string &version) {
  std::string out;
  int count = 0;
  for (const char c : version) {
    const bool isDigit = c >= '0' && c <= '9';
    if (!isDigit &&
        (c != '.' || out.empty() || out.back() == '.' || ++count == 3))
      break;
    out += c;
  }
  if (out.ends_with('.'))
    out.pop_back();
  return out.empty() ? "1" : out;
}

void appendBig(std::vector<uint8_t> &out, uint32_t value) {
  for (int shift = 24; shift >= 0; shift -= 8)
    out.push_back(static_cast<uint8_t>(value >> shift));
}

enum class Binary { None, Library, Program };

// By what is in it: a framework's has no extension to go by.
Binary binaryOf(const fs::path &file) {
  std::ifstream in(file, std::ios::binary);
  std::array<uint8_t, 16> head{};
  in.read(reinterpret_cast<char *>(head.data()), head.size());
  if (in.gcount() != static_cast<std::streamsize>(head.size()))
    return Binary::None;
  constexpr std::array<uint8_t, 4> kOne = {0xCF, 0xFA, 0xED, 0xFE};
  constexpr std::array<uint8_t, 4> kSeveral = {0xCA, 0xFE, 0xBA, 0xBE};
  if (std::equal(kOne.begin(), kOne.end(), head.begin()))
    return head[12] == 2 ? Binary::Program : Binary::Library;
  // For several processors, or a class of Java, which has a version there that
  // is no number of processors.
  if (std::equal(kSeveral.begin(), kSeveral.end(), head.begin()) &&
      head[4] == 0 && head[5] == 0 && head[6] == 0 && head[7] < 20)
    return Binary::Library;
  return Binary::None;
}

struct WorkFolder {
  fs::path path;
  WorkFolder() {
    std::error_code failed;
    path = fs::temp_directory_path(failed) /
           std::format("ph-app-{}", std::random_device{}());
    fs::create_directories(path, failed);
  }
  ~WorkFolder() {
    std::error_code failed;
    fs::remove_all(path, failed);
  }
};

// Each with its own signature, the innermost first, as each is sealed by what
// it is in.
std::string signForOthers(const fs::path &bundle, const PhMacSigning &signing) {
  const WorkFolder work;
  const fs::path entitlements = work.path / "entitlements.plist";
  std::ofstream(entitlements, std::ios::binary) << kEntitlements;
  const std::vector<std::string> plain = {"--force",   "--timestamp",
                                          "--options", "runtime",
                                          "--sign",    signing.identity};
  std::vector<std::string> entitled = plain;
  entitled.insert(entitled.end(),
                  {"--entitlements", PhFilePath::toUtf8(entitlements)});

  std::vector<fs::path> libraries, programs;
  const fs::path own = bundle / "Contents" / "MacOS";
  std::error_code none;
  for (auto it = fs::recursive_directory_iterator(bundle, none);
       !none && it != fs::recursive_directory_iterator(); it.increment(none)) {
    if (it->is_symlink(none) || !it->is_regular_file(none) ||
        it->path().parent_path() == own)
      continue;
    if (const Binary kind = binaryOf(it->path()); kind != Binary::None)
      (kind == Binary::Program ? programs : libraries).push_back(it->path());
  }
  const auto depth = [](const fs::path &path) {
    return std::distance(path.begin(), path.end());
  };
  const auto sign = [&](std::vector<fs::path> &files,
                        const std::vector<std::string> &with) -> std::string {
    std::ranges::sort(files, [&](const fs::path &a, const fs::path &b) {
      return std::pair(-depth(a), a) < std::pair(-depth(b), b);
    });
    for (const fs::path &file : files) {
      std::vector<std::string> args = with;
      args.push_back(PhFilePath::toUtf8(file));
      if (std::string problem = PhProcess::run(kCodesign, args);
          !problem.empty())
        return problem;
    }
    return {};
  };
  if (std::string problem = sign(libraries, plain); !problem.empty())
    return problem;
  if (std::string problem = sign(programs, entitled); !problem.empty())
    return problem;
  std::vector<fs::path> whole = {bundle};
  return sign(whole, entitled);
}

} // namespace

std::string phMacInfo(const PhExportedApp &app, const std::string &icon,
                      const std::string &minimumSystem) {
  std::string out = R"(<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
)";
  const auto say = [&](const char *key, const std::string &value) {
    if (!value.empty())
      out += std::format("    <key>{}</key>\n    <string>{}</string>\n", key,
                         escaped(value));
  };
  say("CFBundleDevelopmentRegion", "en");
  say("CFBundleExecutable", app.name);
  say("CFBundleIconFile", icon);
  say("CFBundleIdentifier", app.identifier());
  say("CFBundleInfoDictionaryVersion", "6.0");
  say("CFBundleName", app.name);
  say("CFBundleDisplayName", app.name);
  say("CFBundlePackageType", "APPL");
  say("CFBundleShortVersionString",
      app.version.empty() ? numbersOf({}) : app.version);
  say("CFBundleVersion", numbersOf(app.version));
  say("LSMinimumSystemVersion", minimumSystem);
  say("NSHumanReadableCopyright", app.company);
  say("NSPrincipalClass", "NSApplication");
  out += "    <key>NSHighResolutionCapable</key>\n    <true/>\n";
  // Asked for by the system the first time one is opened. Without the text
  // there is no question: the process is killed.
  say("NSCameraUsageDescription", app.name + " shows what the camera sees.");
  say("NSMicrophoneUsageDescription",
      app.name + " works with what the microphone hears.");
  say("NSLocalNetworkUsageDescription",
      app.name + " works with devices on your network.");
  return out + "</dict>\n</plist>\n";
}

std::string phMinimumSystemOf(const std::string &info) {
  constexpr std::string_view kKey = "<key>LSMinimumSystemVersion</key>";
  constexpr std::string_view kOpen = "<string>";
  const size_t key = info.find(kKey);
  if (key == std::string::npos)
    return {};
  const size_t start = info.find_first_not_of(" \t\r\n", key + kKey.size());
  if (start == std::string::npos || !info.substr(start).starts_with(kOpen))
    return {};
  const size_t from = start + kOpen.size();
  const size_t end = info.find('<', from);
  return end == std::string::npos ? std::string()
                                  : info.substr(from, end - from);
}

std::vector<uint8_t> phMacIcon(const std::vector<PhProgramIcon> &pictures) {
  // The ic1x are twice the next size down, for a screen of fine pixels.
  struct Kind {
    int size;
    const char *names[2];
  };
  constexpr Kind kKinds[] = {{16, {"icp4", nullptr}},  {32, {"icp5", "ic11"}},
                             {64, {"icp6", "ic12"}},   {128, {"ic07", nullptr}},
                             {256, {"ic08", "ic13"}},  {512, {"ic09", "ic14"}},
                             {1024, {"ic10", nullptr}}};
  std::vector<uint8_t> entries;
  for (const PhProgramIcon &picture : pictures)
    for (const Kind &kind : kKinds)
      for (const char *name : kind.names)
        if (name && kind.size == picture.size) {
          entries.insert(entries.end(), name, name + 4);
          appendBig(entries, static_cast<uint32_t>(8 + picture.bytes.size()));
          entries.insert(entries.end(), picture.bytes.begin(),
                         picture.bytes.end());
        }
  if (entries.empty())
    return {};
  std::vector<uint8_t> out = {'i', 'c', 'n', 's'};
  appendBig(out, static_cast<uint32_t>(8 + entries.size()));
  out.insert(out.end(), entries.begin(), entries.end());
  return out;
}

std::string phSignMacApplication(const fs::path &bundle,
                                 const PhMacSigning &signing) {
  const std::string path = PhFilePath::toUtf8(bundle);
  // Code in MacOS and Frameworks; plugins are sealed with the signature the
  // linker gave them.
  if (std::string problem =
          signing.isForOthers()
              ? signForOthers(bundle, signing)
              : PhProcess::run(kCodesign,
                               {"--force", "--deep", "--sign", "-", path});
      !problem.empty())
    return problem;
  return PhProcess::run(kCodesign, {"--verify", "--deep", "--strict", path});
}

std::string phNotarize(const fs::path &file, const PhMacSigning &signing) {
  const WorkFolder work;
  std::error_code none;
  fs::path sent = file;
  // A bundle is a folder, which goes as an archive.
  if (fs::is_directory(file, none)) {
    sent = work.path / "application.zip";
    if (std::string problem =
            PhProcess::run("/usr/bin/ditto", {"-c", "-k", "--keepParent",
                                              PhFilePath::toUtf8(file),
                                              PhFilePath::toUtf8(sent)});
        !problem.empty())
      return problem;
  }
  std::string said;
  if (std::string problem =
          PhProcess::run("/usr/bin/xcrun",
                         {"notarytool", "submit", PhFilePath::toUtf8(sent),
                          "--keychain-profile", signing.notary, "--wait",
                          "--output-format", "json"},
                         {}, &said);
      !problem.empty())
    return problem;
  // It ends with 0 for what Apple turned down too.
  std::erase_if(said, [](char c) { return c == ' '; });
  if (said.find("\"status\":\"Accepted\"") == std::string::npos)
    return "Apple did not accept it. xcrun notarytool log says why: " + said;
  return PhProcess::run("/usr/bin/xcrun",
                        {"stapler", "staple", PhFilePath::toUtf8(file)});
}

std::string phMakeDiskImage(const fs::path &folder, const fs::path &file,
                            const std::string &name,
                            const PhMacSigning &signing) {
  // Now and then the system still looks into the image it is making.
  constexpr int kAttempts = 5;
  constexpr auto kPause = std::chrono::seconds(2);
  std::error_code failed;
  const fs::path way = folder / "Applications";
  fs::create_symlink("/Applications", way, failed);
  if (failed)
    return failed.message();
  std::string problem;
  for (int attempt = 0; attempt < kAttempts; ++attempt) {
    if (attempt > 0)
      std::this_thread::sleep_for(kPause);
    problem = PhProcess::run("/usr/bin/hdiutil",
                             {"create", "-volname", name, "-srcfolder",
                              PhFilePath::toUtf8(folder), "-format", "UDZO",
                              "-ov", PhFilePath::toUtf8(file)});
    if (problem.empty())
      break;
  }
  fs::remove(way, failed);
  if (problem.empty() && signing.isForOthers())
    problem =
        PhProcess::run(kCodesign, {"--force", "--timestamp", "--sign",
                                   signing.identity, PhFilePath::toUtf8(file)});
  return problem;
}
