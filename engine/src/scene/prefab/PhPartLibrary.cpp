#include "scene/prefab/PhPartLibrary.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhImage.hpp"
#include "core/PhString.hpp"
#include "graph/PhGraphArchive.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhArchiveFile.hpp"

#include <algorithm>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <utility>

namespace fs = std::filesystem;

namespace {

constexpr const char *kAbout = "part.toml";
constexpr const char *kPicture = "picture.png";
constexpr const char *kFiles = "files";
constexpr int kPictureSize = 256;
// How much of a text file is looked through for what it names.
constexpr size_t kMostText = 8u * 1024 * 1024;

fs::path ownRoot() { return PhFilePath::userRoot() / "parts"; }
fs::path shippedRoot() { return PhFilePath::exeRoot() / "library"; }

std::string textOf(const fs::path &path) { return PhFilePath::toUtf8(path); }

bool isUnder(const fs::path &path, const fs::path &root) {
  const fs::path way =
      path.lexically_normal().lexically_relative(root.lexically_normal());
  return !way.empty() && way != "." && *way.begin() != "..";
}

PhArchive::Format formatOf(const std::string &path) {
  return path.ends_with(".scene") ? PhArchive::Format::YAML
                                  : PhGraphArchive::formatFor(path);
}

// The files of a project that name others by an id or a path.
bool namesOthers(const fs::path &path) {
  static const std::set<std::string> kinds = {
      ".asset",          ".res",           ".prefab",      ".scene",
      ".graph",          ".shadergraph",   ".layershader", ".particlegraph",
      ".shaderfunction", ".geometrygraph", ".solidgraph",  ".anim",
      ".timeline"};
  return kinds.contains(PhString::toLower(textOf(path.extension())));
}

std::string readText(const fs::path &path) {
  std::ifstream in(path, std::ios::binary);
  std::string text(kMostText, '\0');
  in.read(text.data(), static_cast<std::streamsize>(text.size()));
  text.resize(static_cast<size_t>(in.gcount()));
  return text;
}

// The node a prefab is made of. One edited since still has it, and another
// prefab of the same name another.
std::string rootOf(const fs::path &prefab) {
  const auto held =
      PhArchiveFile::read(textOf(prefab), formatOf(textOf(prefab)));
  return held ? held->value("id", "") : std::string();
}

bool isSameFile(const fs::path &one, const fs::path &other) {
  std::error_code none;
  if (!fs::is_regular_file(one, none) || !fs::is_regular_file(other, none) ||
      fs::file_size(one, none) != fs::file_size(other, none))
    return false;
  std::ifstream a(one, std::ios::binary);
  std::ifstream b(other, std::ios::binary);
  return a && b &&
         std::equal(std::istreambuf_iterator<char>(a), {},
                    std::istreambuf_iterator<char>(b));
}

// A file's name as a glTF has it.
std::string inAddress(const std::string &name) {
  std::string out;
  for (const char c : name)
    c == ' ' ? out += "%20" : out += c;
  return out;
}

template <typename Visit> void eachText(PhArchive &node, const Visit &visit) {
  if (node.isObject())
    for (auto &member : node.members())
      eachText(member.second, visit);
  else if (node.isArray())
    for (PhArchive &element : node.elements())
      eachText(element, visit);
  else if (node.isString())
    visit(node);
}

// What a folder may be called on every system.
std::string folderName(const std::string &name) {
  std::string out;
  for (const char c : PhString::trim(name))
    out += std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos ||
                   static_cast<unsigned char>(c) < 32
               ? '_'
               : c;
  while (!out.empty() && (out.back() == '.' || out.back() == ' '))
    out.pop_back();
  return out;
}

std::optional<PhPart> partIn(const fs::path &folder, bool isOwn) {
  const auto about =
      PhArchiveFile::read(textOf(folder / kAbout), PhArchive::Format::TOML);
  if (!about || !about->isObject())
    return std::nullopt;
  PhPart part;
  part.id = textOf(folder);
  part.isOwn = isOwn;
  part.name = about->value("name", textOf(folder.filename()));
  part.description = about->value("description", "");
  part.is3d = about->value("is3d", false);
  if (const PhArchive *tags = about->find("tags"); tags && tags->isArray())
    for (const PhArchive &tag : tags->elements())
      if (tag.isString())
        part.tags.push_back(tag.asString());
  const std::string prefab = about->value("prefab", "");
  std::error_code none;
  // One with a point in front is still being made.
  if (prefab.empty() || textOf(folder.filename()).starts_with('.') ||
      !fs::is_regular_file(folder / PhFilePath::fromUtf8(prefab), none))
    return std::nullopt;
  part.prefab = textOf(folder / PhFilePath::fromUtf8(prefab));
  if (fs::is_regular_file(folder / kPicture, none))
    part.picture = textOf(folder / kPicture);
  return part;
}

// The files a prefab needs, as they are found from one another.
class Collector {
public:
  explicit Collector(PhAssetServer &assets) : _assets(assets) {}

