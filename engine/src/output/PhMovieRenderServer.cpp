#include "output/PhMovieRenderServer.hpp"

#include "PhEngine.hpp"
#include "core/PhActivity.hpp"
#include "core/PhFrameRate.hpp"
#include "core/PhLog.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhProcess.hpp"
#include "output/PhMovieRenderReport.hpp"
#include "plugin/PhExportedApp.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhTimelineComponent3d.hpp"
#include "scene/PhCameraFeed.hpp"
#include "scene/PhLaunchSettings.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhTimelineLayerComponent.hpp"
#include "settings/PhSettingsServer.hpp"
#include "PhProject.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <format>
#include <mutex>
#include <stop_token>
#include <thread>
#include <utility>

namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

// Of a render told to stop: to finish its file, before it is ended.
constexpr auto kStopsWithin = 30s;
// The same when this program is ending, and a person waits for it to.
constexpr auto kQuitsWithin = 10s;
constexpr double kDefaultDuration = 10.0;

struct Entry {
  PhMovieRenderJob job;
  std::string project;
  bool stop = false;
};

// On the main thread, where the editor and scripts listen. Looked up again
// there: the server may be gone by the time the task runs.
void announce(uint64_t jobId) {
  PhEngine::instance().post([jobId] {
    if (auto *server =
            PhEngine::instance().findSubsystem<PhMovieRenderServer>())
      server->changed().notify({jobId});
  });
}

std::string number(double value) { return std::format("{}", value); }

std::vector<std::string> argumentsFor(const Entry &entry) {
  const PhMovieRenderSettings &settings = entry.job.settings;
  std::vector<std::string> args{
      entry.project,
      "--user-dir",
      PhFilePath::toUtf8(PhFilePath::userRoot()),
      // No window of it is to be seen; the GPU is there all the same.
      "--headless",
      "--render",
      settings.file,
      "--duration",
      number(settings.duration),
  };
  const auto add = [&](const char *flag, std::string value) {
    args.emplace_back(flag);
    args.push_back(std::move(value));
  };
  for (const auto &scene : settings.scenes)
    add("--scene", scene);
  if (!settings.view.empty())
    add("--view", settings.view);
  if (settings.start > 0.0)
    add("--from", number(settings.start));
  if (settings.width > 0 && settings.height > 0)
    add("--size", std::format("{}x{}", settings.width, settings.height));
  if (settings.frameRate)
    add("--fps", std::format("{}/{}", settings.frameRate->numerator,
                             settings.frameRate->denominator));
  if (settings.bitrate > 0)
    add("--bitrate", number(settings.bitrate / 1e6));
  if (settings.color != PhOutputColor::Sdr)
    add("--color", settings.color == PhOutputColor::Pq ? "pq" : "hlg");
  if (settings.alpha)
    args.emplace_back("--alpha");
  if (settings.passes)
    args.emplace_back("--passes");
  if (settings.samples > 1) {
    add("--samples", std::to_string(settings.samples));
    add("--shutter", number(settings.shutterAngle));
  }
  return args;
}

// What an error in its log says, past the time and place; empty when `line`
// is none.
std::string errorIn(const std::string &line) {
  constexpr std::string_view kError = "[error]";
  const size_t at = line.find(kError);
  if (at == std::string::npos)
    return {};
  const size_t place = line.find("] ", at + kError.size());
  return line.substr(place == std::string::npos ? at + kError.size()
                                                : place + 2);
}

std::string refusal(const Entry &entry, const std::string &program) {
  const PhMovieRenderSettings &settings = entry.job.settings;
  std::error_code error;
  if (entry.project.empty())
    return "Cannot render: no project is open.";
  if (settings.scenes.empty())
    return "Cannot render: no scene was named, and the project opens none at "
           "launch.";
  if (settings.file.empty())
    return "Cannot render: no file was named.";
  if (!std::isfinite(settings.duration) || settings.duration <= 0.0)
    return "Cannot render: there is nothing to render: give it a duration.";
  if (!std::filesystem::is_regular_file(PhFilePath::fromUtf8(program), error))
    return "Cannot render: there is no " + program + ".";
  return {};
}
} // namespace

struct PhMovieRenderServer::Impl {
  mutable std::mutex mutex;
  std::condition_variable_any wake;
  std::vector<Entry> entries; // by id, which counts from 1
  std::string program = phRuntimeProgram();
  PhSignal<PhMovieRenderChangedEvent> changed;
  // Last: the others outlive it.
  std::jthread worker;

