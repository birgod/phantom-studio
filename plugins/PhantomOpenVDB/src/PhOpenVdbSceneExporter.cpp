#include "PhOpenVdbSceneExporter.hpp"

#include <core/PhLog.hpp>
#include <core/PhSideBySide.hpp>
#include <core/PhString.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/components/PhVolumeFieldComponent3d.hpp>
#include <scene/3d/components/PhVolumeRendererComponent3d.hpp>
#include <scene/3d/components/physics/PhSimulationCacheComponent3d.hpp>
#include <serialization/PhFrameCache.hpp>
#include "PhOpenVdbSmoke.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <system_error>
#include <utility>

namespace fs = std::filesystem;

namespace {

// Frames written at once, each of which is held meanwhile.
constexpr size_t kAtOnce = 8;
// A step of a scene, in seconds, or a little more.
constexpr double kStep = 0.02;

// What of a recording is written.
struct Film {
  std::unique_ptr<PhFrameCacheReader> reader;
  size_t track = 0;
  PhMatrix4f world;
  fs::path target; // as if it was one file
};

void gather(const PhNode3d &node,
            std::vector<const PhVolumeFieldComponent3d *> &fields,
            int &others) {
  if (!node.isActiveInHierarchy())
    return;
  for (const auto *each : node.getComponents<PhVolumeFieldComponent3d>())
    if (each->isEnabled())
      fields.push_back(each);
  for (const auto *each : node.getComponents<PhVolumeRendererComponent3d>())
    others += each->isEnabled() ? 1 : 0;
  for (const PhNode3d *child : node.children())
    gather(*child, fields, others);
}

// A node's, without what a file's may not have.
std::string plainName(const std::string &name) {
  std::string plain = name;
  for (char &each : plain)
    if (static_cast<unsigned char>(each) < 0x20 ||
        std::string_view("/\\:*?\"<>|").find(each) != std::string_view::npos)
      each = '_';
  return plain.empty() ? "Smoke" : plain;
}

// smoke.0001.vdb of smoke.vdb; and of smoke.0007.vdb, which is one of them.
std::string stemOf(const fs::path &target) {
  const std::string stem = PhFilePath::toUtf8(target.stem());
  const size_t dot = stem.find_last_of('.');
  const bool isNumbered =
      dot != std::string::npos && dot > 0 && dot + 1 < stem.size() &&
      stem.find_first_not_of("0123456789", dot + 1) == std::string::npos;
  return isNumbered ? stem.substr(0, dot) : stem;
}
fs::path numbered(const fs::path &target, size_t number) {
  return target.parent_path() / PhFilePath::fromUtf8(std::format(
                                    "{}.{:04}.vdb", stemOf(target), number));
}

// Whether any file there has a number after this name. What is left of a longer
// one would be taken for its end.
bool isAnyThere(const fs::path &target) {
  const std::string stem = stemOf(target);
  std::error_code error;
  for (const auto &entry : fs::directory_iterator(target.parent_path(), error))
    if (PhString::toLower(PhFilePath::toUtf8(entry.path().extension())) ==
            ".vdb" &&
        entry.path().stem() != PhFilePath::fromUtf8(stem) &&
        stemOf(entry.path()) == stem)
      return true;
  return false;
}

std::string text(const fs::path &path) { return PhFilePath::toUtf8(path); }

std::string notWritten(const fs::path &path, const std::string &why) {
  return "'" + text(path) + "' could not be written: " + why;
}

// Frames as far apart as they mostly are: what was recorded in real time may
// lack some.
double rateOf(const PhFrameCacheReader &reader) {
  std::vector<double> apart;
  for (size_t i = 1; i < reader.frameCount(); ++i)
    apart.push_back(reader.secondsOf(i) - reader.secondsOf(i - 1));
  if (apart.empty())
    return 0.0;
  const auto middle = apart.begin() + std::ptrdiff_t(apart.size() / 2);
  std::ranges::nth_element(apart, middle);
  // Recorded at 24 of 60 steps a second, they are 2 and 3 of those apart.
  const double even = reader.duration() / double(apart.size());
  const double usual = std::abs(even - *middle) < 0.5 * even ? even : *middle;
  if (!(usual > 0.0))
    return 0.0;
  // Each is as late as the step it fell in, the last too.
  const double rate = 1.0 / usual, whole = std::round(rate);
  const double lasts = double(apart.size());
  return whole > 0.0 && std::abs(lasts / whole - lasts / rate) < kStep ? whole
                                                                       : rate;
}
size_t countOf(const PhFrameCacheReader &reader) {
  return static_cast<size_t>(std::llround(reader.duration() * rateOf(reader))) +
         1;
}
// The one that was there at the time of the `index`th file.
size_t frameOf(const PhFrameCacheReader &reader, size_t index) {
  const double rate = rateOf(reader);
  return rate > 0.0 ? reader.frameAt((double(index) + 0.5) / rate) : 0;
}

PhSceneExport3d writeFilms(const std::vector<Film> &films,
                           const PhSceneExport3d::Progress &progress) {
  PhSceneExport3d result;
  size_t all = 0, done = 0;
  for (const Film &film : films)
    all += countOf(*film.reader);
  std::vector<fs::path> written;
  const auto giveUp = [&](std::string why) {
    std::error_code ignored;
    for (const fs::path &each : written)
      fs::remove(each, ignored);
    result.error = std::move(why);
    return result;
  };
  for (const Film &film : films) {
    const size_t count = countOf(*film.reader);
    for (size_t from = 0; from < count; from += kAtOnce) {
      if (progress && !progress(float(done) / float(all)))
        return giveUp("it was given up");
      const size_t some = std::min(kAtOnce, count - from);
      std::vector<PhFrameCacheReader::Frame> frames;
      std::vector<fs::path> paths;
      for (size_t i = 0; i < some; ++i) {
        frames.push_back(
            film.reader->frame(frameOf(*film.reader, from + i), true));
        if (!frames.back())
          return giveUp("the recording cannot be read: " +
                        film.reader->error());
        paths.push_back(numbered(film.target, from + i + 1));
      }
      std::vector<std::string> errors(some);
      phSideBySide(some, [&](size_t i) {
        const auto packed = frames[i].of(film.track);
        const auto smoke = PhSmokeRecord::cellsOf(packed);
        if (!smoke && !packed.empty())
          errors[i] = "the recording is damaged";
        else
          phWriteSmokeVdb(text(paths[i]), smoke ? &*smoke : nullptr, film.world,
                          errors[i]);
      });
      for (size_t i = 0; i < some; ++i)
        if (errors[i].empty())
          written.push_back(paths[i]);
      for (size_t i = 0; i < some; ++i)
        if (!errors[i].empty())
          return giveUp(notWritten(paths[i], errors[i]));
      done += some;
    }
  }
  if (progress)
    progress(1.0f);
  result.done = true;
  return result;
}

} // namespace

