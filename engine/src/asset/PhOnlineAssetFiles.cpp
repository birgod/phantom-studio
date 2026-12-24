#include "asset/PhOnlineAssetFiles.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhString.hpp"
#include "os/PhFilePath.hpp"
#include "os/PhZipFile.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <map>
#include <memory>
#include <set>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

std::string phAssetFileName(const std::string &name) {
  std::string out;
  for (const char c : PhString::trim(name))
    out += std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos ||
                   static_cast<unsigned char>(c) < 32
               ? '_'
               : c;
  while (!out.empty() && (out.back() == '.' || out.back() == ' '))
    out.pop_back();
  return out.empty() ? "Asset" : out;
}

namespace {

// Of all that is taken out of one archive: what it says of itself is not to
// fill the disk.
constexpr uint64_t kMostUnpacked = 8ull * 1024 * 1024 * 1024;

std::shared_ptr<const PhImage> readPixels(const fs::path &file) {
  PhImage image;
  if (!PhReadImage(PhFilePath::toUtf8(file), image))
    return nullptr;
  if (image.format() == PhPixelFormat::RGBA8)
    return std::make_shared<PhImage>(std::move(image));
  return PhImageOps::convert(image, PhPixelFormat::RGBA8);
}

// Writes the red of `from` into a channel of `to`. One of another size is
// stretched to it.
void copyRed(const PhImage &from, PhImage &to, int channel) {
  const int channels = to.channels();
  for (int y = 0; y < to.height(); ++y) {
    const uint8_t *row =
        from.data() + static_cast<size_t>(static_cast<int64_t>(y) *
                                          from.height() / to.height()) *
                          from.width() * 4;
    uint8_t *out =
        to.data() + static_cast<size_t>(y) * to.width() * channels + channel;
    for (int x = 0; x < to.width(); ++x, out += channels)
      *out = row[static_cast<int64_t>(x) * from.width() / to.width() * 4];
  }
}

// "Bricks_Roughness.jpg" and "MetalnessRoughness": "Bricks_MetalnessRoughness".
std::string nameBeside(const std::string &path, const std::string &what) {
  const std::string stem = path.substr(0, path.rfind('.'));
  const size_t last = stem.find_last_of("_/");
  return (last == std::string::npos ? "" : stem.substr(0, last + 1)) + what +
         ".png";
}

} // namespace

bool phStaysInside(const std::string &path) {
  if (path.empty() || path.find_first_of(":\\") != std::string::npos ||
      path.front() == '/' || path.back() == '/')
    return false;
  return std::ranges::none_of(
      PhString::split(path, '/', true), [](std::string_view part) {
        return part.empty() || part == "." || part == "..";
      });
}

bool phUnpackArchives(const PhAssetSource &source, const fs::path &archives,
                      const fs::path &folder, const std::stop_token &stop,
                      PhOnlineAssetVariant &variant, std::string &error) {
  if (std::ranges::none_of(variant.files, &PhOnlineAssetFile::isArchive))
    return true;
  std::vector<PhOnlineAssetFile> files;
  // Which archive a file is in.
  std::map<std::string, std::string> places;
  std::set<std::string> taken;
  for (const PhOnlineAssetFile &file : variant.files) {
    if (!file.isArchive) {
      files.push_back(file);
      taken.insert(PhString::toLower(file.path));
      continue;
    }
    const std::string archive =
        PhFilePath::toUtf8(archives / PhFilePath::fromUtf8(file.path));
    const auto entries = phListZip(archive);
    if (!entries) {
      error = std::format("{} is no archive that can be read", file.url);
      return false;
    }
    for (const PhZipEntry &entry : *entries) {
      // Two of one name would be one file on some systems.
      if (!phStaysInside(entry.name) ||
          !taken.insert(PhString::toLower(entry.name)).second)
        continue;
      PhOnlineAssetFile inside;
      inside.path = entry.name;
      inside.size = static_cast<int64_t>(entry.size);
      files.push_back(std::move(inside));
      places[entry.name] = archive;
    }
  }

  const std::string address = variant.files.front().url;
  variant.files = std::move(files);
  source.unpacked(variant);
  if (variant.files.empty()) {
    error = std::format("{} has nothing in it that can be used", address);
    return false;
  }
  uint64_t most = kMostUnpacked;
  for (const PhOnlineAssetFile &file : variant.files) {
    const auto place = places.find(file.path);
    if (place == places.end())
      continue;
    if (stop.stop_requested()) {
      error = "stopped";
      return false;
    }
    const uint64_t size = static_cast<uint64_t>(file.size);
    if (size > most ||
        !phExtractFromZip(
            place->second, file.path,
            PhFilePath::toUtf8(folder / PhFilePath::fromUtf8(file.path)))) {
      error = std::format("{} cannot be unpacked: {}", address, file.path);
      return false;
    }
    most -= size;
  }
  std::error_code ignored;
  fs::remove_all(archives, ignored);
  return true;
}

