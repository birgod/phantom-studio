#include "plugin/PhInstaller.hpp"

#include "core/PhString.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhProcess.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <fstream>
#include <random>
#include <ranges>
#include <string_view>
#include <system_error>

namespace fs = std::filesystem;

namespace {

// The most NSIS puts into one file.
constexpr uint64_t kLargest = 2000ull << 20;
// What signs the uninstaller while the installer is made: given beside the
// script and not in it, as there may be a password in it.
constexpr const char *kSignBefore = "PH_SIGN_BEFORE";
constexpr const char *kSignAfter = "PH_SIGN_AFTER";

// Everything the installed application says of itself, in both languages.
constexpr std::string_view kTexts = R"nsi(
LangString Running ${LANG_ENGLISH} "$(^Name) is running. Close it, then try again."
LangString Running ${LANG_JAPANESE} "$(^Name) が実行中です。終了してから、もう一度お試しください。"
LangString NotReplaced ${LANG_ENGLISH} "The version that is installed could not be removed."
LangString NotReplaced ${LANG_JAPANESE} "インストール済みのバージョンを削除できませんでした。"
)nsi";

// A program that runs cannot be written to.
constexpr std::string_view kNotWhileRunning = R"nsi(
!macro NotWhileRunning dir
  !define ID ${__COUNTER__}
  IfFileExists "${dir}\${PROGRAM}" 0 closed_${ID}
  again_${ID}:
    ClearErrors
    FileOpen $0 "${dir}\${PROGRAM}" a
    IfErrors 0 free_${ID}
    MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "$(Running)" /SD IDCANCEL IDRETRY again_${ID}
    SetErrorLevel 2
    Quit
  free_${ID}:
    FileClose $0
  closed_${ID}:
  !undef ID
!macroend
)nsi";

// Text as it is between the quotes of a script.
std::string inQuotes(const std::string &text) {
  std::string out = "\"";
  for (const char c : text)
    if (c == '$')
      out += "$$";
    else if (c == '"')
      out += "$\\\"";
    else
      out += c;
  return out + '"';
}

std::string native(const fs::path &path) {
  std::string text = PhFilePath::toUtf8(path);
  std::ranges::replace(text, '/', '\\');
  return text;
}

// A file on this machine, for where the script is about that: a $ is itself
// there.
std::string here(const fs::path &path) { return '"' + native(path) + '"'; }

// "1.2 beta" as the four numbers Windows wants: "1.2.0.0".
std::string fourNumbers(const std::string &version) {
  std::string out;
  size_t at = 0;
  for (int i = 0; i < 4; ++i) {
    uint32_t value = 0;
    while (at < version.size() && version[at] >= '0' && version[at] <= '9')
      value = std::min<uint32_t>(value * 10 + (version[at++] - '0'), 0xFFFF);
    // What follows something that is no number is none either.
    at = at < version.size() && version[at] == '.' ? at + 1 : version.size();
    out += (i > 0 ? "." : "") + std::to_string(value);
  }
  return out;
}

template <typename T> void append(std::ofstream &out, T value) {
  for (size_t i = 0; i < sizeof(T); ++i)
    out.put(static_cast<char>(value >> (8 * i)));
}

bool writeIcon(const fs::path &file, const std::vector<PhProgramIcon> &icon) {
  std::ofstream out(file, std::ios::binary);
  append<uint16_t>(out, 0);
  append<uint16_t>(out, 1);
  append<uint16_t>(out, static_cast<uint16_t>(icon.size()));
  size_t offset = 6 + icon.size() * 16;
  for (const PhProgramIcon &each : icon) {
    const auto side = static_cast<uint8_t>(each.size >= 256 ? 0 : each.size);
    append<uint8_t>(out, side);
    append<uint8_t>(out, side);
    append<uint16_t>(out, 0);
    append<uint16_t>(out, 1);
    append<uint16_t>(out, 32);
    append<uint32_t>(out, static_cast<uint32_t>(each.bytes.size()));
    append<uint32_t>(out, static_cast<uint32_t>(offset));
    offset += each.bytes.size();
  }
  for (const PhProgramIcon &each : icon)
    out.write(reinterpret_cast<const char *>(each.bytes.data()),
              static_cast<std::streamsize>(each.bytes.size()));
  out.close();
  return static_cast<bool>(out);
}

struct Files {
  std::vector<fs::path> files, folders; // in the folder, those above first
  uint64_t bytes = 0;
};
Files filesIn(const fs::path &folder) {
  Files found;
  std::error_code none;
  for (auto it = fs::recursive_directory_iterator(folder, none);
       !none && it != fs::recursive_directory_iterator(); it.increment(none)) {
    const fs::path name = it->path().lexically_relative(folder);
    if (it->is_directory(none)) {
      found.folders.push_back(name);
    } else {
      found.files.push_back(name);
      found.bytes += it->file_size(none);
    }
  }
  std::ranges::sort(found.files);
  std::ranges::sort(found.folders);
  return found;
}

} // namespace

