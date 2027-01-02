#include "output/PhMovieRenderModel.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhFrameRate.hpp>
#include <core/PhProviderServer.hpp>
#include <os/PhFilePath.hpp>
#include <output/PhNamedValue.hpp>
#include <output/PhVariations.hpp>
#include <render/PhOutputColor.hpp>
#include <render/PhShotRenderer.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>

#include <QDesktopServices>
#include <QFileInfo>
#include <QUrl>
#include <algorithm>
#include <cmath>
#include <filesystem>

namespace {
namespace fs = std::filesystem;

constexpr double kRates[] = {23.976, 24, 25, 29.97, 30, 50, 59.94, 60, 120};
// The first of these that can be written is offered first: one file, before one
// for each frame.
constexpr const char *kPreferred[] = {"mp4", "mov"};

PhMovieRenderServer &server() {
  return PhEditor::engine().getSubsystem<PhMovieRenderServer>();
}

QString nameOf(const std::string &asset) {
  return QFileInfo(QString::fromStdString(asset)).completeBaseName();
}

QString rateText(double fps) {
  return QString::number(std::round(fps * 1000.0) / 1000.0, 'g', 6);
}

std::vector<std::string> rendererNames() {
  std::vector<std::string> names;
  for (const auto &each : PhEditor::engine()
                              .getSubsystem<PhProviderServer>()
                              .all<PhShotRendererProvider>())
    names.push_back(each->name());
  return names;
}

// Whether the format is a file for each frame.
bool isNumbered(const PhMovieCodecInterface &codec) {
  const fs::path file("movie." + codec.extensions().front());
  return codec.firstFile(file, {}) != file;
}
} // namespace

PhMovieRenderModel::PhMovieRenderModel(QObject *parent) : QObject(parent) {
  _connection = server().changed().connect(
      [this](const PhMovieRenderChangedEvent &event) { readJob(event.jobId); });
}

PhMovieRenderModel::~PhMovieRenderModel() {
  if (auto *renders = PhEditor::engine().findSubsystem<PhMovieRenderServer>())
    renders->changed().disconnect(_connection);
}

void PhMovieRenderModel::prepare(const QString &sceneAsset) {
  if (const fs::path project = PhFilePath::projectRoot(); project != _project) {
    _project = project;
    _settings = {};
    _fileChosen = false;
  }
  _open.clear();
  for (const auto &info :
       PhEditor::engine().getSubsystem<PhSceneServer>().sceneInfos()) {
    if (!info.plays)
      continue;
    _open.push_back(
        {info.name, info.id, !server().views(info.name).empty(),
         info.type == PhScene::SceneType::SceneGraph ? 0.0 : info.targetFps,
         info.type == PhScene::SceneType::Scene3D});
  }
  std::ranges::sort(_open, {}, [](const Scene &scene) {
    return nameOf(scene.asset).toLower();
  });
  _extensions = PhCodecExtensions("MovieCodecInterface");
  _takes.clear();

  const auto shown = pictures();
  const auto wanted =
      std::ranges::find(shown, sceneAsset.toStdString(), &Scene::asset);
  _scene = shown.empty()           ? -1
           : wanted == shown.end() ? 0
                                   : static_cast<int>(wanted - shown.begin());
  readScene();
}

std::vector<const PhMovieRenderModel::Scene *>
PhMovieRenderModel::pictures() const {
  std::vector<const Scene *> found;
  for (const Scene &scene : _open)
    if (scene.hasPicture)
      found.push_back(&scene);
  return found;
}

void PhMovieRenderModel::readScene() {
  const auto shown = pictures();
  _views.clear();
  _view = 0;
  _rate = 0;
  if (_scene < 0) {
    _settings = {};
    settle();
    return;
  }
  std::string wanted = extension();
  for (const char *preferred : kPreferred)
    if (wanted.empty() && canWrite(preferred))
      wanted = preferred;
  const PhMovieRenderSettings before = std::move(_settings);
  _settings = server().settingsFor(shown[_scene]->asset);
  _settings.color = before.color;
  _settings.alpha = before.alpha;
  _settings.passes = before.passes;
  _settings.samples = before.samples;
  _settings.shutterAngle = before.shutterAngle;
  _settings.renderer = before.renderer;
  _settings.quality = before.quality;
  _settings.boxes = before.boxes;
  _settings.variations = before.variations;
  _views = server().views(shown[_scene]->asset);
  if (_fileChosen)
    _settings.file = before.file;
  else if (!_extensions.empty())
    fitFile(canWrite(wanted) ? wanted : _extensions.front());
  readVariations();
  setView(0);
}

