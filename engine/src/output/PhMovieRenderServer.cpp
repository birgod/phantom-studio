#include "output/PhMovieRenderServer.hpp"

#include "PhEngine.hpp"
#include "animation/PhTimelinePlayer.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhActivity.hpp"
#include "core/PhFrameRate.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhLog.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhProcess.hpp"
#include "output/PhContactSheet.hpp"
#include "output/PhMovieRenderReport.hpp"
#include "output/PhVariations.hpp"
#include "plugin/PhExportedApp.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/PhCameraFeed.hpp"
#include "scene/PhLaunchSettings.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhSceneDirector.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/graph/PhSceneFlow.hpp"
#include "settings/PhSettingsServer.hpp"
#include "PhProject.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <mutex>
#include <optional>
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

std::vector<std::string> argumentsFor(const std::string &project,
                                      const PhMovieRenderSettings &settings) {
  std::vector<std::string> args{
      project,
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
  if (!settings.renderer.empty()) {
    add("--renderer", settings.renderer);
    add("--rays", std::to_string(settings.quality.rays));
    if (!settings.quality.denoise)
      args.emplace_back("--no-denoise");
  }
  for (const auto &value : settings.values)
    add("--set", value);
  if (settings.boxes)
    args.emplace_back("--boxes");
  if (!settings.still.empty())
    add("--still", settings.still);
  return args;
}

// A field of a table, in quotes where it would be taken for several.
std::string fieldOf(const std::string &text) {
  if (text.find_first_of(",\"\r\n") == std::string::npos)
    return text;
  std::string field = "\"";
  for (const char c : text)
    field += c == '"' ? std::string("\"\"") : std::string(1, c);
  return field + "\"";
}

// The picture in a file that is then gone, small: there may be a thousand.
std::shared_ptr<PhImage> takeStill(const std::filesystem::path &file) {
  constexpr int kWide = 800;
  auto image = std::make_shared<PhImage>();
  const bool isRead = PhReadImage(PhFilePath::toUtf8(file), *image);
  std::error_code error;
  std::filesystem::remove(file, error);
  while (isRead && image && image->width() >= kWide && image->height() > 1)
    image = PhImageOps::resize(*image, image->width() / 2, image->height() / 2);
  return isRead ? image : nullptr;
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
  std::string why;
  [[maybe_unused]] const auto variations =
      phVariations(settings.variations, why);
  if (!why.empty())
    return "Cannot render: " + why + ".";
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
      std::string why;
      const PhVariations variations =
          phVariations(entry.job.settings.variations, why);
      PhDiagnostic result =
          variations.rows.empty()
              ? renderAlone(entry, renderer, quit, stopped)
              : renderAll(entry, variations, renderer, quit, stopped);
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

  using Progress = std::function<void(const PhMovieRenderProgress &)>;

  PhDiagnostic renderAlone(const Entry &entry, const std::string &renderer,
                           const std::stop_token &quit, bool &stopped) {
    PhActivity activity("Rendering " + nameOf(entry));
    return render(entry, entry.job.settings, renderer, quit, stopped,
                  [&](const PhMovieRenderProgress &progress) {
                    if (progress.frames > 0)
                      activity.setPart(static_cast<double>(progress.frame) /
                                       static_cast<double>(progress.frames));
                    {
                      std::lock_guard lock(mutex);
                      PhMovieRenderJob &job = find(entry.job.id)->job;
                      job.frame = progress.frame;
                      job.frames = progress.frames;
                    }
                    announce(entry.job.id);
                  });
  }

  PhDiagnostic renderAll(const Entry &entry, const PhVariations &variations,
                         const std::string &renderer,
                         const std::stop_token &quit, bool &stopped) {
    const PhMovieRenderSettings &asked = entry.job.settings;
    const PhVariationFiles files(PhFilePath::fromUtf8(asked.file));
    const size_t count = variations.rows.size();
    PhActivity activity(
        std::format("Rendering {} {} times", nameOf(entry), count));
    std::error_code error;
    std::filesystem::create_directories(files.table().parent_path(), error);

    struct Movie {
      int64_t frame = 0;
      bool isOver = false;
      bool isStopped = false;
      PhDiagnostic result;
      std::shared_ptr<PhImage> still;
    };
    std::vector<Movie> movies(count);
    int64_t frames = 0; // of one
    size_t next = 0;
    bool isOneDone = false;
    bool isHopeless = false;
    // Under the mutex.
    const auto tally = [&] {
      PhMovieRenderJob &job = find(entry.job.id)->job;
      job.frame = 0;
      job.movie = 0;
      for (const Movie &movie : movies) {
        job.frame += movie.isOver ? frames : movie.frame;
        job.movie += movie.isOver ? 1 : 0;
      }
      job.movies = static_cast<int>(count);
      job.frames = frames * static_cast<int64_t>(count);
      if (job.frames > 0)
        activity.setPart(static_cast<double>(job.frame) /
                         static_cast<double>(job.frames));
    };
    const auto work = [&] {
      while (true) {
        size_t at = 0;
        {
          std::lock_guard lock(mutex);
          if (next >= count || isHopeless || quit.stop_requested() ||
              find(entry.job.id)->stop)
            return;
          at = next++;
        }
        PhMovieRenderSettings settings = asked;
        settings.variations = {};
        settings.file = PhFilePath::toUtf8(files.movie(at));
        settings.still = PhFilePath::toUtf8(files.still(at));
        for (const PhNamedValue &value : variations.valuesOf(at))
          settings.values.push_back(value.name + " = " + value.value);
        bool isStopped = false;
        PhDiagnostic result =
            render(entry, settings, renderer, quit, isStopped,
                   [&](const PhMovieRenderProgress &progress) {
                     {
                       std::lock_guard lock(mutex);
                       movies[at].frame = progress.frame;
                       frames = progress.frames;
                       tally();
                     }
                     announce(entry.job.id);
                   });
        auto still = takeStill(files.still(at));
        const bool isFailed = result.severity == PhSeverity::Error;
        if (isFailed)
          PH_LOG_ERROR("{}: {}", settings.file, result.message);
        {
          std::lock_guard lock(mutex);
          Movie &movie = movies[at];
          movie.isOver = true;
          movie.isStopped = isStopped;
          movie.result = std::move(result);
          movie.still = isFailed ? nullptr : std::move(still);
          isOneDone = isOneDone || !isFailed;
          isHopeless = isFailed && !isOneDone;
          tally();
        }
        announce(entry.job.id);
      }
    };
    {
      std::vector<std::jthread> others;
      const int atOnce = std::clamp(asked.variations.atOnce, 1,
                                    PhVariationSettings::MostAtOnce);
      for (int i = 1; i < atOnce && static_cast<size_t>(i) < count; ++i)
        others.emplace_back(work);
      work();
    }

    // What there is now, also of one that was stopped.
    std::string table = "movie";
    for (const auto &name : variations.names)
      table += "," + fieldOf(name);
    table += ",result\n";
    std::vector<PhContactPicture> pictures;
    size_t whole = 0;
    size_t off = 0;
    std::string firstOff;
    std::string firstError;
    for (size_t i = 0; i < count; ++i) {
      const Movie &movie = movies[i];
      stopped = stopped || movie.isStopped || !movie.isOver;
      const bool isFailed =
          movie.isOver && movie.result.severity == PhSeverity::Error;
      const bool isWhole = movie.isOver && !isFailed && !movie.isStopped;
      whole += isWhole ? 1 : 0;
      if (isFailed && firstError.empty())
        firstError = movie.result.message;
      if (isWhole && movie.result.severity == PhSeverity::Warning) {
        ++off;
        if (firstOff.empty())
          firstOff = movie.result.message;
      }
      table += fieldOf(PhFilePath::toUtf8(files.movie(i).filename()));
      PhContactPicture picture{movie.still, std::to_string(i + 1), {}};
      for (const PhNamedValue &value : variations.valuesOf(i)) {
        table += "," + fieldOf(value.value);
        picture.lines.push_back(value.name + " = " + value.value);
      }
      table += "," +
               fieldOf(!movie.isOver ? "not rendered"
                       : isWhole && movie.result.severity != PhSeverity::Warning
                           ? "ok"
                           : movie.result.message) +
               "\n";
      pictures.push_back(std::move(picture));
    }
    stopped = stopped && !isHopeless;
    if (!isOneDone)
      return PhDiagnostic::error(
          firstError.empty()
              ? "Stopped rendering before there was a whole file."
              : firstError);
    std::ofstream out(files.table(), std::ios::binary | std::ios::trunc);
    out << table;
    out.close();
    const auto sheet = phContactSheet(pictures, variations.across);
    const bool isWritten =
        !out.fail() && sheet &&
        PhWriteImage(PhFilePath::toUtf8(files.overview()), *sheet);

    std::string text = std::format(
        "Rendered {} of {} movies to {}", whole, count,
        PhFilePath::shorten(PhFilePath::toUtf8(files.table().parent_path())));
    text += isWritten
                ? std::format(", with {} and {}.",
                              PhFilePath::toUtf8(files.overview().filename()),
                              PhFilePath::toUtf8(files.table().filename()))
                : ", but not the overview and the table of them.";
    if (!firstError.empty())
      text += " The first that failed: " + firstError;
    if (off > 0)
      text += std::format(" {} of them not as they should be; the first: {}",
                          off, firstOff);
    return whole == count && off == 0 && isWritten
               ? PhDiagnostic::ok(std::move(text))
               : PhDiagnostic::warning(std::move(text));
  }

  static std::string nameOf(const Entry &entry) {
    return PhFilePath::toUtf8(
        PhFilePath::fromUtf8(entry.job.settings.file).filename());
  }

  // One program, until it is over.
  PhDiagnostic render(const Entry &entry, const PhMovieRenderSettings &settings,
                      const std::string &renderer, const std::stop_token &quit,
                      bool &stopped, const Progress &told) {
    PhProcess process;
    // What a script of the show starts goes with it.
    process.setProcessGroup(true);
    // What it was given at its launch: the variables go along by themselves.
    std::vector<PhProcess::EnvVar> secrets;
    for (const auto &[name, value] : PhEngine::instance().config().secrets)
      if (const auto variable = PhEngineConfig::secretVariable(name);
          variable != name)
        secrets.emplace_back(variable, value);
    if (!process.start(renderer, argumentsFor(entry.project, settings),
                       secrets))
      return PhDiagnostic::error("Cannot render: " + renderer +
                                 " did not start.");

    std::optional<PhDiagnostic> result;
    std::string lastError;
    Clock::time_point until;
    bool ended = false;
    const auto read = [&](const std::string &line) {
      if (const auto progress = PhMovieRenderReport::readProgress(line))
        told(*progress);
      else if (auto said = PhMovieRenderReport::readResult(line))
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
        longest = std::max(longest, PhTimelinePlayer::longestIn(scene));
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
  // Of a Scene Flow what it has on: as large as the first canvas of its scenes
  // that is open, those that are always on before the others.
  std::optional<PhSceneFlowPlan> plan;
  runtime->runTaskSync([&](PhScene &scene) {
    if (auto *flow = dynamic_cast<PhSceneFlow *>(&scene))
      plan = flow->read();
  });
  if (plan) {
    const auto &director = PhEngine::instance().getSubsystem<PhSceneDirector>();
    std::vector<std::string> theirs = plan->alwaysOn;
    for (const PhSceneFlowState &state : plan->states)
      theirs.insert(theirs.end(), state.scenes.begin(), state.scenes.end());
    PhMovieRenderView program{{}, "Program", 1920, 1080};
    for (const std::string &id : theirs)
      if (const auto asset = director.findSceneAsset(id);
          asset && !asset->isFlow &&
          server.findSceneTypeForId(asset->sceneId) ==
              PhScene::SceneType::SceneComposite)
        if (const auto canvases = views(asset->path); !canvases.empty()) {
          program.width = canvases.front().width;
          program.height = canvases.front().height;
          break;
        }
    return {program};
  }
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
  if (std::string &still = entry.job.settings.still; !still.empty()) {
    std::filesystem::path path = PhFilePath::resolve(still);
    if (path.is_relative())
      path = PhFilePath::projectRoot() / path;
    still = PhFilePath::toUtf8(path.lexically_normal());
  }
  const PhVariationSettings &variations = entry.job.settings.variations;
  std::string why;
  entry.job.movies =
      std::max(1, static_cast<int>(phVariations(variations, why).rows.size()));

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
            "A mask of each thing or layer as well, and of a 3D scene's camera "
            "depth, normals and motion, in the same file (.exr)")
      .property("boxes", &PhMovieRenderSettings::boxes)
      .meta(PhMeta::Description,
            "Beside it <name>_boxes.json: where each thing is in each picture, "
            "by the names of nodes and layers, in the form of the COCO data "
            "set")
      .property("still", &PhMovieRenderSettings::still)
      .meta(PhMeta::Description,
            "A .png to write of the frame in the middle; empty: none")
      .property("samples", &PhMovieRenderSettings::samples)
      .meta(PhMeta::Description,
            "How many pictures each frame is the mean of, up to 256: smooth "
            "edges, and what moves blurred, for as many times as long")
      .property("shutterAngle", &PhMovieRenderSettings::shutterAngle)
      .meta(PhMeta::Unit, "degrees")
      .meta(PhMeta::Description, "Over how much of a frame they are, of 360")
      .property("renderer", &PhMovieRenderSettings::renderer)
      .meta(PhMeta::Description,
            "What draws the pictures of 3D cameras in place of the engine, by "
            "the name a plugin gives it (Cycles); empty: the engine")
      .property(
          "rays",
          [](const PhMovieRenderSettings &settings) {
            return settings.quality.rays;
          },
          [](PhMovieRenderSettings &settings, int rays) {
            settings.quality.rays =
                std::clamp(rays, 1, PhShotQuality::MostRays);
          })
      .meta(PhMeta::Description, "Of that one, for each pixel")
      .property(
          "denoise",
          [](const PhMovieRenderSettings &settings) {
            return settings.quality.denoise;
          },
          [](PhMovieRenderSettings &settings, bool denoise) {
            settings.quality.denoise = denoise;
          })
      .meta(PhMeta::Description, "Whether it smooths away what noise is left")
      .property("values", &PhMovieRenderSettings::values)
      .meta(PhMeta::Description,
            "What is other than in the project's files, a line each: "
            "'Lamp.intensity = 3', with names as in variations. Nothing is "
            "saved")
      .property("variations", &PhMovieRenderSettings::variations)
      .meta(PhMeta::Description,
            "The same over and over with other values: a movie for each in a "
            "folder of the file's name, with a table (.csv) and a picture of "
            "all. Empty: one movie");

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
      .property("movie", &PhMovieRenderJob::movie)
      .meta(PhMeta::Description, "Of variations the movies that are over")
      .property("movies", &PhMovieRenderJob::movies)
      .meta(PhMeta::Description, "Of how many; 1 without variations")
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
