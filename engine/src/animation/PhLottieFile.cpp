#include "animation/PhLottieFile.hpp"

#include "core/PhBase64.hpp"
#include "core/PhLog.hpp"
#include "os/PhZipFile.hpp"
#include "serialization/PhArchive.hpp"

#include <algorithm>
#include <utility>

namespace {

using Files = PhLottie::Packed;

// Unpacked, and all together: far more than anyone sends over a network, which
// is what such files are for.
constexpr size_t kMostUnpacked = 128 << 20;
constexpr size_t kMostManifest = 4 << 20;
// Written into the animations, once for each time one of them names it.
constexpr size_t kMostFonts = 32 << 20;
constexpr size_t kMostAnimations = 256;
constexpr std::string_view kManifest = "manifest.json";

bool isZip(std::string_view bytes) { return bytes.starts_with("PK\x03\x04"); }

// Version 2 has short names for its folders.
bool isIn(std::string_view path, std::string_view shortName,
          std::string_view longName) {
  return path.starts_with(shortName) || path.starts_with(longName);
}
bool isAnimation(std::string_view path) {
  return isIn(path, "a/", "animations/") && path.ends_with(".json");
}
bool isPicture(std::string_view path) { return isIn(path, "i/", "images/"); }
bool isFont(std::string_view path) { return isIn(path, "f/", "fonts/"); }

PhArchive manifestOf(std::string_view archive) {
  const auto files = phUnzip(
      archive, [](std::string_view name) { return name == kManifest; },
      kMostManifest);
  return files && !files->empty() ? PhArchive::fromJson(files->begin()->second)
                                  : PhArchive();
}

// The fonts it names, in it: whoever reads it then needs no archive. No more
// than `most` bytes of them, which it takes off that.
void bringFonts(std::string &json, const Files &fonts, size_t &most) {
  if (fonts.empty() || json.find("\"fPath\"") == std::string::npos)
    return;
  PhArchive file = PhArchive::fromJson(json);
  if (!file.isObject() || !file["fonts"].isObject() ||
      !file["fonts"]["list"].isArray())
    return;
  bool isAnother = false;
  for (PhArchive &font : file["fonts"]["list"].elements()) {
    if (!font.isObject())
      continue;
    const auto *bytes = PhLottie::find(fonts, font.value("fPath", ""));
    if (!bytes)
      continue;
    if (bytes->size() > most) {
      PH_LOG_WARN("Lottie: the font \"{}\" is left out, there is too much of "
                  "them",
                  font.value("fPath", ""));
      continue;
    }
    most -= bytes->size();
    font["fPath"] =
        PhArchive((bytes->starts_with("OTTO") ? "data:font/otf;base64,"
                                              : "data:font/ttf;base64,") +
                  phBase64Encode(*bytes));
    font["origin"] = PhArchive(3);
    isAnother = true;
  }
  if (isAnother)
    json = file.toJson();
}

} // namespace

PhLottieFile PhLottieFile::read(std::string bytes, const std::string &path) {
  PhLottieFile file;
  if (!isZip(bytes)) {
    const auto slash = path.find_last_of("/\\");
    file.folder = slash == std::string::npos ? "." : path.substr(0, slash);
    file.animations.push_back({{}, std::move(bytes), {}});
    return file;
  }
  const PhArchive manifest = manifestOf(bytes);
  if (!manifest["animations"].isArray())
    return file;
  auto files = phUnzip(
      bytes,
      [](std::string_view name) {
        return isAnimation(name) || isPicture(name) || isFont(name);
      },
      kMostUnpacked);
  if (!files)
    return file;

  Files fonts, pictures;
  for (auto at = files->begin(); at != files->end();) {
    const auto next = std::next(at);
    if (!isAnimation(at->first))
      (isFont(at->first) ? fonts : pictures).insert(files->extract(at));
    at = next;
  }
  file.packed = std::make_shared<const Files>(std::move(pictures));

  // Version 2 says it in the one way, version 1 in the other.
  const std::string first = manifest["initial"].value(
      "animation", manifest.value("activeAnimationId", ""));
  size_t mostFonts = kMostFonts;
  for (const PhArchive &listed : manifest["animations"].elements()) {
    if (file.animations.size() == kMostAnimations)
      break;
    const std::string name = listed.value("id", "");
    auto at = files->find("a/" + name + ".json");
    if (at == files->end())
      at = files->find("animations/" + name + ".json");
    if (name.empty() || at == files->end())
      continue;
    if (name == first)
      file.first = file.animations.size();
    bringFonts(at->second, fonts, mostFonts);
    file.animations.push_back(
        {name, std::move(at->second), listed.value("initialTheme", "")});
    files->erase(at); // and one listed twice is there once
  }
  return file;
}

bool PhLottieFile::isOne(std::string_view bytes) {
  if (!isZip(bytes))
    return PhLottie::isOne(bytes);
  const PhArchive manifest = manifestOf(bytes);
  return manifest["animations"].isArray() && !manifest["animations"].empty();
}