QStringList PhMovieRenderModel::scenes() const {
  QStringList names;
  for (const Scene *scene : pictures())
    names << nameOf(scene->asset);
  return names;
}

QVariantList PhMovieRenderModel::others() const {
  QVariantList all;
  const auto shown = pictures();
  for (const Scene &scene : _open)
    if (_scene < 0 || scene.asset != shown[_scene]->asset)
      all.append(QVariantMap{
          {"name", nameOf(scene.asset)},
          {"asset", QString::fromStdString(scene.asset)},
          {"runs", std::ranges::find(_settings.scenes, scene.asset) !=
                       _settings.scenes.end()}});
  return all;
}

QStringList PhMovieRenderModel::views() const {
  QStringList names;
  for (const auto &view : _views)
    names << QString::fromStdString(view.name);
  return names;
}

QStringList PhMovieRenderModel::formats() const {
  QStringList names;
  for (const auto &extension : _extensions) {
    const QString kind = QString::fromStdString(extension).toUpper();
    const auto *codec = PhMovieCodecFor(extension);
    names << (codec && isNumbered(*codec) ? tr("%1 pictures and WAV").arg(kind)
                                          : kind);
  }
  return names;
}

bool PhMovieRenderModel::canWrite(const std::string &extension) const {
  return std::ranges::find(_extensions, extension) != _extensions.end();
}

QString PhMovieRenderModel::formatNote() const {
  return canWrite("mp4") ? QString()
                         : tr("For MP4, turn on the Streaming plugin in "
                              "Settings > Plugins.");
}

int PhMovieRenderModel::format() const {
  const auto found = std::ranges::find(_extensions, extension());
  return found == _extensions.end()
             ? -1
             : static_cast<int>(found - _extensions.begin());
}

QStringList PhMovieRenderModel::rates() const {
  const auto shown = pictures();
  QStringList names;
  names << (_scene < 0 || shown[_scene]->fps <= 0.0
                ? tr("The scene's")
                : tr("The scene's (%1)").arg(rateText(shown[_scene]->fps)));
  for (const double fps : kRates)
    names << rateText(fps);
  return names;
}

QStringList PhMovieRenderModel::colors() const {
  const Takes can = takes();
  if (can.light)
    return {tr("Linear light")};
  if (!can.hdr)
    return {tr("SDR")};
  return {tr("SDR"), tr("HDR (PQ)"), tr("HDR (HLG)")};
}

std::string PhMovieRenderModel::extension() const {
  std::string text =
      PhFilePath::toUtf8(PhFilePath::fromUtf8(_settings.file).extension());
  if (text.starts_with('.'))
    text.erase(0, 1);
  return QString::fromStdString(text).toLower().toStdString();
}

// The file under the format's extension. Pictures get a number each, and a
// folder for them where nobody chose the place.
void PhMovieRenderModel::fitFile(const std::string &extension) {
  const auto *codec = PhMovieCodecFor(extension);
  if (!codec)
    return;
  fs::path path = PhFilePath::fromUtf8(_settings.file);
  std::string stem = PhFilePath::toUtf8(path.stem());
  fs::path folder = path.parent_path();
  const bool wasNumbered = stem.find('#') != std::string::npos;
  while (stem.ends_with('#') || (wasNumbered && stem.ends_with('.')))
    stem.pop_back();
  if (!_fileChosen && wasNumbered)
    folder = folder.parent_path();
  if (isNumbered(*codec)) {
    if (!_fileChosen)
      folder /= PhFilePath::fromUtf8(stem);
    stem += ".####";
  }
  _settings.file =
      PhFilePath::toUtf8(folder / PhFilePath::fromUtf8(stem + "." + extension));
}