  // Under the mutex.
  Entry *find(uint64_t id) {
    return id > 0 && id <= entries.size() ? &entries[id - 1] : nullptr;
  }
  Entry *nextWaiting() {
    const auto found = std::ranges::find_if(entries, [](const Entry &entry) {
      return entry.job.state == PhMovieRenderState::Waiting;
    });
    return found == entries.end() ? nullptr : &*found;
  }

  void run(const std::stop_token &quit) {
    while (true) {
      Entry entry;
      std::string renderer;
      {
        std::unique_lock lock(mutex);
        if (!wake.wait(lock, quit, [&] { return nextWaiting() != nullptr; }) ||
            quit.stop_requested())
          return;
        Entry *next = nextWaiting();
        next->job.state = PhMovieRenderState::Rendering;
        entry = *next;
        renderer = program;
      }
      announce(entry.job.id);
      bool stopped = false;
      PhDiagnostic result = render(entry, renderer, quit, stopped);
      if (result.severity == PhSeverity::Error)
        PH_LOG_ERROR("{}", result.message);
      else
        PH_LOG_INFO("{}", result.message);
      {
        std::lock_guard lock(mutex);
        PhMovieRenderJob &job = find(entry.job.id)->job;
        job.state = result.severity == PhSeverity::Error
                        ? PhMovieRenderState::Failed
                    : stopped ? PhMovieRenderState::Stopped
                              : PhMovieRenderState::Done;
        job.result = std::move(result);
      }
      announce(entry.job.id);
    }
  }

  PhDiagnostic render(const Entry &entry, const std::string &renderer,
                      const std::stop_token &quit, bool &stopped) {
    PhActivity activity(
        "Rendering " +
        PhFilePath::toUtf8(
            PhFilePath::fromUtf8(entry.job.settings.file).filename()));
    PhProcess process;
    // What a script of the show starts goes with it.
    process.setProcessGroup(true);
    // What it was given at its launch: the variables go along by themselves.
    std::vector<PhProcess::EnvVar> secrets;
    for (const auto &[name, value] : PhEngine::instance().config().secrets)
      if (const auto variable = PhEngineConfig::secretVariable(name);
          variable != name)
        secrets.emplace_back(variable, value);
    if (!process.start(renderer, argumentsFor(entry), secrets))
      return PhDiagnostic::error("Cannot render: " + renderer +
                                 " did not start.");

    std::optional<PhDiagnostic> result;
    std::string lastError;
    Clock::time_point until;
    bool ended = false;
    const auto read = [&](const std::string &line) {
      if (const auto progress = PhMovieRenderReport::readProgress(line)) {
        if (progress->frames > 0)
          activity.setPart(static_cast<double>(progress->frame) /
                           static_cast<double>(progress->frames));
        {
          std::lock_guard lock(mutex);
          PhMovieRenderJob &job = find(entry.job.id)->job;
          job.frame = progress->frame;
          job.frames = progress->frames;
        }
        announce(entry.job.id);
      } else if (auto said = PhMovieRenderReport::readResult(line))
        result = std::move(said);
      else if (std::string error = errorIn(line); !error.empty())
        lastError = std::move(error);
    };

    std::string line;
    while (true) {
      if (!stopped && (quit.stop_requested() || isToStop(entry.job.id))) {
        stopped = true;
        until = Clock::now() +
                (quit.stop_requested() ? kQuitsWithin : kStopsWithin);
        if (!process.interrupt())
          until = Clock::now();
      }
      if (stopped && !ended) {
        if (quit.stop_requested())
          until = std::min(until, Clock::now() + kQuitsWithin);
        if (Clock::now() >= until) {
          process.terminate();
          ended = true;
        }
      }
      // Asked before it is read: it may say its last and then end.
      const bool running = process.isRunning();
      bool said = false;
      while (process.readLineFor(line, said ? 0ms : 100ms)) {
        read(line);
        said = true;
      }
      if (!running && !said)
        break;
    }
    const int code = process.wait();
    if (result)
      return *result;
    if (stopped)
      return PhDiagnostic::warning(
          "Stopped rendering before there was a whole file.");
    return PhDiagnostic::error(
        lastError.empty()
            ? std::format("The render ended without saying why (exit code {}).",
                          code)
            : "Cannot render: " + lastError);
  }

  bool isToStop(uint64_t id) {
    std::lock_guard lock(mutex);
    return find(id)->stop;
  }
};