std::string phInstallerName(const PhExportedApp &app) {
  std::string version;
  for (const char c : app.version)
    version += PhString::isAsciiAlnum(static_cast<unsigned char>(c)) ||
                       c == '.' || c == '-' || c == '+'
                   ? c
                   : '_';
  return app.name + (version.empty() ? "" : "-" + version) + "-setup.exe";
}

std::string phFindInstallerMaker() {
  std::error_code none;
  const std::string onPath = PhProcess::findProgram("makensis");
  if (fs::exists(PhFilePath::fromUtf8(onPath), none))
    return onPath;
  for (const char *variable : {"ProgramFiles(x86)", "ProgramFiles"})
    if (const char *programs = std::getenv(variable)) {
      const fs::path file = fs::path(programs) / "NSIS" / "makensis.exe";
      if (fs::exists(file, none))
        return PhFilePath::toUtf8(file);
    }
  return {};
}

std::string phInstallerScript(const PhInstaller &installer,
                              const fs::path &icon) {
  const PhExportedApp &app = installer.app;
  const Files files = filesIn(installer.folder);
  const std::string home =
      (app.company.empty() ? "" : app.company + "\\") + app.name;
  const std::string remover = "Uninstall " + app.name + ".exe";
  std::string shown = app.name; // with an & doubled where one is a shortcut
  for (size_t at = 0; (at = shown.find('&', at)) != std::string::npos; at += 2)
    shown.insert(at, 1, '&');

  std::string out = "Unicode true\nManifestDPIAware true\n"
                    "RequestExecutionLevel user\n"
                    "SetCompressor /SOLID lzma\n"
                    "!include MUI2.nsh\n";
  out += std::format(
      "!define PROGRAM {}\n!define REMOVER {}\n!define KEY {}\n",
      inQuotes(installer.program), inQuotes(remover),
      inQuotes("Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\" +
               (app.company.empty() ? "" : app.company + ".") + app.name));
  out += std::format("Name {} {}\n", inQuotes(app.name), inQuotes(shown));
  out += std::format("OutFile {}\n", here(installer.file));
  out += std::format("InstallDir \"$LOCALAPPDATA\\Programs\\{}\n",
                     inQuotes(home).substr(1));
  out += "InstallDirRegKey HKCU \"${KEY}\" \"InstallLocation\"\n"
         "BrandingText \" \"\n";
  out += std::format("VIProductVersion \"{}\"\n", fourNumbers(app.version));
  const auto say = [&](const char *key, const std::string &text) {
    out +=
        std::format("VIAddVersionKey /LANG=0 \"{}\" {}\n", key, inQuotes(text));
  };
  say("ProductName", app.name);
  say("ProductVersion", app.version);
  say("FileVersion", app.version);
  say("FileDescription", app.name + " Setup");
  say("CompanyName", app.company);
  say("LegalCopyright", app.company);
  if (!icon.empty()) {
    out += std::format("!define MUI_ICON {0}\n!define MUI_UNICON {0}\n",
                       here(icon));
  }
  if (installer.signer) {
    const bool hasMore = !installer.signer->commandLine().second.empty();
    out += std::format("!uninstfinalize \"%{}%%1{}\" = 0\n", kSignBefore,
                       hasMore ? std::format("%{}%", kSignAfter) : "");
  }
  out += "!define MUI_FINISHPAGE_RUN \"$INSTDIR\\${PROGRAM}\"\n"
         "!insertmacro MUI_PAGE_DIRECTORY\n"
         "!insertmacro MUI_PAGE_INSTFILES\n"
         "!insertmacro MUI_PAGE_FINISH\n"
         "!insertmacro MUI_UNPAGE_CONFIRM\n"
         "!insertmacro MUI_UNPAGE_INSTFILES\n"
         "!insertmacro MUI_LANGUAGE \"English\"\n"
         "!insertmacro MUI_LANGUAGE \"Japanese\"\n";
  out += kTexts;
  out += kNotWhileRunning;

  // An earlier one goes first: nothing of it is to stay among the new.
  out += R"nsi(
Section
  !insertmacro NotWhileRunning "$INSTDIR"
  ReadRegStr $1 HKCU "${KEY}" "InstallLocation"
  StrCmp $1 "" fresh
  IfFileExists "$1\${REMOVER}" 0 fresh
    ExecWait '"$1\${REMOVER}" /S _?=$1' $2
    StrCmp $2 0 removed
      MessageBox MB_OK|MB_ICONSTOP "$(NotReplaced)" /SD IDOK
      SetErrorLevel 2
      Quit
    removed:
    Delete "$1\${REMOVER}"
    RMDir "$1"
  fresh:
)nsi";
  const auto inFolder = [&](const fs::path &name) {
    return name.empty() ? std::string("\"$INSTDIR\"")
                        : "\"$INSTDIR\\" + inQuotes(native(name)).substr(1);
  };
  fs::path open = "."; // no folder yet
  for (const fs::path &file : files.files) {
    if (file.parent_path() != open) {
      open = file.parent_path();
      out += std::format("  SetOutPath {}\n", inFolder(open));
    }
    out += std::format("  File {}\n", here(installer.folder / file));
  }
  out += R"nsi(  SetOutPath "$INSTDIR"
  WriteUninstaller "$INSTDIR\${REMOVER}"
)nsi";
  const std::string shortcut =
      "\"$SMPROGRAMS\\" + inQuotes(app.name + ".lnk").substr(1);
  out +=
      std::format("  CreateShortcut {} \"$INSTDIR\\${{PROGRAM}}\"\n", shortcut);
  const auto entry = [&](const char *name, const std::string &value) {
    out +=
        std::format("  WriteRegStr HKCU \"${{KEY}}\" \"{}\" {}\n", name, value);
  };
  entry("DisplayName", inQuotes(app.name));
  entry("DisplayVersion", inQuotes(app.version));
  entry("Publisher", inQuotes(app.company));
  entry("DisplayIcon", R"("$INSTDIR\${PROGRAM}")");
  entry("InstallLocation", R"("$INSTDIR")");
  entry("UninstallString", R"('"$INSTDIR\${REMOVER}"')");
  entry("QuietUninstallString", R"('"$INSTDIR\${REMOVER}" /S')");
  for (const auto &[name, value] :
       {std::pair<const char *, uint64_t>{"EstimatedSize", files.bytes >> 10},
        {"NoModify", 1},
        {"NoRepair", 1}})
    out += std::format("  WriteRegDWORD HKCU \"${{KEY}}\" \"{}\" {}\n", name,
                       value);
  out += R"nsi(SectionEnd