  // By the path the project names it by, and where it goes in the part.
  struct File {
    std::string from;
    fs::path source;
    fs::path to;
    std::string asset; // its id, of an .asset
  };
  const std::vector<File> &files() const { return _files; }

  // `called` is what one from outside the project's assets is there.
  void addPath(const std::string &path, const fs::path &called = {}) {
    const std::string name = path.substr(0, path.find('#'));
    if (_known.contains(name))
      return;
    const fs::path source = PhFilePath::resolve(name);
    std::error_code none;
    if (!fs::exists(source, none))
      return;
    _known.insert(name);
    const fs::path root = PhFilePath::assetsRoot();
    // A folder of pictures, but never the project.
    if (fs::is_directory(source, none) && !isUnder(source, root))
      return;
    // One outside the project's assets is given a place among the others.
    fs::path to = isUnder(source, root)
                      ? source.lexically_normal().lexically_relative(
                            root.lexically_normal())
                  : !called.empty() ? called
                                    : fs::path("Outside") / source.filename();
    while (!_places.insert(PhString::toLower(textOf(to))).second)
      to = to.parent_path() / PhFilePath::fromUtf8("_" + textOf(to.filename()));
    File file{name, source, to, {}};
    if (PhString::toLower(textOf(source.extension())) == ".asset")
      file.asset = PhAsset::load(textOf(source)).id;
    _files.push_back(std::move(file));
    _open.push_back(_files.size() - 1);
  }

  void run() {
    while (!_open.empty()) {
      const File file = _files[_open.front()];
      _open.pop_front();
      std::error_code none;
      if (fs::is_directory(file.source, none))
        continue; // taken whole
      if (namesOthers(file.source))
        lookThrough(file);
      else
        lookBeside(file);
    }
  }

private:
  void lookThrough(const File &file) {
    auto held =
        PhArchiveFile::read(textOf(file.source), formatOf(textOf(file.source)));
    if (!held)
      return;
    eachText(*held, [&](const PhArchive &text) {
      const std::string said = text.asString();
      if (said.starts_with(PhFilePath::AssetsPrefix) ||
          said.starts_with(PhFilePath::ProjectPrefix))
        return addPath(said);
      const PhAsset *asset = _assets.findById(PhSubAsset::ownerOf(said));
      if (!asset)
        return;
      const std::string path = _assets.pathForId(asset->id);
      if (_assets.isWritable(path))
        addPath(PhFilePath::shorten(path));
    });
    // Its data, wherever that is.
    if (!file.asset.empty())
      if (const PhAsset asset = PhAsset::load(textOf(file.source));
          !asset.source.empty())
        addPath(asset.source);
  }

  // A model's other files, or a page's pictures, are in its folder and named in
  // it, as plain text.
  void lookBeside(const File &file) {
    static const std::set<std::string> kinds = {".gltf", ".obj", ".mtl",
                                                ".html", ".htm", ".css",
                                                ".js",   ".svg", ".sfz"};
    std::error_code none;
    if (!kinds.contains(PhString::toLower(textOf(file.source.extension()))))
      return;
    const std::string text = readText(file.source);
    const fs::path folder = file.source.parent_path();
    for (const auto &entry : fs::recursive_directory_iterator(
             folder, fs::directory_options::skip_permission_denied, none)) {
      if (!entry.path().has_extension() || entry.path() == file.source ||
          !entry.is_regular_file(none))
        continue;
      const std::string way = PhFilePath::toUtf8(
          entry.path().lexically_relative(folder).generic_u8string());
      if (text.find(way) != std::string::npos ||
          text.find(inAddress(way)) != std::string::npos)
        addPath(PhFilePath::shorten(textOf(entry.path())));
    }
  }

  PhAssetServer &_assets;
  std::vector<File> _files;
  std::deque<size_t> _open;
  std::set<std::string> _known;
  std::set<std::string> _places;
};

PhAssetServer *assetServer() {
  return PhEngine::instance().findSubsystem<PhAssetServer>();
}

} // namespace

PhPartLibrary::PhPartLibrary() = default;
PhPartLibrary::~PhPartLibrary() = default;

std::vector<PhPart> PhPartLibrary::parts() const {
  std::vector<PhPart> found;
  for (const bool isOwn : {true, false}) {
    std::error_code none;
    for (const auto &entry :
         fs::directory_iterator(isOwn ? ownRoot() : shippedRoot(), none))
      if (auto part = partIn(entry.path(), isOwn))
        found.push_back(std::move(*part));
  }
  std::ranges::stable_sort(found, {}, [](const PhPart &part) {
    return PhString::toLower(part.name);
  });
  return found;
}