PhMovieRenderServer::PhMovieRenderServer() : _impl(std::make_unique<Impl>()) {}
PhMovieRenderServer::~PhMovieRenderServer() { finalize(); }

bool PhMovieRenderServer::initialize() { return true; }

void PhMovieRenderServer::finalize() {
  if (!_impl->worker.joinable())
    return;
  _impl->worker.request_stop();
  _impl->worker.join();
}

PhSignal<PhMovieRenderChangedEvent> &PhMovieRenderServer::changed() {
  return _impl->changed;
}

void PhMovieRenderServer::setProgram(std::string program) {
  std::lock_guard lock(_impl->mutex);
  _impl->program = std::move(program);
}

PhMovieRenderSettings
PhMovieRenderServer::settingsFor(const std::string &sceneAsset) const {
  auto &server = PhEngine::instance().getSubsystem<PhSceneServer>();
  PhMovieRenderSettings settings;
  settings.scenes = {sceneAsset};

  std::vector<std::string> ids{server.getSceneId(sceneAsset)};
  const auto infos = server.sceneInfos();
  const auto dependencies = server.sceneDependencies();
  for (size_t i = 0; i < ids.size(); ++i)
    for (const auto &dependency : dependencies)
      if (dependency.downstreamSceneId == ids[i] &&
          std::ranges::find(ids, dependency.upstreamSceneId) == ids.end()) {
        ids.push_back(dependency.upstreamSceneId);
        if (const auto info =
                std::ranges::find(infos, ids.back(), &PhSceneInfo::id);
            info != infos.end())
          settings.scenes.push_back(info->name);
      }

  double longest = 0.0;
  for (const auto &id : ids)
    if (const auto runtime = server.findRuntimeForSceneId(id))
      runtime->runTaskSync([&](PhScene &scene) {
        for (PhObject *object : scene.collectObjects()) {
          if (const auto *of3d = dynamic_cast<PhTimelineComponent3d *>(object))
            longest = std::max(longest, of3d->player().duration());
          else if (const auto *layer =
                       dynamic_cast<PhTimelineLayerComponent *>(object))
            longest = std::max(longest, layer->player().duration());
        }
      });
  settings.duration = longest > 0.0 ? longest : kDefaultDuration;

  const std::string name =
      PhFilePath::toUtf8(PhFilePath::fromUtf8(sceneAsset).stem());
  settings.file = PhFilePath::toUtf8(PhFilePath::projectRoot() / "renders" /
                                     PhFilePath::fromUtf8(name + ".mp4"));
  return settings;
}

std::vector<PhMovieRenderView>
PhMovieRenderServer::views(const std::string &sceneAsset) const {
  auto &server = PhEngine::instance().getSubsystem<PhSceneServer>();
  const std::string sceneId = server.getSceneId(sceneAsset);
  std::vector<PhMovieRenderView> found;
  const auto runtime = server.findRuntimeForSceneId(sceneId);
  if (!runtime)
    return found;
  std::string main;
  runtime->runTaskSync([&](PhScene &scene) {
    if (auto *composite = dynamic_cast<PhSceneComposite *>(&scene)) {
      for (PhLayer *node : composite->canvases())
        found.push_back({node->id(), node->name(),
                         static_cast<int>(std::lround(node->size().x())),
                         static_cast<int>(std::lround(node->size().y()))});
    } else if (auto *scene3d = dynamic_cast<PhScene3d *>(&scene)) {
      if (const auto *camera = scene3d->runtimeCamera())
        main = camera->id();
    }
  });
  if (!found.empty())
    return found;
  for (const auto &camera : PhCameraFeed::availableCameras()) {
    if (camera.sceneId != sceneId)
      continue;
    // "Scene / Camera"
    const size_t slash = camera.label.rfind(" / ");
    PhMovieRenderView view{camera.cameraId,
                           slash == std::string::npos
                               ? camera.label
                               : camera.label.substr(slash + 3),
                           camera.width, camera.height};
    // The one it is seen through comes first: what is rendered unless told.
    found.insert(camera.cameraId == main ? found.begin() : found.end(),
                 std::move(view));
  }
  return found;
}

