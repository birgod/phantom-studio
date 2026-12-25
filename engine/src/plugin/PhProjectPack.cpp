#include "plugin/PhProjectPack.hpp"

#include "asset/PhAssetMeta.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhString.hpp"
#include "os/PhFilePack.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "serialization/PhArchiveFile.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string_view>

namespace fs = std::filesystem;

namespace {

// Of a file that stays, no more is looked through for the names of others: a
// text is shorter, and a movie names none.
constexpr uint64_t kLargestText = 8 * 1024 * 1024;

std::string nameIn(const fs::path &file, const fs::path &root) {
  std::string name = PhFilePath::toUtf8(file.lexically_relative(root));
  std::ranges::replace(name, '\\', '/');
  return name;
}

std::string contentsOf(const fs::path &file) {
  std::error_code failed;
  if (fs::file_size(file, failed) > kLargestText || failed)
    return {};
  std::ifstream in(file, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// What a document is, read by PhArchiveFile in every place that opens one.
bool isDocument(const fs::path &file) {
  const auto ext = file.extension();
  return ext == ".asset" || ext == ".res" || ext == ".scene" ||
         ext == ".prefab";
}

bool readsPacked(const std::string &assetType, const fs::path &source) {
  const PhTypeInfo *type = PhTypeRegistry::findType(assetType);
  if (!type)
    return false;
  // A sound no codec reads is played by the media backend, from its path.
  if (PhTypeRegistry::isDerivedFrom(assetType, "AudioClipResource")) {
    std::array<uint8_t, 16> header{};
    std::ifstream in(source, std::ios::binary);
    in.read(reinterpret_cast<char *>(header.data()), header.size());
    if (!PhAudioCodecFor(header.data(), static_cast<size_t>(in.gcount()),
                         PhFilePath::toUtf8(source.extension())))
      return false;
  }
  return type->inheritedMeta(PhMeta::PacksSource) ||
         PhTypeRegistry::isDerivedFrom(assetType, "Scene");
}

// The paths a text gives as `prefix`, as far as they go.
void collectPaths(const std::string &text, std::string_view prefix,
                  const std::string &from, std::set<std::string> &paths) {
  for (size_t at = text.find(prefix); at != std::string::npos;
       at = text.find(prefix, at + 1)) {
    const size_t start = at + prefix.size();
    const size_t end = text.find_first_of("\"'\\\r\n", start);
    std::string path = text.substr(start, end - start);
    while (!path.empty() && (path.back() == '/' || path.back() == ' '))
      path.pop_back();
    if (!path.empty())
      paths.insert(PhString::toLower(from + path));
  }
}

// As a URL in a document has it (a .gltf's picture).
std::string percentEncoded(const std::string &name) {
  std::string out;
  for (const char c : name)
    if (PhString::isAsciiAlnum(static_cast<unsigned char>(c)) ||
        std::string_view("-_.~()!*'").find(c) != std::string_view::npos)
      out += c;
    else
      out += std::format("%{:02X}", static_cast<unsigned char>(c));
  return out;
}

// Which of some file names are in a text.
class NameFinder {
public:
  void add(const std::string &name) {
    for (const std::string &form : {name, percentEncoded(name)}) {
      const std::string lower = PhString::toLower(form);
      const size_t dot = lower.rfind('.');
      if (dot == std::string::npos)
        continue;
      _names.emplace(lower, PhString::toLower(name));
      _lengths.insert(dot);
      _extensions.insert(lower.substr(dot));
    }
  }

  void look(const std::string &given, std::set<std::string> &found) const {
    const std::string text = PhString::toLower(given);
    for (size_t dot = text.find('.'); dot != std::string::npos;
         dot = text.find('.', dot + 1))
      for (const std::string &extension : _extensions) {
        if (text.compare(dot, extension.size(), extension) != 0)
          continue;
        for (const size_t length : _lengths)
          if (length <= dot)
            if (const auto it = _names.find(
                    text.substr(dot - length, length + extension.size()));
                it != _names.end())
              found.insert(it->second);
      }
  }

private:
  std::map<std::string, std::string> _names;
  std::set<size_t> _lengths;
  std::set<std::string> _extensions;
};

} // namespace

PhPackedProject phPackProject(const fs::path &project, const fs::path &assets,
                              const fs::path &pack, const PhPackKey *key) {
  PhPackedProject result;
  std::map<std::string, fs::path> files; // by name in the project
  std::error_code error;
  for (auto it = fs::recursive_directory_iterator(project, error);
       !error && it != fs::recursive_directory_iterator(); it.increment(error))
    if (it->is_regular_file())
      files.emplace(nameIn(it->path(), project), it->path());
  if (error) {
    result.error = error.message();
    return result;
  }

  std::set<std::string> packed;  // by name in the project
  std::set<std::string> sources; // of these, what an asset is read from
  std::set<std::string> named;   // paths given somewhere, in lower case
  const std::string assetsName = nameIn(assets, project);
  const auto lookThrough = [&](const std::string &text) {
    collectPaths(text, PhFilePath::AssetsPrefix, assetsName + "/", named);
    collectPaths(text, PhFilePath::ProjectPrefix, "", named);
  };
  for (const auto &[name, path] : files) {
    if (name == "phantom.toml" || name == "settings.toml" ||
        name.starts_with(".phantom/shaders/") || isDocument(path))
      packed.insert(name);
    if (path.extension() != ".asset") {
      if (packed.contains(name) && !name.starts_with(".phantom/"))
        lookThrough(contentsOf(path));
      continue;
    }
    auto asset =
        PhArchiveFile::read(PhFilePath::toUtf8(path), PhArchive::Format::TOML);
    if (!asset)
      continue;
    const PhArchive *source = asset->find("source");
    const PhArchive *type = asset->find("type");
    if (source && source->isString() && type && type->isString()) {
      const std::string given = source->asString();
      std::string file;
      if (given.starts_with(PhFilePath::AssetsPrefix))
        file = assetsName + "/" + given.substr(PhFilePath::AssetsPrefix.size());
      else if (given.starts_with(PhFilePath::ProjectPrefix))
        file = given.substr(PhFilePath::ProjectPrefix.size());
      if (const auto it = files.find(file);
          it != files.end() && !isDocument(it->second) &&
          readsPacked(type->asString(), it->second)) {
        sources.insert(file);
        lookThrough(contentsOf(it->second));
      }
    }
    // Its own source is named here by what it is, not by who opens it.
    asset->remove("source");
    lookThrough(asset->dump(PhArchive::Format::TOML));
  }

  const auto isNamed = [&](const std::string &name) {
    const std::string lower = PhString::toLower(name);
    if (named.contains(lower))
      return true;
    for (size_t slash = lower.find('/'); slash != std::string::npos;
         slash = lower.find('/', slash + 1))
      // A folder of files that is given as one. The assets themselves are
      // too much to be meant.
      if (slash > assetsName.size() && named.contains(lower.substr(0, slash)))
        return true;
    return false;
  };
  std::erase_if(sources, isNamed);
  // What stays may open its neighbours, which may stay then for the same
  // reason (a script that names another).
  for (bool goesOn = true; goesOn && !sources.empty();) {
    NameFinder finder;
    for (const std::string &name : sources)
      finder.add(name.substr(name.rfind('/') + 1));
    std::set<std::string> found;
    for (const auto &[name, path] : files)
      if (!packed.contains(name) && !sources.contains(name))
        finder.look(contentsOf(path), found);
    goesOn = std::erase_if(sources, [&](const std::string &name) {
               return found.contains(
                   PhString::toLower(name.substr(name.rfind('/') + 1)));
             }) > 0;
  }
  packed.insert(sources.begin(), sources.end());

  PhFilePackWriter writer(pack, key);
  for (const std::string &name : packed)
    if (!writer.add(name, files.at(name)))
      break;
  if (!writer.finish()) {
    result.error = writer.error();
    return result;
  }
  result.files = packed.size();
  for (const auto &[name, path] : files)
    if (packed.contains(name))
      fs::remove(path, error);
    else
      result.loose.push_back(name);
  // Folders that are empty now, the inner ones first.
  std::vector<fs::path> folders;
  for (auto it = fs::recursive_directory_iterator(project, error);
       !error && it != fs::recursive_directory_iterator(); it.increment(error))
    if (it->is_directory())
      folders.push_back(it->path());
  std::ranges::sort(folders, std::ranges::greater{});
  folders.push_back(project);
  for (const fs::path &folder : folders)
    if (std::error_code none; fs::is_empty(folder, none))
      fs::remove(folder, none);
  return result;
}