PhMovieRenderModel::Takes PhMovieRenderModel::takes() const {
  const std::string kind = extension();
  if (const auto known = _takes.find(kind); known != _takes.end())
    return known->second;
  Takes found;
  if (const auto *codec = PhMovieCodecFor(kind)) {
    const fs::path file("movie." + kind);
    std::string why;
    const auto accepts = [&](PhMovieFormat &format) {
      format.width = 1920;
      format.height = 1080;
      return codec->accept(file, format, why);
    };
    PhMovieFormat plain, alpha, hdr;
    alpha.alpha = true;
    hdr.color = phOutputColorSpace(PhOutputColor::Pq);
    found.light =
        accepts(plain) && plain.color.transfer == PhColorTransfer::Linear;
    found.alpha = accepts(alpha);
    found.hdr = accepts(hdr);
  }
  _takes.emplace(kind, found);
  return found;
}

PhMovieFormat PhMovieRenderModel::movieFormat() const {
  const auto shown = pictures();
  PhMovieFormat format;
  format.width = _settings.width;
  format.height = _settings.height;
  format.frameRate = _settings.frameRate.value_or(phFrameRatioFromFps(
      _scene < 0 || shown[_scene]->fps <= 0.0 ? 60.0 : shown[_scene]->fps));
  format.color = phOutputColorSpace(_settings.color);
  format.alpha = _settings.alpha;
  format.firstFrame = std::llround(_settings.start * format.frameRate.toFps());
  return format;
}

void PhMovieRenderModel::settle() {
  const Takes can = takes();
  if (!can.hdr)
    _settings.color = PhOutputColor::Sdr;
  if (!can.alpha)
    _settings.alpha = false;
  if (!takesPasses())
    _settings.passes = false;

  std::string why;
  PhMovieFormat format = movieFormat();
  const auto *codec = PhMovieCodecFor(extension());
  if (_scene < 0)
    _problem = tr("Open the scene to render: a 3D or 2D scene with a camera, "
                  "a composite with a canvas, or a Scene Flow.");
  else if (_extensions.empty() || !codec)
    _problem = tr("Nothing here writes such a file.");
  else if (_settings.duration <= 0.0)
    _problem = tr("Give it a duration.");
  else if (!codec->accept(PhFilePath::fromUtf8(_settings.file), format, why))
    _problem = tr("Cannot render: %1").arg(QString::fromStdString(why));
  else if (!_variationsProblem.empty())
    _problem =
        tr("Variations: %1").arg(QString::fromStdString(_variationsProblem));
  else
    _problem.clear();
  emit changed();
}

void PhMovieRenderModel::readVariations() {
  const PhVariations made =
      phVariations(_settings.variations, _variationsProblem);
  _movies = static_cast<int>(made.rows.size());
  if (made.rows.empty())
    return;
  // ⚠️ The render reads the project's files, and these are the scenes as they
  // are now: they are saved first, so it finds what is found here.
  auto &scenes = PhEditor::engine().getSubsystem<PhSceneServer>();
  for (const size_t row : {size_t{0}, made.rows.size() - 1})
    for (const PhNamedValue &value : made.valuesOf(row)) {
      // Among the assets, and then in each scene on its own thread.
      std::string why = PhNamedValues::whyNot({}, value);
      for (const std::string &asset : _settings.scenes) {
        const auto runtime =
            why.empty()
                ? nullptr
                : scenes.findRuntimeForSceneId(scenes.getSceneId(asset));
        if (runtime)
          runtime->runTaskSync([&](PhScene &scene) {
            why = PhNamedValues::whyNot({&scene}, value);
          });
      }
      if (!why.empty()) {
        _variationsProblem = why;
        return;
      }
    }
}

QString PhMovieRenderModel::variations() const {
  QStringList lines;
  for (const std::string &line : _settings.variations.values)
    lines << QString::fromStdString(line);
  return lines.join('\n');
}