uint64_t PhMovieRenderServer::render(const PhMovieRenderSettings &settings) {
  Entry entry;
  entry.job.settings = settings;
  if (const PhProject *project = PhEngine::instance().project())
    entry.project = project->root();
  if (entry.job.settings.scenes.empty())
    if (const auto *launch = PhSettingsServer::section<PhLaunchSettings>())
      entry.job.settings.scenes = launch->scenes;
  if (std::string &file = entry.job.settings.file; !file.empty()) {
    std::filesystem::path path = PhFilePath::resolve(file);
    if (path.is_relative())
      path = PhFilePath::projectRoot() / path;
    file = PhFilePath::toUtf8(path.lexically_normal());
  }

  std::lock_guard lock(_impl->mutex);
  const uint64_t id = _impl->entries.size() + 1;
  entry.job.id = id;
  if (std::string why = refusal(entry, _impl->program); !why.empty()) {
    entry.job.state = PhMovieRenderState::Failed;
    entry.job.result = PhDiagnostic::error(std::move(why));
  }
  _impl->entries.push_back(std::move(entry));
  if (!_impl->worker.joinable())
    _impl->worker = std::jthread(
        [impl = _impl.get()](std::stop_token quit) { impl->run(quit); });
  _impl->wake.notify_all();
  announce(id);
  return id;
}

void PhMovieRenderServer::stop(uint64_t jobId) {
  std::lock_guard lock(_impl->mutex);
  Entry *entry = _impl->find(jobId);
  if (!entry || entry->job.isOver())
    return;
  entry->stop = true;
  if (entry->job.state == PhMovieRenderState::Waiting) {
    entry->job.state = PhMovieRenderState::Stopped;
    entry->job.result = PhDiagnostic::info("Stopped before it began.");
    announce(jobId);
  }
}

std::vector<PhMovieRenderJob> PhMovieRenderServer::jobs() const {
  std::lock_guard lock(_impl->mutex);
  std::vector<PhMovieRenderJob> all;
  for (const Entry &entry : _impl->entries)
    all.push_back(entry.job);
  return all;
}

PhMovieRenderJob PhMovieRenderServer::findJob(uint64_t jobId) const {
  std::lock_guard lock(_impl->mutex);
  const Entry *entry = _impl->find(jobId);
  return entry ? entry->job : PhMovieRenderJob{};
}

bool PhMovieRenderServer::isRendering() const {
  std::lock_guard lock(_impl->mutex);
  return std::ranges::any_of(
      _impl->entries, [](const Entry &entry) { return !entry.job.isOver(); });
}