bool phCombineMaps(const fs::path &folder, PhOnlineAssetVariant &variant,
                   std::string &error) {
  auto &maps = variant.maps;
  const auto pathOf = [&](const std::string &path) {
    return folder / PhFilePath::fromUtf8(path);
  };
  const auto read = [&](const std::string &path) {
    auto image = readPixels(pathOf(path));
    if (!image)
      error = std::format("{} is no picture that can be read", path);
    return image;
  };
  // Puts `image` in the place of the maps it is made of.
  const auto replace = [&](std::initializer_list<PhOnlineAssetMap> made,
                           PhOnlineAssetMap map, const std::string &name,
                           const PhImage &image) {
    if (!PhWriteImage(PhFilePath::toUtf8(pathOf(name)), image)) {
      error = std::format("cannot write {}", PhFilePath::toUtf8(pathOf(name)));
      return false;
    }
    std::vector<std::string> old;
    for (const PhOnlineAssetMap each : made)
      if (const auto found = maps.find(each); found != maps.end()) {
        old.push_back(found->second);
        maps.erase(found);
      }
    for (const std::string &path : old) {
      // Another map may be the same picture.
      if (std::ranges::any_of(
              maps, [&](const auto &each) { return each.second == path; }))
        continue;
      std::error_code ignored;
      fs::remove(pathOf(path), ignored);
      std::erase_if(variant.files, [&](const PhOnlineAssetFile &file) {
        return file.path == path;
      });
    }
    PhOnlineAssetFile file;
    file.path = name;
    variant.files.push_back(std::move(file));
    maps[map] = name;
    return true;
  };

  const auto roughness = maps.find(PhOnlineAssetMap::Roughness);
  const auto metalness = maps.find(PhOnlineAssetMap::Metalness);
  if (roughness != maps.end() || metalness != maps.end()) {
    // One after the other: a large one is a gigabyte.
    PhImage both;
    for (const auto &[from, channel] :
         {std::pair{roughness, 1}, std::pair{metalness, 2}}) {
      if (from == maps.end())
        continue;
      const auto image = read(from->second);
      if (!image)
        return false;
      if (!both.isValid()) {
        both.resize(image->width(), image->height(), PhPixelFormat::RGB8);
        // What has no map for it is rough, and no metal.
        both.fill(255, 255, 0);
      }
      copyRed(*image, both, channel);
    }
    const std::string name =
        nameBeside((roughness != maps.end() ? roughness : metalness)->second,
                   "MetalnessRoughness");
    if (!replace({PhOnlineAssetMap::Roughness, PhOnlineAssetMap::Metalness},
                 PhOnlineAssetMap::MetalnessRoughness, name, both))
      return false;
  }

  const auto opacity = maps.find(PhOnlineAssetMap::Opacity);
  const auto color = maps.find(PhOnlineAssetMap::BaseColor);
  if (opacity != maps.end() && color != maps.end()) {
    PhImage both;
    if (!PhReadImage(PhFilePath::toUtf8(pathOf(color->second)), both)) {
      error = std::format("{} is no picture that can be read", color->second);
      return false;
    }
    if (both.format() != PhPixelFormat::RGBA8) {
      const auto converted = PhImageOps::convert(both, PhPixelFormat::RGBA8);
      if (!converted) {
        error = std::format("{} is no picture that can be read", color->second);
        return false;
      }
      both = std::move(*converted);
    }
    const auto image = read(opacity->second);
    if (!image)
      return false;
    copyRed(*image, both, 3);
    if (!replace({PhOnlineAssetMap::BaseColor, PhOnlineAssetMap::Opacity},
                 PhOnlineAssetMap::BaseColor,
                 nameBeside(color->second, "ColorOpacity"), both))
      return false;
    variant.isCutOut = true;
  }
  return true;
}
