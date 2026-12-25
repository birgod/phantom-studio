#include "animation/PhLottieFile.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhBase64.hpp"
#include "core/PhImage.hpp"
#include "core/PhLog.hpp"
#include "math/PhVector.hpp"
#include "os/PhZipFile.hpp"
#include "serialization/PhArchive.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <optional>
#include <set>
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
constexpr size_t kMostThemes = 256;
constexpr size_t kMostRules = 4 << 20; // bytes of all of them
constexpr size_t kMostMachines = 256;
constexpr size_t kMostMachineBytes = 4 << 20;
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

bool isTheme(std::string_view path) {
  return isIn(path, "t/", "themes/") && path.ends_with(".json");
}

bool isMachine(std::string_view path) {
  return path.starts_with("s/") && path.ends_with(".json");
}

// On a line of its own among others.
std::string nameOf(const PhArchive &listed) {
  std::string name = listed.value("name", "");
  std::ranges::replace_if(
      name, [](char c) { return static_cast<unsigned char>(c) < 32; }, ' ');
  return name.empty() ? listed.value("id", "") : name;
}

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

// How large a picture is that a theme puts in place of another.
PhVector2f sizeOf(const std::string &source, const Files &pictures) {
  PhImage image;
  std::optional<std::string> inside;
  const std::string *bytes = nullptr;
  if (source.starts_with("data:")) {
    const size_t at = source.find("base64,");
    if (at != std::string::npos)
      inside = phBase64Decode(std::string_view(source).substr(at + 7));
    bytes = inside ? &*inside : nullptr;
  } else {
    bytes = PhLottie::find(pictures, source);
  }
  if (!bytes ||
      !PhDecodeImage(reinterpret_cast<const uint8_t *>(bytes->data()),
                     bytes->size(), image,
                     source.substr(std::min(source.rfind('.'), source.size()))))
    return {0.0f, 0.0f};
  return {static_cast<float>(image.width()),
          static_cast<float>(image.height())};
}

// Says how large its pictures are where it does not, and what is left out.
void complete(PhLottieFile::Theme &theme, const Files &pictures) {
  if (!theme.rules.isObject() || !theme.rules["rules"].isArray())
    return;
  std::map<std::string, PhVector2f> sizes;
  for (PhArchive &rule : theme.rules["rules"].elements()) {
    if (!rule.isObject())
      continue;
    if (rule.has("expression"))
      theme.leftOut =
          std::format("An expression of the theme {} is left out.", theme.name);
    if (rule.value("type", "") != "Image" || !rule["value"].isObject())
      continue;
    PhArchive &value = rule["value"];
    const std::string source = value.value("src", "");
    if (source.starts_with("http:") || source.starts_with("https:")) {
      theme.leftOut = std::format(
          "A picture of the theme {} is left out: it is not in the file.",
          theme.name);
      continue;
    }
    if (value["width"].isNumber() && value["height"].isNumber())
      continue;
    const auto [at, isNew] = sizes.try_emplace(source);
    if (isNew)
      at->second = sizeOf(source, pictures);
    if (!(at->second.x() > 0.0f)) {
      theme.leftOut =
          std::format("The picture {} of the theme {} is not there.",
                      source.substr(0, 80), theme.name);
      continue;
    }
    if (!value["width"].isNumber())
      value["width"] = PhArchive(static_cast<double>(at->second.x()));
    if (!value["height"].isNumber())
      value["height"] = PhArchive(static_cast<double>(at->second.y()));
  }
}

