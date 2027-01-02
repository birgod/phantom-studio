// PhantomRuntime: a project run as a show, with the engine alone -- no Qt, no
// editor. What the project opens at launch (PhLaunchSettings) opens and plays
// as it was saved; the outputs come up as this machine has them patched (the
// same User settings the editor uses). It runs until SIGINT / SIGTERM (on
// Windows Ctrl+C, the console closing, or PhProcess::interrupt()).
//
//   PhantomRuntime [project folder | phantom.toml]
//                  [--scene <scene asset>]...  instead of the launch scenes
//                  [--user-dir <folder>]   settings, logs and cache of
//                                          this machine (default: the user's)
//                  [--safe-mode] [--disable-plugin <id>]...
//                  [--secret <name>=<secret>]...
//                                          a password or key an asset names
//                                          (PH_SECRET_<NAME> too; a flag
//                                          shows in the process list)
//                  [--log-slow-frames]     write the frames that take too
//                                          long into the log, with what was
//                                          heaviest in them
//                  [--machine <name>]      what this machine is called among
//                                          several that play one show, over
//                                          its settings (PH_MACHINE too)
//                  [--lead | --follow]     whether it leads them or follows;
//                                          their passphrase is the secret
//                                          show-group
//                  [--leader <address>]    follow this one, where a leader is
//                                          not found by itself
//                  [--setup]               open the page its screens,
//                                          projector shapes and sound are set
//                                          up on (PhSiteSetup), as Ctrl+F10 on
//                                          its window does
//                  [--headless]            never look for a display
//                  [--gpu required|optional|off]
//                                          what to do without a GPU
//                                          (default: run without drawing)
//                  [--export <folder>]     write the project as a folder that
//                                          runs on its own, and stop
//                  [--as application|folder]
//                                          what that is made as, over the
//                                          project's settings (Export)
//                  [--render <file>]       draw the show into a movie,
//                                          every frame of it however long that
//                                          takes, and stop: .mp4, .mov
//                                          (ProRes), or .png or .exr (linear
//                                          light) for numbered pictures
//                                          (shot.####.png) and a .wav. With it:
//                    --duration <seconds>  how long (needed)
//                    [--from <seconds>]    where in the show it begins
//                    [--view <name>]       the canvas or camera (default: the
//                                          first canvas, or the first scene's
//                                          camera)
//                    [--size <w>x<h>]      default: the view's
//                    [--fps <rate>]        60, 59.94, 60000/1001 (default: the
//                                          scene's)
//                    [--bitrate <Mbps>]
//                    [--color sdr|pq|hlg]  what a movie carries (default: sdr)
//                    [--alpha]             keep what shows nothing see-through
//                                          (.mov, .png, .exr)
//                    [--passes]            a mask of each thing or layer as
//                                          well, and of a 3D camera depth,
//                                          normals and motion (.exr)
//                    [--samples <count>]   each frame the mean of so many
//                                          pictures, up to 256 (default: 1):
//                                          smooth edges, and what moves
//                                          blurred
//                    [--shutter <degrees>] over how much of a frame they are,
//                                          of 360 (default: 180)
//                    [--renderer <name>]   draws what 3D cameras see with this
//                                          one in place of the engine's own: a
//                                          plugin brings it
//                    [--rays <count>]      of that one, for each pixel: the
//                                          more, the less noise and the longer
//                                          it takes (default: 128)
//                    [--no-denoise]        leaves what noise there is
//                    [--set <name>=<value>]
//                                          other than in the project's files,
//                                          and as often as wanted:
//                                          Lamp.intensity=3, Lamp.position.y=2,
//                                          Show.brightness=0.5 (a variable),
//                                          Red.baseColor=#ff8800 (an asset)
//                    [--vary <name>=<values>]
//                                          a movie for each value, in a folder
//                                          of the file's name with a table and
//                                          a picture of all: 1,3,10 or 1..10x5
//                                          or 1..10 step 3. Given again, each
//                                          value with each of the others
//                    [--mix every|side-by-side|random]
//                                          how they go together instead: the
//                                          first of each, then the second; or
//                                          by chance, for which 1..10 is enough
//                    [--count <number>]    of those by chance (default: 10)
//                    [--seed <number>]     which those are (default: 1)
//                    [--at-once <number>]  how many are rendered at the same
//                                          time, 1 (the default) to 8
//                    [--boxes]             <name>_boxes.json beside it: where
//                                          each thing is in each picture, in
//                                          the form of the COCO data set
//                    [--still <file.png>]  the frame in the middle as well
//   PhantomRuntime --install-plugin <file.phplugin>...
//                                          into this machine's plugins (the
//                                          user folder), and stop: where no
//                                          editor is there to install them
//   PhantomRuntime --look-into-audio-plugins <bundle> <folder>
//                                          not for a person: what a program of
//                                          ours starts to look into the audio
//                                          plugins of this computer, so that
//                                          one that crashes takes down no more
//                                          than this (PhAudioPluginLooker)
//
// Without a project it opens the one an export put beside it (project/).
//
// Under another name it is an application that was exported (PhExportedApp:
// what it is, in a file beside it). It then runs the project beside it and no
// other, exports nothing, keeps its settings under its own name, and says in a
// window why it could not start, as nobody sees where it writes. Its scenes
// play although none of them was saved playing, and where none has an output a
// window shows them (PhShowWindow), which ends it when it is closed. One whose
// key is in a file of its own takes that from the secret project-key, from
// <name>.phkey in its user folder, or from the one beside it:
//
//                  [--no-dialogs]          not in a window: for a machine with
//                                          nobody at it
//
// Exit codes: 0 stopped as asked (or installed, or rendered), 1 could not
// start (or install, or render), 2 nothing to run, 64 not used right.