QString PhMovieRenderModel::moviesFolder() const {
  return QString::fromStdString(PhFilePath::shorten(
      PhFilePath::toUtf8(PhVariationFiles(PhFilePath::fromUtf8(_settings.file))
                             .table()
                             .parent_path())));
}

void PhMovieRenderModel::setBoxes(bool boxes) {
  _settings.boxes = boxes;
  emit changed();
}

void PhMovieRenderModel::setVariations(const QString &lines) {
  _settings.variations.values.clear();
  if (!lines.trimmed().isEmpty())
    for (const QString &line : lines.split('\n'))
      _settings.variations.values.push_back(line.toStdString());
  readVariations();
  settle();
}

void PhMovieRenderModel::setVariationMix(int mix) {
  _settings.variations.mix = static_cast<PhVariationMix>(std::clamp(mix, 0, 2));
  readVariations();
  settle();
}

void PhMovieRenderModel::setVariationCount(int count) {
  _settings.variations.count =
      std::clamp(count, 1, static_cast<int>(PhVariationSettings::Most));
  readVariations();
  settle();
}

void PhMovieRenderModel::setVariationSeed(int seed) {
  _settings.variations.seed = std::max(0, seed);
  readVariations();
  settle();
}

void PhMovieRenderModel::setAtOnce(int count) {
  _settings.variations.atOnce =
      std::clamp(count, 1, PhVariationSettings::MostAtOnce);
  emit changed();
}

void PhMovieRenderModel::setScene(int index) {
  if (index == _scene || index < 0 ||
      index >= static_cast<int>(pictures().size()))
    return;
  _scene = index;
  readScene();
}

void PhMovieRenderModel::setRuns(const QString &asset, bool runs) {
  const std::string path = asset.toStdString();
  std::erase(_settings.scenes, path);
  if (runs)
    _settings.scenes.push_back(path);
  readVariations();
  settle();
}

void PhMovieRenderModel::setView(int index) {
  if (index >= 0 && index < static_cast<int>(_views.size())) {
    _view = index;
    _settings.view = _views[index].id;
    _settings.width = _views[index].width;
    _settings.height = _views[index].height;
  }
  settle();
}

void PhMovieRenderModel::setFormat(int index) {
  if (index >= 0 && index < static_cast<int>(_extensions.size()))
    fitFile(_extensions[index]);
  settle();
}

void PhMovieRenderModel::setFile(const QString &file) {
  if (file.isEmpty() || file == this->file())
    return;
  const std::string before = extension();
  const fs::path folder = PhFilePath::fromUtf8(_settings.file).parent_path();
  // A name alone keeps the folder, and one without an extension the format.
  _settings.file =
      PhFilePath::toUtf8(folder / PhFilePath::resolve(file.toStdString()));
  _fileChosen = true;
  if (!PhMovieCodecFor(extension()))
    _settings.file += "." + before;
  settle();
}

void PhMovieRenderModel::setStart(double seconds) {
  _settings.start = std::max(0.0, seconds);
  settle();
}

void PhMovieRenderModel::setDuration(double seconds) {
  _settings.duration = std::max(0.0, seconds);
  settle();
}

void PhMovieRenderModel::setWidth(int width) {
  _settings.width = std::max(1, width);
  settle();
}

void PhMovieRenderModel::setHeight(int height) {
  _settings.height = std::max(1, height);
  settle();
}

void PhMovieRenderModel::setRate(int index) {
  if (index < 0 || index > static_cast<int>(std::size(kRates)))
    return;
  _rate = index;
  _settings.frameRate =
      index == 0 ? std::nullopt
                 : std::optional(phFrameRatioFromFps(kRates[index - 1]));
  settle();
}

void PhMovieRenderModel::setColor(int color) {
  _settings.color = static_cast<PhOutputColor>(std::clamp(color, 0, 2));
  settle();
}

void PhMovieRenderModel::setAlpha(bool alpha) {
  _settings.alpha = alpha;
  settle();
}

bool PhMovieRenderModel::takesPasses() const {
  const auto *codec = PhMovieCodecFor(extension());
  return codec && _scene >= 0 &&
         codec->takesPasses(PhFilePath::fromUtf8(_settings.file));
}