Section "Uninstall"
  !insertmacro NotWhileRunning "$INSTDIR"
  SetOutPath "$TEMP"
)nsi";
  for (const fs::path &file : files.files)
    out += std::format("  Delete {}\n", inFolder(file));
  for (const fs::path &folder : std::views::reverse(files.folders))
    out += std::format("  RMDir {}\n", inFolder(folder));
  out += std::format("  Delete {}\n", shortcut);
  out += R"nsi(  DeleteRegKey HKCU "${KEY}"
  Delete "$INSTDIR\${REMOVER}"
  RMDir "$INSTDIR"
)nsi";
  if (!app.company.empty())
    out += std::format("  RMDir \"$LOCALAPPDATA\\Programs\\{}\n",
                       inQuotes(app.company).substr(1));
  return out + "SectionEnd\n";
}

std::string phMakeInstaller(const PhInstaller &installer,
                            const std::string &maker) {
  if (filesIn(installer.folder).bytes > kLargest)
    return "it would hold more than 2 GB, which an installer cannot";
  std::error_code failed;
  const fs::path work = fs::temp_directory_path(failed) /
                        std::format("ph-setup-{}", std::random_device{}());
  fs::create_directories(work, failed);
  if (failed)
    return failed.message();
  const auto made = [&]() -> std::string {
    const fs::path icon =
        installer.icon.empty() ? fs::path() : work / "setup.ico";
    if (!icon.empty() && !writeIcon(icon, installer.icon))
      return "its icon could not be written";
    const fs::path script = work / "setup.nsi";
    std::ofstream out(script, std::ios::binary);
    // As UTF-8, which it is taken for by this mark.
    out << "\xEF\xBB\xBF" << phInstallerScript(installer, icon);
    out.close();
    if (!out)
      return "its script could not be written";
    std::vector<PhProcess::EnvVar> given;
    if (installer.signer) {
      const auto [before, after] = installer.signer->commandLine();
      given = {{kSignBefore, before}, {kSignAfter, after}};
    }
    fs::remove(installer.file, failed);
    PhProcess process;
    if (!process.start(maker, {"/V2", "/OUTPUTCHARSET", "UTF8", native(script)},
                       given))
      return maker + " did not start";
    process.closeStdin();
    std::string said;
    for (std::string line; process.readLine(line);)
      if (!line.empty())
        said += (said.empty() ? "" : " ") + line;
    if (process.wait() != 0 || !fs::exists(installer.file, failed))
      return said.empty() ? "NSIS could not make it" : said;
    return installer.signer ? installer.signer->sign({installer.file})
                            : std::string();
  }();
  fs::remove_all(work, failed);
  return made;
}