#include <PhEngine.hpp>
#include <ai/PhMcpServer.hpp>
#include <audio/plugin/PhAudioPluginLooker.hpp>
#include <core/PhLog.hpp>
#include <network/PhShowGroup.hpp>
#include <network/PhShowGroupServer.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePack.hpp>
#include <os/PhFilePath.hpp>
#include <os/PhMessageBox.hpp>
#include <os/PhProcess.hpp>
#include <output/PhMovieRender.hpp>
#include <output/PhMovieRenderReport.hpp>
#include <output/PhMovieRenderServer.hpp>
#include <output/PhShowWindow.hpp>
#include <output/PhSiteSetup.hpp>
#include <plugin/PhExportedApp.hpp>
#include <plugin/PhPluginServer.hpp>
#include <plugin/PhProgramFile.hpp>
#include <plugin/PhProjectExport.hpp>
#include <scene/PhLaunchSettings.hpp>
#include <scene/PhSceneDirector.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/PhSlowStepLog.hpp>
#include <settings/PhSettingsServer.hpp>
#include <PhProject.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <csignal>
#endif

namespace fs = std::filesystem;

namespace {

constexpr int kStopped = 0;
constexpr int kCouldNotStart = 1;
constexpr int kNothingToRun = 2;
constexpr int kUsage = 64;

// Filled in the copy an export makes of this program.
constinit const volatile PhProgramKeySlot g_keySlot{};

struct Arguments {
  std::string project;
  std::vector<std::string> scenes;
  std::string exportFolder;
  std::optional<PhExportForm> exportForm;
  bool dialogs = true;
  bool setup = false;
  std::vector<std::string> installs;
  bool logsSlowFrames = false;
  // Why its project is not there, for an application.
  std::string problem;
  PhMovieRenderSettings render; // when it has a file
  // What the engine is started with; the environment first, the flags over it.
  PhEngineConfig engine = PhEngineConfig::fromEnvironment();
};

void printUsage() {
  std::fprintf(
      stderr,
      "Usage: PhantomRuntime [project folder | phantom.toml]\n"
      "                      [--scene <scene asset>]...\n"
      "                      [--user-dir <folder>]\n"
      "                      [--safe-mode] [--disable-plugin <id>]...\n"
      "                      [--secret <name>=<secret>]...\n"
      "                      [--log-slow-frames]\n"
      "                      [--machine <name>]\n"
      "                      [--lead | --follow | --leader <address>]\n"
      "                      [--headless] [--gpu required|optional|off]\n"
      "                      [--export <folder> [--as application|folder]]\n"
      "                      [--no-dialogs] [--setup]\n"
      "                      [--render <file> --duration <seconds>\n"
      "                       [--from <seconds>] [--view <canvas or camera>]\n"
      "                       [--size <w>x<h>] [--fps <rate>] "
      "[--bitrate <Mbps>]\n"
      "                       [--color sdr|pq|hlg] [--alpha]\n"
      "                       [--renderer <name>] [--rays <count>] "
      "[--no-denoise]\n"
      "                       [--set <name>=<value>]...\n"
      "                       [--vary <name>=<values>]... "
      "[--mix every|side-by-side|random]\n"
      "                       [--count <number>] [--seed <number>] "
      "[--at-once <number>]\n"
      "                       [--boxes] [--still <file.png>]]\n"
      "       PhantomRuntime --install-plugin <file.phplugin>...\n"
      "                      [--user-dir <folder>] [--headless]\n");
}

// A flag's value as a number, all of it.
bool readNumber(const char *text, double &out) {
  char *end = nullptr;
  out = std::strtod(text, &end);
  return end != text && *end == '\0' && std::isfinite(out) && out >= 0.0;
}

// "60", "59.94" (the NTSC rate it stands for) or "60000/1001".
std::optional<PhFrameRatio> frameRateFrom(const std::string &text) {
  PhFrameRatio ratio;
  char rest = 0;
  if (std::sscanf(text.c_str(), "%d/%d%c", &ratio.numerator, &ratio.denominator,
                  &rest) == 2)
    return ratio.numerator > 0 && ratio.denominator > 0 ? std::optional(ratio)
                                                        : std::nullopt;
  double fps = 0.0;
  if (!readNumber(text.c_str(), fps) || fps <= 0.0 || fps > 1000.0)
    return std::nullopt;
  return phFrameRatioFromFps(fps);
}

// The project file a folder or a file names; empty when there is none.
fs::path projectFileOf(const std::string &given) {
  const fs::path path = fs::absolute(PhFilePath::fromUtf8(given));
  const auto isThere = [](const fs::path &file) {
    return PhFile::exists(PhFilePath::toUtf8(file));
  };
  if (PhFile::isDirectory(PhFilePath::toUtf8(path))) {
    const fs::path file = path / "phantom.toml";
    return isThere(file) ? file : fs::path();
  }
  return isThere(path) ? path : fs::path();
}

bool parse(int argc, char *argv[], Arguments &out) {
  double number = 0.0;
  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    if (argument == "--scene" && i + 1 < argc)
      out.scenes.push_back(argv[++i]);
    else if (argument == "--user-dir" && i + 1 < argc)
      out.engine.userDir = argv[++i];
    else if (argument == "--export" && i + 1 < argc)
      out.exportFolder = argv[++i];
    else if (argument == "--as" && i + 1 < argc) {
      const std::string form = argv[++i];
      if (form == "application")
        out.exportForm = PhExportForm::Application;
      else if (form == "folder")
        out.exportForm = PhExportForm::Folder;
      else {
        std::fprintf(stderr,
                     "PhantomRuntime: --as is application or folder, not "
                     "'%s'\n",
                     form.c_str());
        return false;
      }
    } else if (argument == "--no-dialogs")
      out.dialogs = false;
    else if (argument == "--setup")
      out.setup = true;
    else if (argument == "--render" && i + 1 < argc)
      out.render.file = argv[++i];
    else if (argument == "--view" && i + 1 < argc)
      out.render.view = argv[++i];
    else if ((argument == "--duration" || argument == "--from" ||
              argument == "--bitrate" || argument == "--samples" ||
              argument == "--shutter" || argument == "--rays" ||
              argument == "--count" || argument == "--seed" ||
              argument == "--at-once") &&
             i + 1 < argc) {
      if (!readNumber(argv[++i], number)) {
        std::fprintf(stderr, "PhantomRuntime: %s is a number, not '%s'\n",
                     argument.c_str(), argv[i]);
        return false;
      }
      if (argument == "--duration")
        out.render.duration = number;
      else if (argument == "--from")
        out.render.start = number;
      else if (argument == "--samples")
        out.render.samples = static_cast<int>(std::clamp(
            number, 1.0, double(PhMovieRenderSettings::MostSamples)));
      else if (argument == "--rays")
        out.render.quality.rays = static_cast<int>(
            std::clamp(number, 1.0, double(PhShotQuality::MostRays)));
      else if (argument == "--count")
        out.render.variations.count = static_cast<int>(
            std::clamp(number, 1.0, double(PhVariationSettings::Most) + 1.0));
      else if (argument == "--seed")
        out.render.variations.seed =
            static_cast<int>(std::min(number, 2147483647.0));
      else if (argument == "--at-once")
        out.render.variations.atOnce = static_cast<int>(
            std::clamp(number, 1.0, double(PhVariationSettings::MostAtOnce)));
      else if (argument == "--shutter")
        out.render.shutterAngle = std::clamp(number, 0.0, 360.0);
      else
        out.render.bitrate = static_cast<int>(std::min(number, 2000.0) * 1e6);
    } else if (argument == "--size" && i + 1 < argc) {
      char rest = 0;
      if (std::sscanf(argv[++i], "%dx%d%c", &out.render.width,
                      &out.render.height, &rest) != 2 ||
          out.render.width <= 0 || out.render.height <= 0) {
        std::fprintf(stderr, "PhantomRuntime: --size is <w>x<h>, not '%s'\n",
                     argv[i]);
        return false;
      }
    } else if (argument == "--fps" && i + 1 < argc) {
      out.render.frameRate = frameRateFrom(argv[++i]);
      if (!out.render.frameRate) {
        std::fprintf(stderr, "PhantomRuntime: --fps is a rate, not '%s'\n",
                     argv[i]);
        return false;
      }
    } else if (argument == "--color" && i + 1 < argc) {
      const std::string color = argv[++i];
      if (color == "sdr")
        out.render.color = PhOutputColor::Sdr;
      else if (color == "pq")
        out.render.color = PhOutputColor::Pq;
      else if (color == "hlg")
        out.render.color = PhOutputColor::Hlg;
      else {
        std::fprintf(stderr,
                     "PhantomRuntime: --color is sdr, pq or hlg, not '%s'\n",
                     color.c_str());
        return false;
      }
    } else if (argument == "--renderer" && i + 1 < argc)
      out.render.renderer = argv[++i];
    else if (argument == "--no-denoise")
      out.render.quality.denoise = false;
    else if (argument == "--alpha")
      out.render.alpha = true;
    else if (argument == "--passes")
      out.render.passes = true;
    else if (argument == "--boxes")
      out.render.boxes = true;
    else if (argument == "--still" && i + 1 < argc)
      out.render.still = argv[++i];
    else if (argument == "--set" && i + 1 < argc)
      out.render.values.push_back(argv[++i]);
    else if (argument == "--vary" && i + 1 < argc)
      out.render.variations.values.push_back(argv[++i]);
    else if (argument == "--mix" && i + 1 < argc) {
      const std::string mix = argv[++i];
      if (mix == "every")
        out.render.variations.mix = PhVariationMix::Every;
      else if (mix == "side-by-side")
        out.render.variations.mix = PhVariationMix::SideBySide;
      else if (mix == "random")
        out.render.variations.mix = PhVariationMix::Random;
      else {
        std::fprintf(stderr,
                     "PhantomRuntime: --mix is every, side-by-side or random, "
                     "not '%s'\n",
                     mix.c_str());
        return false;
      }
    } else if (argument == "--install-plugin" && i + 1 < argc)
      out.installs.push_back(argv[++i]);
    else if (argument == "--disable-plugin" && i + 1 < argc)
      out.engine.disabledPlugins.push_back(argv[++i]);
    else if (argument == "--safe-mode")
      out.engine.safeMode = true;
    else if (argument == "--secret" && i + 1 < argc) {
      if (!out.engine.addSecret(argv[++i])) {
        std::fprintf(stderr, "PhantomRuntime: --secret is <name>=<secret>\n");
        return false;
      }
    } else if (argument == "--log-slow-frames")
      out.logsSlowFrames = true;
    else if (argument == "--machine" && i + 1 < argc)
      out.engine.machine = argv[++i];
    else if (argument == "--lead")
      out.engine.showRole = PhShowRole::Leader;
    else if (argument == "--follow")
      out.engine.showRole = PhShowRole::Follower;
    else if (argument == "--leader" && i + 1 < argc) {
      out.engine.showRole = PhShowRole::Follower;
      out.engine.showLeader = argv[++i];
    } else if (argument == "--headless")
      out.engine.display = PhEngineDisplay::Off;
    else if (argument == "--gpu" && i + 1 < argc) {
      const std::string mode = argv[++i];
      if (mode == "required")
        out.engine.gpu = PhEngineGpu::Required;
      else if (mode == "optional")
        out.engine.gpu = PhEngineGpu::Optional;
      else if (mode == "off")
        out.engine.gpu = PhEngineGpu::Off;
      else {
        std::fprintf(stderr,
                     "PhantomRuntime: --gpu is required, optional or "
                     "off, not '%s'\n",
                     mode.c_str());
        return false;
      }
    } else if (argument == "--help" || argument == "-h")
      return false;
    else if (!argument.starts_with("--") && out.project.empty())
      out.project = argument;
    else {
      std::fprintf(stderr, "PhantomRuntime: what is '%s'?\n", argv[i]);
      return false;
    }
  }
  if (out.render.file.empty() &&
      (!out.render.values.empty() || !out.render.variations.values.empty())) {
    std::fprintf(stderr, "PhantomRuntime: --set and --vary go with --render\n");
    return false;
  }
  if (!out.render.file.empty()) {
    if (out.render.duration <= 0.0) {
      std::fprintf(stderr, "PhantomRuntime: --render needs a --duration\n");
      return false;
    }
    // Stepped by the render, one frame after another.
    out.engine.sceneThreads = false;
  }
  // An application has its project in a pack; what is written to that goes
  // where its settings are.
  const bool isApplication = !out.engine.application.empty();
  if (isApplication) {
    const fs::path folder = PhFilePath::exeRoot();
    const fs::path userFolder = out.engine.userDir.empty()
                                    ? PhFilePath::userRoot()
                                    : PhFilePath::fromUtf8(out.engine.userDir);
    std::optional<PhPackKey> key = g_keySlot.read();
    bool isOpen = true;
    if (!key && PhFilePack::isEncrypted(folder / PhExportedApp::kPack)) {
      key = PhExportedApp::findKey(out.engine.application, out.engine, folder,
                                   userFolder, out.problem);
      isOpen = key.has_value();
    }
    if (!isOpen || !PhExportedApp::mountProject(
                       folder, userFolder, &out.problem, key ? &*key : nullptr))
      std::fprintf(stderr, "%s: %s\n", out.engine.application.c_str(),
                   out.problem.c_str());
  }
  // An export puts its project beside the runtime.
  const fs::path bundled = PhFilePath::exeRoot() / PhExportedApp::kProject;
  const fs::path bundledFile = projectFileOf(PhFilePath::toUtf8(bundled));
  if (isApplication) {
    // Named all the same by the application itself, for a movie it renders.
    std::error_code error;
    const bool isItsOwn =
        out.project.empty() ||
        fs::weakly_canonical(projectFileOf(out.project), error) ==
            fs::weakly_canonical(bundled / "phantom.toml", error);
    if (!isItsOwn || !out.installs.empty() || !out.exportFolder.empty()) {
      std::fprintf(stderr, "%s runs its own project, and nothing else\n",
                   out.engine.application.c_str());
      return false;
    }
  }
  if (!out.installs.empty())
    return out.project.empty() && out.scenes.empty() &&
           out.exportFolder.empty();
  // One that is not there after all is told of by who opens it.
  if (out.project.empty() && (isApplication || !bundledFile.empty()))
    out.project = PhFilePath::toUtf8(bundled);
  return !out.project.empty();
}

