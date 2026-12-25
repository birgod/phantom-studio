#include "plugin/PhProjectPack.hpp"

#include "asset/PhAssetMeta.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhString.hpp"
#include "os/PhFilePack.hpp"
#include "os/PhFilePath.hpp"
#include "plugin/PhProjectCook.hpp"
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
#include <optional>
#include <set>
#include <string_view>
#include <utility>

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

std::string contentsOf(const fs::path &file, uint64_t most = kLargestText) {
  std::error_code failed;
  if (fs::file_size(file, failed) > most || failed)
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

// Scenes are TOML or YAML by kind, and say neither in their name.
std::optional<PhArchive> readDocument(const fs::path &file) {
  const std::string path = PhFilePath::toUtf8(file);
  if (auto toml = PhArchiveFile::read(path, PhArchive::Format::TOML))
    return toml;
  return PhArchiveFile::read(path, PhArchive::Format::YAML);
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

// Which of `files` a file called `name` has the path of in its text, as it goes
// on from its own folder: what it is read with.
std::set<std::string> filesBeside(const std::string &name,
                                  const std::string &contents,
                                  const std::set<std::string> &files) {
  const std::string text = PhString::toLower(contents);
  const std::string folder = name.substr(0, name.rfind('/') + 1);
  std::set<std::string> found;
  for (const std::string &file : files) {
    if (file == name || !file.starts_with(folder))
      continue;
    const std::string path = file.substr(folder.size());
    std::string encoded = percentEncoded(path);
    for (size_t at; (at = encoded.find("%2F")) != std::string::npos;)
      encoded.replace(at, 3, "/");
    std::string windows = path;
    std::ranges::replace(windows, '/', '\\');
    for (const std::string &form : {path, encoded, windows})
      if (text.find(PhString::toLower(form)) != std::string::npos)
        found.insert(file);
  }
  return found;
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
                              const fs::path &pack, const PhPackKey *key,
                              bool compressesPictures) {
  PhPackedProject result;
  PhProjectCook cook(compressesPictures);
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
  std::set<std::string> read;    // what any asset is read from
  std::set<std::string> guarded; // of protected assets, in lower case
  std::vector<PhArchive> assetsRead;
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
      if (const PhArchive *origin = asset->find("origin");
          origin && origin->value("isProtected", false))
        guarded.insert(PhString::toLower(file));
      if (const auto it = files.find(file);
          it != files.end() && !isDocument(it->second)) {
        read.insert(file);
        cook.addAsset(*asset, file);
        if (readsPacked(type->asString(), it->second)) {
          sources.insert(file);
          lookThrough(contentsOf(it->second));
        }
      }
    }
    // Its own source is named here by what it is, not by who opens it.
    asset->remove("source");
    lookThrough(asset->dump(PhArchive::Format::TOML));
    assetsRead.push_back(std::move(*asset));
  }
  for (const std::string &name : read)
    if (cook.isModel(name)) {
      sources.insert(name);
      lookThrough(contentsOf(files.at(name)));
    }

  // What uses which picture.
  for (const PhArchive &asset : assetsRead)
    cook.lookThroughAsset(asset);
  for (const auto &[name, path] : files) {
    if (path.extension() == ".asset" || name.starts_with(".phantom/"))
      continue;
    if (!isDocument(path)) {
      if (!cook.isCooked(name))
        cook.lookThroughText(contentsOf(path));
    } else if (const auto document = readDocument(path)) {
      cook.lookThrough(*document);
    }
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
  // Leaves of `some` only what nothing that stays names. That may open its
  // neighbours, which may stay then for the same reason (a script that names
  // another).
  std::set<std::string> inModels;
  const auto dropNamed = [&](std::set<std::string> &some) {
    for (bool goesOn = true; goesOn && !some.empty();) {
      NameFinder finder;
      for (const std::string &name : some)
        finder.add(name.substr(name.rfind('/') + 1));
      std::set<std::string> found;
      for (const auto &[name, path] : files)
        if (!packed.contains(name) && !sources.contains(name) &&
            !inModels.contains(name))
          finder.look(contentsOf(path), found);
      goesOn = std::erase_if(some, [&](const std::string &name) {
                 return found.contains(
                     PhString::toLower(name.substr(name.rfind('/') + 1)));
               }) > 0;
    }
  };
  dropNamed(sources);

  // Models first: one that cannot be read here stays, and what it names too.
  std::set<std::string> others; // files that nobody is known to read
  for (const auto &[name, path] : files)
    if (!packed.contains(name) && !read.contains(name) && !isNamed(name))
      others.insert(name);
  const std::set<std::string> before = sources;
  for (const std::string &name : before) {
    if (!cook.isModel(name))
      continue;
    const fs::path &file = files.at(name);
    // Its neighbours, and theirs: an .obj names an .mtl, which names pictures.
    std::set<std::string> beside;
    if (!others.empty()) {
      beside = filesBeside(name, contentsOf(file, UINT64_MAX), others);
      for (std::set<std::string> next = beside; !next.empty();) {
        std::set<std::string> further;
        for (const std::string &each : next)
          further.merge(filesBeside(each, contentsOf(files.at(each)), others));
        std::erase_if(further, [&](const std::string &each) {
          return !beside.insert(each).second;
        });
        next = std::move(further);
      }
    }
    if (guarded.contains(PhString::toLower(name)))
      for (const std::string &each : beside)
        guarded.insert(PhString::toLower(each));
    const auto model = cook.cook(name, file);
    if (!model) {
      sources.erase(name);
      continue;
    }
    // In place of the file for now: there may be many, and large.
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char *>(model->data()),
              static_cast<std::streamsize>(model->size()));
    out.close();
    if (!out) {
      result.error = "could not write " + name;
      return result;
    }
    inModels.merge(beside);
  }
  if (sources.size() != before.size())
    dropNamed(sources);
  dropNamed(inModels);
  packed.insert(sources.begin(), sources.end());
  for (const auto &[name, path] : files)
    if (guarded.contains(PhString::toLower(name)) && !packed.contains(name) &&
        !inModels.contains(name)) {
      result.error = std::format(
          "{} is under a licence that asks that nobody can take it out, and it "
          "would stay a file of its own: another one there, such as a script, "
          "names it by its path, or it is of a kind that cannot be packed",
          name);
      return result;
    }

  PhFilePackWriter writer(pack, key);
  for (const std::string &name : packed) {
    const fs::path &file = files.at(name);
    std::optional<std::vector<uint8_t>> picture;
    if (sources.contains(name) && !cook.isModel(name))
      picture = cook.cook(name, file);
    if (!(picture ? writer.add(name, *picture) : writer.add(name, file)))
      break;
  }
  if (!writer.finish()) {
    result.error = writer.error();
    return result;
  }
  result.files = packed.size();
  result.compressed = cook.compressed();
  result.inModels = {inModels.begin(), inModels.end()};
  for (const auto &[name, path] : files)
    if (packed.contains(name) || inModels.contains(name))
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