// In the order of the manifest.
std::vector<std::shared_ptr<const PhLottieFile::Theme>>
themesOf(const PhArchive &manifest, const Files &rules, const Files &pictures) {
  std::vector<std::shared_ptr<const PhLottieFile::Theme>> themes;
  std::set<std::string> known;
  size_t most = kMostRules;
  if (!manifest["themes"].isArray())
    return themes;
  for (const PhArchive &listed : manifest["themes"].elements()) {
    auto theme = std::make_shared<PhLottieFile::Theme>();
    theme->id = listed.value("id", "");
    auto at = rules.find("t/" + theme->id + ".json");
    if (at == rules.end())
      at = rules.find("themes/" + theme->id + ".json");
    if (at == rules.end() || at->second.size() > most ||
        themes.size() == kMostThemes || !known.insert(theme->id).second)
      continue;
    most -= at->second.size();
    theme->name = nameOf(listed);
    theme->rules = PhArchive::fromJson(at->second);
    complete(*theme, pictures);
    themes.push_back(std::move(theme));
  }
  return themes;
}

void readMachines(PhLottieFile &file, const PhArchive &manifest,
                  const Files &found) {
  std::set<std::string> known;
  size_t most = kMostMachineBytes;
  if (!manifest["stateMachines"].isArray())
    return;
  const std::string first = manifest["initial"].value("stateMachine", "");
  for (const PhArchive &listed : manifest["stateMachines"].elements()) {
    const std::string id = listed.value("id", "");
    if (file.machines.size() == kMostMachines || !known.insert(id).second)
      continue;
    const auto at = found.find("s/" + id + ".json");
    std::shared_ptr<const PhLottieMachine> machine;
    if (at != found.end() && at->second.size() <= most) {
      most -= at->second.size();
      machine = PhLottieMachine::read(id, nameOf(listed),
                                      PhArchive::fromJson(at->second));
    }
    if (!machine) {
      file.leftOut = std::format("The state machine {} cannot be read.",
                                 nameOf(listed).substr(0, 80));
      continue;
    }
    if (id == first || !file.machine)
      file.machine = machine;
    file.machines.push_back(std::move(machine));
  }
}

} // namespace

PhLottieFile PhLottieFile::read(std::string bytes, const std::string &path) {
  PhLottieFile file;
  if (!isZip(bytes)) {
    const auto slash = path.find_last_of("/\\");
    file.folder = slash == std::string::npos ? "." : path.substr(0, slash);
    file.animations.push_back({{}, std::move(bytes), {}, {}});
    return file;
  }
  const PhArchive manifest = manifestOf(bytes);
  if (!manifest["animations"].isArray())
    return file;
  auto files = phUnzip(
      bytes,
      [](std::string_view name) {
        return isAnimation(name) || isPicture(name) || isFont(name) ||
               isTheme(name) || isMachine(name);
      },
      kMostUnpacked);
  if (!files)
    return file;

  Files fonts, pictures, rules, machines;
  for (auto at = files->begin(); at != files->end();) {
    const auto next = std::next(at);
    if (!isAnimation(at->first))
      (isFont(at->first)      ? fonts
       : isTheme(at->first)   ? rules
       : isMachine(at->first) ? machines
                              : pictures)
          .insert(files->extract(at));
    at = next;
  }
  file.themes = themesOf(manifest, rules, pictures);
  readMachines(file, manifest, machines);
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
    Animation animation{
        name, std::move(at->second), listed.value("initialTheme", ""), {}};
    // Those it lists, or all if it lists none.
    if (const PhArchive &own = listed["themes"]; !own.empty()) {
      for (const PhArchive &id : own.elements())
        if (auto theme = file.theme(id.asString()))
          animation.themes.push_back(std::move(theme));
    } else {
      animation.themes = file.themes;
    }
    file.animations.push_back(std::move(animation));
    files->erase(at); // and one listed twice is there once
  }
  return file;
}

std::shared_ptr<const PhLottieFile::Theme>
PhLottieFile::theme(const std::string &id) const {
  for (const auto &each : themes)
    if (each->id == id)
      return each;
  return nullptr;
}

bool PhLottieFile::isOne(std::string_view bytes) {
  if (!isZip(bytes))
    return PhLottie::isOne(bytes);
  const PhArchive manifest = manifestOf(bytes);
  return manifest["animations"].isArray() && !manifest["animations"].empty();
}