// A scene named on the command line: assets://, a path inside the assets
// folder, or one from here.
std::string sceneAssetPath(const std::string &given) {
  fs::path path;
  if (PhFilePath::hasVirtualPrefix(given))
    path = PhFilePath::resolve(given);
  else {
    path = PhFilePath::fromUtf8(given);
    std::error_code error;
    if (path.is_relative() &&
        PhFile::exists(PhFilePath::toUtf8(PhFilePath::assetsRoot() / path)))
      path = PhFilePath::assetsRoot() / path;
    path = fs::absolute(path);
  }
  std::string text = PhFilePath::toUtf8(path.lexically_normal());
  std::replace(text.begin(), text.end(), '\\', '/');
  return text;
}

#ifdef _WIN32
HANDLE g_finished = nullptr;

// Ctrl+C, Ctrl+Break, the console window closed, the session ending. For the
// last three Windows ends the process once this returns, so it waits (a few
// seconds at most) for the engine to have stopped.
BOOL WINAPI onConsoleEvent(DWORD event) {
  PhEngine::instance().quit();
  if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT && g_finished)
    WaitForSingleObject(g_finished, 4500);
  return TRUE;
}
#else
void onSignal(int) { PhEngine::instance().quit(); }
#endif

// Before the engine starts SDL, so SDL keeps the handlers it finds here.
void handleStopRequests() {
#ifdef _WIN32
  g_finished = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  SetConsoleCtrlHandler(onConsoleEvent, TRUE);
  // Started by another program, it has no console that program can signal:
  // PhProcess::interrupt() is how that one asks.
  if (!PhProcess::listenForInterrupt([] { PhEngine::instance().quit(); }))
    std::fprintf(stderr, "PhantomRuntime: cannot be asked to stop by another "
                         "program, only ended\n");
#else
  struct sigaction action{};
  action.sa_handler = onSignal;
  sigemptyset(&action.sa_mask);
  sigaction(SIGINT, &action, nullptr);
  sigaction(SIGTERM, &action, nullptr);
  sigaction(SIGHUP, &action, nullptr);
#endif
}