bool PhPartLibrary::fits(const PhPart &part, const std::string &words) {
  std::string all = part.name + "\n" + part.description;
  for (const std::string &tag : part.tags)
    all += "\n" + tag;
  all = PhString::toLower(all);
  const std::string wanted = PhString::toLower(words);
  for (size_t at = 0; at < wanted.size();) {
    const size_t end = std::min(wanted.find(' ', at), wanted.size());
    if (all.find(wanted.substr(at, end - at)) == std::string::npos)
      return false;
    at = end + 1;
  }
  return true;
}

bool PhPartLibrary::hasOwn(const std::string &name) const {
  std::error_code none;
  const std::string folder = folderName(name);
  return !folder.empty() &&
         fs::exists(ownRoot() / PhFilePath::fromUtf8(folder), none);
}

bool PhPartLibrary::holds(const std::string &prefab) const {
  const fs::path file = PhFilePath::resolve(prefab);
  return isUnder(file, ownRoot()) || isUnder(file, shippedRoot());
}

bool PhPartLibrary::remove(const std::string &id) {
  const fs::path folder = PhFilePath::resolve(id);
  // A folder right in the user's own ones, and nothing else.
  if (folder.lexically_normal().parent_path() != ownRoot().lexically_normal())
    return false;
  return PhFile::moveToTrash(textOf(folder));
}

std::string PhPartLibrary::save(const std::string &prefab,
                                const std::string &name,
                                const std::string &description,
                                const std::vector<std::string> &tags,
                                std::string &error) {
  error.clear();
  PhAssetServer *assets = assetServer();
  const std::string folder = folderName(name);
  if (folder.empty() || !assets) {
    error = "A part needs a name.";
    return {};
  }
  const std::string first = PhFilePath::shorten(prefab);
  auto held =
      PhArchiveFile::read(PhFilePath::resolveString(first), formatOf(first));
  if (!held) {
    error = first + " cannot be read.";
    return {};
  }
  Collector collector(*assets);
  collector.addPath(first, PhFilePath::fromUtf8(folder + ".prefab"));
  collector.run();

  // Made beside the others first, so that one there already is lost to nothing
  // that fails.
  const fs::path target = ownRoot() / PhFilePath::fromUtf8(folder);
  const fs::path making = ownRoot() / PhFilePath::fromUtf8("." + folder);
  std::error_code failed;
  fs::remove_all(making, failed);
  PhArchive about = PhArchive::object();
  about["name"] = PhArchive(std::string(PhString::trim(name)));
  about["description"] = PhArchive(description);
  PhArchive words = PhArchive::array();
  for (const std::string &tag : tags)
    words.push(PhArchive(tag));
  about["tags"] = std::move(words);
  const std::string type = held->value("__type", "");
  about["is3d"] = PhArchive(type.find("Node3d") != std::string::npos);
  PhArchive list = PhArchive::array();
  for (const Collector::File &file : collector.files()) {
    const fs::path to = making / kFiles / file.to;
    fs::create_directories(to.parent_path(), failed);
    fs::copy(file.source, to,
             fs::copy_options::recursive | fs::copy_options::overwrite_existing,
             failed);
    if (failed) {
      error = file.from + " cannot be copied: " + failed.message();
      fs::remove_all(making, failed);
      return {};
    }
    PhArchive entry = PhArchive::object();
    entry["from"] = PhArchive(file.from);
    entry["file"] = PhArchive(file.to.generic_string());
    if (!file.asset.empty())
      entry["asset"] = PhArchive(file.asset);
    list.push(std::move(entry));
    if (file.from == first)
      about["prefab"] =
          PhArchive(std::string(kFiles) + "/" + file.to.generic_string());
  }
  about["files"] = std::move(list);
  if (!PhArchiveFile::write(textOf(making / kAbout), about,
                            PhArchive::Format::TOML)) {
    error = textOf(making) + " cannot be written.";
    fs::remove_all(making, failed);
    return {};
  }
  if (const auto picture = phDrawPrefab(first, kPictureSize))
    PhWriteImage(textOf(making / kPicture), *picture);
  if (fs::exists(target, failed) && !PhFile::moveToTrash(textOf(target))) {
    error = textOf(target) + " cannot be replaced.";
    fs::remove_all(making, failed);
    return {};
  }
  fs::rename(making, target, failed);
  if (failed) {
    error = textOf(target) + " cannot be written: " + failed.message();
    return {};
  }
  return textOf(target);
}