bool PhMovieRenderModel::hasDepth() const {
  return _scene >= 0 && pictures()[_scene]->is3d;
}

void PhMovieRenderModel::setPasses(bool passes) {
  _settings.passes = passes;
  settle();
}

void PhMovieRenderModel::setSamples(int samples) {
  _settings.samples =
      std::clamp(samples, 1, PhMovieRenderSettings::MostSamples);
  settle();
}

void PhMovieRenderModel::setShutterAngle(double degrees) {
  _settings.shutterAngle = std::clamp(degrees, 0.0, 360.0);
  settle();
}

QStringList PhMovieRenderModel::renderers() const {
  QStringList names{tr("As in the viewport")};
  for (const auto &each : rendererNames())
    names << QString::fromStdString(each);
  return names;
}

// One whose plugin went away since is none.
int PhMovieRenderModel::renderer() const {
  const auto names = rendererNames();
  const auto at = std::ranges::find(names, _settings.renderer);
  return at == names.end() ? 0 : static_cast<int>(at - names.begin()) + 1;
}

void PhMovieRenderModel::setRenderer(int index) {
  const auto names = rendererNames();
  _settings.renderer = index > 0 && index <= static_cast<int>(names.size())
                           ? names[index - 1]
                           : std::string();
  settle();
}

void PhMovieRenderModel::setRays(int rays) {
  _settings.quality.rays = std::clamp(rays, 1, PhShotQuality::MostRays);
  settle();
}

void PhMovieRenderModel::setDenoise(bool denoise) {
  _settings.quality.denoise = denoise;
  settle();
}

QString PhMovieRenderModel::fileInTheWay() const {
  const auto *codec = PhMovieCodecFor(extension());
  if (!codec)
    return {};
  const fs::path asked = PhFilePath::fromUtf8(_settings.file);
  const fs::path file = codec->firstFile(
      _movies > 0 ? PhVariationFiles(asked).movie(0) : asked, movieFormat());
  std::error_code error;
  return fs::exists(file, error)
             ? QString::fromStdString(PhFilePath::toUtf8(file))
             : QString();
}

void PhMovieRenderModel::begin() {
  const uint64_t id = server().render(_settings);
  _job = server().findJob(id);
  emit jobChanged();
}

void PhMovieRenderModel::stop() { server().stop(_job.id); }

void PhMovieRenderModel::dismiss() {
  if (_job.id == 0 || !_job.isOver())
    return;
  _job = {};
  emit jobChanged();
}

void PhMovieRenderModel::showFile() const {
  const fs::path file = PhFilePath::fromUtf8(_job.settings.file);
  const fs::path folder =
      (_job.settings.variations.values.empty() ? file
                                               : PhVariationFiles(file).table())
          .parent_path();
  QDesktopServices::openUrl(
      QUrl::fromLocalFile(QString::fromStdString(PhFilePath::toUtf8(folder))));
}

void PhMovieRenderModel::readJob(uint64_t jobId) {
  if (_job.id == 0 || jobId != _job.id)
    return;
  const bool wasOver = _job.isOver();
  _job = server().findJob(jobId);
  emit jobChanged();
  if (!wasOver && _job.isOver())
    emit finished();
}

QVariantMap PhMovieRenderModel::job() const {
  return {
      {"active", _job.id != 0},
      {"over", _job.isOver()},
      {"waiting", _job.state == PhMovieRenderState::Waiting},
      {"frame", static_cast<qlonglong>(_job.frame)},
      {"frames", static_cast<qlonglong>(_job.frames)},
      {"movie", _job.movie},
      {"movies", _job.movies},
      {"part", _job.frames > 0 ? static_cast<double>(_job.frame) /
                                     static_cast<double>(_job.frames)
                               : -1.0},
      {"failed", _job.state == PhMovieRenderState::Failed},
      {"warning", _job.result.severity == PhSeverity::Warning},
      {"message", QString::fromStdString(_job.result.message)},
      {"file",
       QFileInfo(QString::fromStdString(_job.settings.file)).fileName()},
  };
}