// The export's account, for a person at a terminal or a build log.
int exportProject(PhPluginServer &plugins, const std::string &folder) {
  const PhExportReport report = plugins.exportProject(folder);
  for (const auto &plugin : report.plugins) {
    std::printf("  ships %s\n", plugin.id.c_str());
    for (const auto &reason : plugin.reasons)
      std::printf("        %s\n", reason.c_str());
  }
  if (!report.leftOut.empty()) {
    std::string ids;
    for (const auto &id : report.leftOut)
      ids += (ids.empty() ? "" : ", ") + id;
    std::printf("  leaves out %s\n", ids.c_str());
  }
  if (report.packs)
    std::printf("  packs %s%lld files, %zu stay beside them as they are\n",
                report.encryption == PhExportEncryption::None ? ""
                                                              : "and encrypts ",
                static_cast<long long>(report.packed), report.loose.size());
  if (report.compressed > 0)
    std::printf("  compresses %lld textures for the GPU\n",
                static_cast<long long>(report.compressed));
  if (!report.inModels.empty())
    std::printf("  puts %zu files into the models that read them\n",
                report.inModels.size());
  if (!report.keyFile.empty())
    std::printf("  runs only with its key, %s\n", report.keyFile.c_str());
  for (const auto &file : report.loose)
    std::printf("        %s\n", file.c_str());
  if (report.signer || report.macSigning.isForOthers())
    std::printf("  is signed\n");
  if (!report.installer.empty())
    std::printf("  is installed by %s\n", report.installer.c_str());
  for (const auto &file : report.copied)
    std::printf("  copies in %s\n", file.c_str());
  for (const auto &warning : report.warnings)
    std::printf("  warning: %s\n", warning.c_str());
  for (const auto &error : report.errors)
    std::fprintf(stderr, "  error: %s\n", error.c_str());
  if (!report.succeeded)
    return kCouldNotStart;
  std::printf("  start %s to run it\n", report.program.c_str());
  std::printf("Exported to %s (%lld MB)\n", report.folder.c_str(),
              static_cast<long long>(report.bytes >> 20));
  return kStopped;
}