std::string PhPartLibrary::bring(const std::string &prefab,
                                 std::string &error) {
  error.clear();
  PhAssetServer *assets = assetServer();
  const fs::path file = PhFilePath::resolve(prefab).lexically_normal();
  if (!assets || !holds(prefab)) {
    error = prefab + " is not in the library.";
    return {};
  }
  const fs::path root = isUnder(file, ownRoot()) ? ownRoot() : shippedRoot();
  const fs::path part =
      root / *file.lexically_relative(root.lexically_normal()).begin();
  const auto about =
      PhArchiveFile::read(textOf(part / kAbout), PhArchive::Format::TOML);
  const PhArchive *files = about ? about->find("files") : nullptr;
  if (!files || !files->isArray()) {
    error = textOf(part) + " is not whole.";
    return {};
  }
  const std::string main = about->value("prefab", "");
  const std::string first = main.substr(main.find('/') + 1);

  // Brought before, it is there to be used again, whatever was done to it.
  std::error_code failed;
  fs::path place = PhFilePath::assetsRoot() / "Parts" / part.filename();
  const std::string node = rootOf(file);
  for (int next = 2; fs::exists(place, failed); ++next) {
    const fs::path before = place / PhFilePath::fromUtf8(first);
    if (fs::is_regular_file(before, failed) && rootOf(before) == node)
      return PhFilePath::shorten(textOf(before));
    place =
        place.parent_path() / PhFilePath::fromUtf8(textOf(part.filename()) +
                                                   " " + std::to_string(next));
  }

  struct Item {
    std::string from;
    fs::path source;
    fs::path to;
    bool isThere = false; // the project has it
  };
  std::vector<Item> items;
  std::map<std::string, std::string> renamed;
  for (const PhArchive &entry : files->elements()) {
    const fs::path way = PhFilePath::fromUtf8(entry.value("file", ""));
    // Nothing a part says leads out of the folders.
    if (way.empty() || way.is_absolute() ||
        std::ranges::find(way, fs::path("..")) != way.end()) {
      error = textOf(part) + " names a file outside of it.";
      return {};
    }
    Item item{entry.value("from", ""), part / kFiles / way, place / way, false};
    item.isThere = item.from.starts_with(PhFilePath::AssetsPrefix) &&
                   isSameFile(item.source, PhFilePath::resolve(item.from));
    renamed[item.from] =
        item.isThere ? item.from : PhFilePath::shorten(textOf(item.to));
    items.push_back(std::move(item));
  }
  // An asset the project has, wherever it is there, with its data.
  for (Item &item : items) {
    if (item.source.extension() != ".asset")
      continue;
    const PhAsset asset = PhAsset::load(textOf(item.source));
    const PhAsset *known = assets->findById(asset.id);
    if (!known) {
      // Its file may be there, but not as that asset.
      item.isThere = false;
      renamed[item.from] = PhFilePath::shorten(textOf(item.to));
      continue;
    }
    item.isThere = true;
    renamed[item.from] = PhFilePath::shorten(assets->pathForId(known->id));
    for (Item &other : items)
      if (other.from == asset.source) {
        other.isThere = true;
        renamed[other.from] = known->source;
      }
  }

  bool isAnyNew = false;
  for (const Item &item : items) {
    if (item.isThere)
      continue;
    isAnyNew = true;
    fs::create_directories(item.to.parent_path(), failed);
    if (!namesOthers(item.source)) {
      fs::copy(item.source, item.to,
               fs::copy_options::recursive | fs::copy_options::skip_existing,
               failed);
    } else {
      const auto format = formatOf(textOf(item.source));
      auto held = PhArchiveFile::read(textOf(item.source), format);
      if (held) {
        eachText(*held, [&](PhArchive &text) {
          const std::string said = text.asString();
          const size_t end = std::min(said.find('#'), said.size());
          if (const auto to = renamed.find(said.substr(0, end));
              to != renamed.end())
            text = PhArchive(to->second + said.substr(end));
        });
        // What was left where it was is the project's own here.
        if (item.source.extension() == ".asset" &&
            held->value("mode", "") == "Reference")
          (*held)["mode"] = PhArchive(std::string("Copy"));
      }
      if (!held || !PhArchiveFile::write(textOf(item.to), *held, format))
        failed = std::make_error_code(std::errc::io_error);
    }
    if (failed) {
      error = textOf(item.to) + " cannot be written: " + failed.message();
      fs::remove_all(place, failed);
      return {};
    }
  }
  if (isAnyNew)
    assets->adoptFolder(textOf(place));
  for (const Item &item : items)
    if (item.to == place / PhFilePath::fromUtf8(first))
      return renamed[item.from];
  error = textOf(part) + " has no prefab.";
  return {};
}

PH_REGISTRATION {
  PhType<PhPartLibrary>("PartLibrary").module("Scene").base<PhSubsystem>();
}