PH_REGISTRATION {
  PhType<PhMovieRenderSettings>("MovieRenderSettings")
      .module("Output")
      .constructor<>()
      .typeMeta(PhMeta::Description,
                "What to render into a movie, and how "
                "(MovieRenderServer.settingsFor makes one)")
      .property("scenes", &PhMovieRenderSettings::scenes)
      .meta(PhMeta::Description,
            "The scenes to run, by their asset paths: the one rendered and "
            "those whose pictures it shows. Empty: what the project opens at "
            "launch")
      .property("view", &PhMovieRenderSettings::view)
      .meta(PhMeta::Description,
            "The canvas (a composite) or camera (3D, 2D) to render, by name or "
            "id. Empty: the first canvas, or the first scene's camera")
      .property("file", &PhMovieRenderSettings::file)
      .meta(PhMeta::Description,
            "Its extension says what is written: .mp4, or .png or .exr for "
            "numbered pictures (shot.####.png) and a .wav. A relative one is "
            "in the project's folder")
      .property("width", &PhMovieRenderSettings::width)
      .meta(PhMeta::Description, "0: the view's own size")
      .property("height", &PhMovieRenderSettings::height)
      .meta(PhMeta::Description, "0: the view's own size")
      .property(
          "frameRate",
          [](const PhMovieRenderSettings &settings) {
            return settings.frameRate ? settings.frameRate->toFps() : 0.0;
          },
          [](PhMovieRenderSettings &settings, double fps) {
            settings.frameRate = fps > 0.0
                                     ? std::optional(phFrameRatioFromFps(fps))
                                     : std::nullopt;
          })
      .meta(PhMeta::Description,
            "0: the scene's. 23.976, 29.97 and 59.94 are the exact NTSC rates")
      .property("start", &PhMovieRenderSettings::start)
      .meta(PhMeta::Description,
            "Seconds into the show the movie begins at; what is before is "
            "played but not written")
      .property("duration", &PhMovieRenderSettings::duration)
      .meta(PhMeta::Description, "Seconds of the show to write")
      .property("bitrate", &PhMovieRenderSettings::bitrate)
      .meta(PhMeta::Description,
            "Bits a second of an .mp4's or .mov's picture; 0: what suits its "
            "size")
      .property("color", &PhMovieRenderSettings::color)
      .meta(PhMeta::Description,
            "What a movie carries. PQ and HLG in an .mp4 need an encoder for "
            "HEVC Main 10")
      .property("alpha", &PhMovieRenderSettings::alpha)
      .meta(PhMeta::Description,
            "Keep what shows nothing see-through (.mov, .png, .exr)")
      .property("passes", &PhMovieRenderSettings::passes)
      .meta(PhMeta::Description,
            "Depth, normals, motion and a mask of each thing of a 3D scene's "
            "camera as well, in the same file (.exr)");

  PhEnum<PhMovieRenderState>("MovieRenderState")
      .module("Output")
      .value("Waiting", PhMovieRenderState::Waiting)
      .value("Rendering", PhMovieRenderState::Rendering)
      .value("Done", PhMovieRenderState::Done)
      .value("Stopped", PhMovieRenderState::Stopped)
      .value("Failed", PhMovieRenderState::Failed);

  PhType<PhMovieRenderJob>("MovieRenderJob")
      .module("Output")
      .constructor<>()
      .typeMeta(PhMeta::Description, "A render asked for, and how far it is")
      .property("id", &PhMovieRenderJob::id)
      .meta(PhMeta::Description, "0: there is no such job")
      .property("settings", &PhMovieRenderJob::settings)
      .meta(PhMeta::Description, "What was asked for")
      .property("state", &PhMovieRenderJob::state)
      .meta(PhMeta::Description,
            "Waiting (for the one before it), Rendering, Done, Stopped (with "
            "the frames up to there) or Failed")
      .property("frame", &PhMovieRenderJob::frame)
      .meta(PhMeta::Description, "Frames written so far")
      .property("frames", &PhMovieRenderJob::frames)
      .meta(PhMeta::Description, "Of how many; 0 until the first is written")
      .property("result", &PhMovieRenderJob::result)
      .meta(PhMeta::Description,
            "Once it is over: where the file is, what is off about it, or why "
            "there is none");

  PhType<PhMovieRenderView>("MovieRenderView")
      .module("Output")
      .constructor<>()
      .typeMeta(PhMeta::Description,
                "A canvas or camera a scene can be rendered through")
      .property("id", &PhMovieRenderView::id)
      .meta(PhMeta::Description, "What MovieRenderSettings.view takes")
      .property("name", &PhMovieRenderView::name)
      .property("width", &PhMovieRenderView::width)
      .property("height", &PhMovieRenderView::height);

  PhType<PhMovieRenderChangedEvent>("MovieRenderChangedEvent")
      .module("Output")
      .constructor<>()
      .property("jobId", &PhMovieRenderChangedEvent::jobId)
      .meta(PhMeta::Description, "The job that got further, or is over");

  PhType<PhMovieRenderServer>("MovieRenderServer")
      .module("Output")
      .base<PhSubsystem>()
      .typeMeta(PhMeta::Description,
                "Renders the project's scenes into movies in the background, "
                "every frame of them however long that takes. It reads the "
                "project's files: save first, or what is not saved is not in "
                "the movie")
      .signal("changed", &PhMovieRenderServer::changed)
      .method("settingsFor", &PhMovieRenderServer::settingsFor)
      .params({"sceneAsset"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "What to render an open scene with: it and the scenes whose "
            "pictures it shows, for as long as its longest timeline (or 10 "
            "seconds), into the project's renders folder. Change it and hand "
            "it to render")
      .method("views", &PhMovieRenderServer::views)
      .params({"sceneAsset"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The canvases (a composite) or cameras (3D, 2D) of an open scene")
      .method("render", &PhMovieRenderServer::render)
      .params({"settings"})
      .meta(PhMeta::Description,
            "Render in the background, after those asked for before, and "
            "return the job's id: findJob says how it goes. A file already "
            "there is written over")
      .method("stop", &PhMovieRenderServer::stop)
      .params({"jobId"})
      .meta(PhMeta::Description,
            "End a render there: its file is closed with the frames it has")
      .method("jobs", &PhMovieRenderServer::jobs)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "Every render asked for since the program started")
      .method("findJob", &PhMovieRenderServer::findJob)
      .params({"jobId"})
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description, "How a render goes, or how it ended")
      .method("isRendering", &PhMovieRenderServer::isRendering)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description, "Whether any is under way or waiting");
}