const std::vector<std::string> &PhOpenVdbSceneExporter::extensions() const {
  static const std::vector<std::string> extensions{"vdb"};
  return extensions;
}

PhSceneExport3d PhOpenVdbSceneExporter::write(const PhNode3d &root,
                                              const std::string &path) {
  PhSceneExport3d result;
  const auto fail = [&](std::string why) {
    result.error = std::move(why);
    PH_LOG_ERROR("PhOpenVdbSceneExporter: {}", result.error);
    return result;
  };
  const fs::path target = PhFilePath::resolve(path);
  if (PhString::toLower(PhFilePath::toUtf8(target.extension())) != ".vdb")
    return fail("smoke is written to a .vdb file");

  std::vector<const PhVolumeFieldComponent3d *> fields;
  int others = 0;
  gather(root, fields, others);
  if (fields.empty())
    return fail("there is no Volume Field in it, whose smoke a .vdb could "
                "have");

  // Each is of one moment, or a recording.
  struct Moment {
    PhSmokeRecord smoke;
    PhMatrix4f world;
    fs::path target;
  };
  std::vector<Moment> moments;
  std::vector<Film> films;
  std::set<std::string> taken;
  int empty = 0;
  for (const auto *field : fields) {
    fs::path own = target;
    if (fields.size() > 1) {
      // A file for each: two grids of a name in one are told apart by few.
      const std::string stem = stemOf(target) + "-";
      const std::string name = plainName(field->node()->name());
      std::string unique = name;
      for (int i = 2; !taken.insert(PhString::toLower(unique)).second; ++i)
        unique = name + std::to_string(i);
      own = target.parent_path() / PhFilePath::fromUtf8(stem + unique + ".vdb");
    }
    if (const auto *player = PhSimulationCacheComponent3d::playerOf(*field)) {
      Film film;
      film.reader = PhFrameCacheReader::open(player->file());
      const auto track =
          film.reader ? player->trackOf(*film.reader, *field) : std::nullopt;
      if (track && film.reader->frameCount() > 0) {
        film.track = *track;
        film.world = field->boxMatrix();
        film.target = own;
        films.push_back(std::move(film));
        continue;
      }
    }
    if (auto smoke = PhSmokeRecord::take(field->solver(), field->position()))
      moments.push_back({std::move(*smoke), field->boxMatrix(), own});
    else
      ++empty;
  }
  if (moments.empty() && films.empty())
    return fail("there is no smoke yet. Play the scene and export while there "
                "is, or record it with a Simulation Cache and choose Play Back "
                "there");

  // Asked about was the file of that name alone.
  for (const Film &film : films)
    if (isAnyThere(film.target))
      return fail("there are numbered files of that name already, like '" +
                  text(numbered(film.target, 1).filename()) +
                  "'. Choose another name, or remove them");
  std::error_code error;
  for (const Moment &moment : moments)
    if (moment.target != target && fs::exists(moment.target, error))
      return fail("'" + text(moment.target) +
                  "' is there already. Choose another name, or remove it");
  fs::create_directories(target.parent_path(), error);

  for (const Moment &moment : moments) {
    const auto cells = moment.smoke.cells();
    std::string why;
    if (!phWriteSmokeVdb(text(moment.target), &cells, moment.world, why))
      return fail(notWritten(moment.target, why));
  }
  if (others > 0)
    result.leftOut.push_back(
        std::to_string(others) +
        (others == 1 ? " Volume, which is" : " Volumes, which are") +
        " in files already");
  if (empty > 0)
    result.leftOut.push_back(std::to_string(empty) +
                             (empty == 1 ? " Volume Field" : " Volume Fields") +
                             " without smoke at the moment");
  result.done = true;
  if (films.empty())
    return result;

  const PhFrameCacheReader &first = *films.front().reader;
  const size_t count = countOf(first);
  const std::string note = std::format(
      "{} to {}: {:.4g} frames a second, which a .vdb does not say itself.",
      text(numbered(films.front().target, 1).filename()),
      text(numbered(films.front().target, count).filename()), rateOf(first));
  result.rest =
      [films = std::make_shared<const std::vector<Film>>(std::move(films)),
       leftOut = result.leftOut,
       note](const PhSceneExport3d::Progress &progress) {
        PhSceneExport3d rest = writeFilms(*films, progress);
        rest.leftOut = leftOut;
        rest.note = note;
        return rest;
      };
  return result;
}

PH_REGISTRATION {
  PhType<PhOpenVdbSceneExporter>("OpenVdbSceneExporter")
      .module("OpenVDB")
      .constructor<>()
      .base<PhSceneExporter3dInterface>()
      .typeMeta(PhMeta::Description, "Smoke to OpenVDB files");
}