// Installed means it runs now, or takes the running copy's place on the next
// start.
int installPlugins(PhPluginServer &plugins,
                   const std::vector<std::string> &archives) {
  int code = kStopped;
  for (const auto &archive : archives) {
    const PhPluginInstall result = plugins.install(archive);
    const PhPluginInfo *info =
        result.succeeded ? plugins.pluginInfo(result.id) : nullptr;
    const bool installed = result.restartRequired || (info && info->isActive());
    std::fprintf(installed ? stdout : stderr, "%s\n", result.message.c_str());
    if (!installed)
      code = kCouldNotStart;
  }
  return code;
}

// From here, as a path was given; not from the project.
void fromHere(std::string &file) {
  if (!file.empty() && !PhFilePath::hasVirtualPrefix(file))
    file = PhFilePath::toUtf8(
        fs::absolute(PhFilePath::fromUtf8(file)).lexically_normal());
}

// Each of them by a program of its own; this one waits.
PhDiagnostic renderVariations(
    PhEngine &engine, const PhMovieRenderSettings &settings,
    const std::function<bool(const PhMovieRenderProgress &)> &progress) {
  auto &renders = engine.getSubsystem<PhMovieRenderServer>();
  const uint64_t id = renders.render(settings);
  bool isStopped = false;
  PhMovieRenderProgress told;
  while (true) {
    engine.update();
    const PhMovieRenderJob job = renders.findJob(id);
    if (job.isOver())
      return job.result;
    const bool isNews = job.frame != told.frame || job.frames != told.frames;
    told = {job.frame, job.frames};
    if (!isStopped &&
        (isNews ? !progress(told) : engine.state() != PhEngineState::Running)) {
      renders.stop(id);
      isStopped = true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
}

// A line now and then, for a person at a terminal or a program that waits.
int renderMovie(PhEngine &engine, PhMovieRenderSettings settings) {
  fromHere(settings.file);
  fromHere(settings.still);
  auto told = std::chrono::steady_clock::time_point();
  const auto progress = [&](const PhMovieRenderProgress &at) {
    const auto now = std::chrono::steady_clock::now();
    if (now - told >= std::chrono::milliseconds(500) || at.frame == at.frames) {
      told = now;
      std::printf("%s\n", PhMovieRenderReport::line(at).c_str());
      std::fflush(stdout);
    }
    return engine.state() == PhEngineState::Running;
  };
  const PhDiagnostic result =
      settings.variations.values.empty()
          ? phRenderMovie(settings, progress)
          : renderVariations(engine, settings, progress);
  const bool failed = result.severity == PhSeverity::Error;
  std::fprintf(failed ? stderr : stdout, "%s\n",
               PhMovieRenderReport::line(result).c_str());
  return failed ? kCouldNotStart : kStopped;
}

// An application has no play button: where every scene was saved stopped, as
// they are unless one is left playing on purpose, nothing would ever move.
void playWhereNothingDoes(PhSceneServer &scenes) {
  // A Scene Flow starts what is to play.
  if (!PhEngine::instance().getSubsystem<PhSceneDirector>().flows().empty())
    return;
  std::vector<std::shared_ptr<PhSceneRuntime>> stopped;
  for (const PhSceneInfo &info : scenes.sceneInfos())
    if (auto runtime =
            info.plays ? scenes.findRuntimeForSceneId(info.id) : nullptr) {
      // Not its state: one that was started a moment ago may not play yet.
      if (runtime->lifecycleSnapshot().autoStart)
        return;
      stopped.push_back(std::move(runtime));
    }
  for (const auto &runtime : stopped)
    runtime->start();
}

void finished() {
#ifdef _WIN32
  if (g_finished)
    SetEvent(g_finished);
#endif
}

} // namespace

int main(int argc, char *argv[]) {
  if (argc == 4 && std::string(argv[1]) == PhAudioPluginLooker::kFlag)
    return PhAudioPluginLooker::serve(argv[2], argv[3]);
  Arguments arguments;
  const std::optional<PhExportedApp> app =
      PhExportedApp::read(PhFilePath::exeRoot());
  if (app) {
    PhFilePath::setApplicationInfo(app->company, app->name);
    arguments.engine.application = app->name;
    arguments.engine.applicationId = app->identifier();
  }
  if (!parse(argc, argv, arguments)) {
    printUsage();
    return kUsage;
  }
  // Why it does not start, to whoever double clicked it.
  const auto tell = [&](std::string what, bool isLogged = true) {
    if (app && arguments.dialogs &&
        arguments.engine.display != PhEngineDisplay::Off) {
      if (isLogged)
        what += "\n\nMore is in the log:\n" +
                PhFilePath::toUtf8(PhFilePath::localRoot() / "logs");
      phShowError(app->name, what);
    }
  };
  if (!arguments.installs.empty()) {
    auto &engine = PhEngine::instance();
    if (!engine.initialize(arguments.engine)) {
      std::fprintf(stderr, "PhantomRuntime: the engine did not start\n");
      return kCouldNotStart;
    }
    const int code = installPlugins(engine.getSubsystem<PhPluginServer>(),
                                    arguments.installs);
    engine.finalize();
    return code;
  }
  const fs::path projectFile = projectFileOf(arguments.project);
  if (projectFile.empty()) {
    std::fprintf(stderr, "PhantomRuntime: no project at '%s'\n",
                 arguments.project.c_str());
    // Before there is a log.
    tell(arguments.problem.empty() ? "Its files are damaged or not all there."
                                   : arguments.problem,
         false);
    return kCouldNotStart;
  }
  // Made before the handlers go in, so none of them is the one to make it.
  auto &engine = PhEngine::instance();
  handleStopRequests();

  arguments.engine.project = PhFilePath::toUtf8(projectFile);
  if (!engine.initialize(arguments.engine)) {
    std::fprintf(stderr, "PhantomRuntime: the engine did not start\n");
    tell("It could not start on this computer.");
    finished();
    return kCouldNotStart;
  }
  int code = kStopped;
  std::string problem;
  const PhProject *project =
      engine.openProject(PhFilePath::toUtf8(projectFile));
  if (!project) {
    PH_LOG_ERROR("PhantomRuntime: could not load the project '{}'",
                 PhFilePath::toUtf8(projectFile));
    problem = "Its project could not be opened.";
    code = kCouldNotStart;
  } else if (!arguments.exportFolder.empty()) {
    if (arguments.exportForm)
      if (auto *settings = PhSettingsServer::section<PhExportSettings>())
        settings->form = *arguments.exportForm;
    auto &plugins = engine.getSubsystem<PhPluginServer>();
    code = exportProject(plugins, arguments.exportFolder);
  } else if (!arguments.render.file.empty()) {
    if (arguments.scenes.empty())
      if (const auto *launch = PhSettingsServer::section<PhLaunchSettings>())
        arguments.scenes = launch->scenes;
    for (const auto &scene : arguments.scenes)
      arguments.render.scenes.push_back(sceneAssetPath(scene));
    code = renderMovie(engine, arguments.render);
  } else {
    // Remote management, if this machine's settings serve it (MCP > In the
    // Runtime; off unless asked for), and an application was made to allow it.
    if (!app || app->remoteManagement)
      engine.getSubsystem<PhMcpServer>().serveFor(PhMcpHost::Runtime);
    // Before a scene opens: it is to start as this place has it.
    std::optional<PhSiteSetup> setup;
    if (!app || app->siteSetup) {
      setup.emplace();
      setup->listenForKey();
    }
    // Nor is a show that went down with the machine to begin anew.
    engine.getSubsystem<PhSceneDirector>().setResumes(true);
    auto &scenes = engine.getSubsystem<PhSceneServer>();
    size_t running = 0;
    if (arguments.scenes.empty())
      running = scenes.runLaunchScenes();
    else {
      // What they all draw on is read side by side first.
      std::vector<std::string> paths;
      for (const auto &scene : arguments.scenes)
        paths.push_back(sceneAssetPath(scene));
      if (!scenes.preloadScenesAndWait(paths, std::chrono::minutes(2)))
        PH_LOG_WARN("PhantomRuntime: starting before all the scenes use has "
                    "loaded (still loading after 2 minutes)");
      for (const auto &path : paths) {
        if (!scenes.runSceneAsset(path).empty())
          ++running;
        else
          PH_LOG_ERROR("PhantomRuntime: the scene '{}' did not open", path);
      }
    }
    // One that follows plays what its leader does, which may be nothing yet.
    const auto *show = engine.findSubsystem<PhShowGroupServer>();
    const auto group = show ? show->group() : nullptr;
    const bool follows = group && !group->leads();
    if (running == 0 && !follows) {
      PH_LOG_ERROR(
          "PhantomRuntime: nothing to run. Name the scenes the project opens "
          "at launch (Settings > Project > Scenes at Launch in the editor), or "
          "give --scene.");
      problem = "There is nothing in it to run.";
      code = kNothingToRun;
    } else {
      PH_LOG_INFO("PhantomRuntime: running '{}' ({} scene{})", project->name(),
                  running, running == 1 ? "" : "s");
      std::unique_ptr<PhShowWindow> window;
      if (app) {
        // What a follower plays is its leader's to say.
        if (!follows)
          playWhereNothingDoes(scenes);
        if (arguments.engine.display != PhEngineDisplay::Off)
          window = PhShowWindow::openWhereNoneIs();
      }
      if (setup && arguments.setup)
        setup->open();
      std::optional<PhSlowStepLog> slowSteps;
      if (arguments.logsSlowFrames)
        slowSteps.emplace();
      engine.run();
      slowSteps.reset();
      PH_LOG_INFO("PhantomRuntime: stopping");
    }
  }
  engine.finalize();
  finished();
  if (!problem.empty())
    tell(problem);
  return code;
}
