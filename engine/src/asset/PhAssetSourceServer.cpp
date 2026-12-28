#include "asset/PhAssetSourceServer.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "asset/PhOnlineAssetFiles.hpp"
#include "asset/PhOnlineAssetRequests.hpp"
#include "codec/3d/Ph3dCodec.hpp"
#include "codec/3d/PhModelBounds.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhString.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhTls.hpp"
#include "network/PhWebhookSignature.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <format>
#include <fstream>
#include <mutex>
#include <random>
#include <set>
#include <utility>

#include <psa/crypto.h>

namespace fs = std::filesystem;

namespace {

constexpr const char *kMaterialType = "PbrMaterial3dResource";
constexpr const char *kPlace = "assets://Online Assets";
// Few things are as long, in metres.
constexpr float kLongThing = 100.0f;
constexpr int64_t kMostPicture = 8ll * 1024 * 1024;
// For a file whose size the site does not say.
constexpr int64_t kMostFile = 4ll * 1024 * 1024 * 1024;

std::string textOf(const fs::path &path) { return PhFilePath::toUtf8(path); }

fs::path cacheFolder() { return PhFilePath::cacheRoot() / "online-assets"; }

// Over a connection nobody on the way can change; to this machine there is no
// way.
bool isTrusted(const std::string &url) {
  const std::string base = PhString::toLower(phSplitUrl(url).first);
  if (base.starts_with("https://"))
    return true;
  constexpr std::string_view plain = "http://";
  if (!base.starts_with(plain))
    return false;
  const std::string host = base.substr(plain.size());
  return PhIpAddress::isLoopbackHost(host.substr(0, host.rfind(':')));
}

// Fetches `url` into `target`. Whatever fails, nothing is left there.
bool fetch(const std::string &url, const PhHttpClient::Headers &headers,
           const fs::path &target, int64_t size, int64_t most,
           const std::string &md5, std::stop_token stop,
           const std::function<void(int64_t)> &progress, std::string &error) {
  if (!isTrusted(url)) {
    error = std::format("{} is not an https address", url);
    return false;
  }
  if (!phTlsInitialize()) {
    error = "the cryptography library did not start";
    return false;
  }
  std::error_code failed;
  fs::create_directories(target.parent_path(), failed);
  std::ofstream out(target, std::ios::binary | std::ios::trunc);
  if (!out) {
    error = std::format("cannot write {}", textOf(target));
    return false;
  }

  psa_hash_operation_t hash = PSA_HASH_OPERATION_INIT;
  psa_hash_setup(&hash, PSA_ALG_MD5);
  const auto [base, path] = phSplitUrl(url);
  PhHttpClient client(base);
  client.setConnectionTimeout(15);
  client.setReadTimeout(60);
  client.setRetryPolicy({.retries = 2});
  client.setStopToken(std::move(stop));
  int64_t received = 0;
  bool isTooLong = false;
  const int status = client.getStream(
      path,
      [&](const char *data, size_t length) {
        received += static_cast<int64_t>(length);
        isTooLong = received > (size > 0 ? size : most);
        if (isTooLong)
          return false;
        out.write(data, static_cast<std::streamsize>(length));
        psa_hash_update(&hash, reinterpret_cast<const uint8_t *>(data), length);
        if (progress)
          progress(received);
        return static_cast<bool>(out);
      },
      headers);
  out.close();
  uint8_t digest[PSA_HASH_MAX_SIZE] = {};
  size_t digestSize = 0;
  psa_hash_finish(&hash, digest, sizeof(digest), &digestSize);

  if (client.cancelled())
    error = "stopped";
  else if (isTooLong || (size > 0 && status == 200 && received != size))
    error = std::format("{} is not as long as it should be", url);
  else if (!out)
    error = std::format("cannot write {}", textOf(target));
  else if (status < 200 || status >= 300)
    error = status == 0 ? std::format("cannot reach {}", base)
                        : std::format("{} answered {}", url, status);
  else if (!md5.empty() &&
           !PhString::equalsIgnoreCase(
               phHexEncode(
                   {reinterpret_cast<const char *>(digest), digestSize}),
               md5))
    error = std::format("{} is not the file it should be (MD5)", url);
  else
    return true;
  fs::remove(target, failed);
  return false;
}

// The longest side of the box around the model in `file`; 0 for none.
float longestSideOf(const fs::path &file) {
  const auto *codec = Ph3dCodecForExtension(textOf(file.extension()));
  Ph3dDecodeResult model;
  if (!codec || !codec->decode(textOf(file), model))
    return 0.0f;
  const PhAABB bounds = ph3dBounds(model);
  return bounds.isValid() ? (bounds.max - bounds.min).toEigen().maxCoeff()
                          : 0.0f;
}

// What it is on its site. Every file that came for a material or a model says
// it is from there too: a picture, which is all an environment is.
PhOnlineAssetKind kindOf(const PhAsset &asset) {
  if (asset.typeName == kMaterialType)
    return PhOnlineAssetKind::Material;
  const fs::path file = PhFilePath::fromUtf8(asset.source);
  return Ph3dCodecForExtension(textOf(file.extension()))
             ? PhOnlineAssetKind::Model
             : PhOnlineAssetKind::Environment;
}

// A list of enums is not something reflection takes.
template <typename E>
std::vector<std::string> namesOf(const std::vector<E> &values) {
  const PhEnumInfo *info = PhTypeRegistry::findEnumInfo(&typeid(E));
  std::vector<std::string> names;
  for (const E value : values)
    names.push_back(info->toString(static_cast<int64_t>(value)));
  return names;
}

struct Entry {
  std::shared_ptr<PhAssetSource> source;
  uint64_t number = 0; // counted as they are added
  // Asked when the source goes.
  std::stop_source going;
  int users = 0;
};

} // namespace

struct PhAssetSourceServer::Impl {
  mutable std::mutex mutex;
  std::condition_variable left;
  std::map<std::string, std::shared_ptr<Entry>> entries;
  uint64_t added = 0;
  PhSignal<PhAssetSourcesChangedEvent> changed;
  std::unique_ptr<PhOnlineAssetRequests> requests;
  uint64_t closingConnection = 0;

  // A source in use: it does not go while there is one, and what runs in it is
  // stopped by the caller's token and by its going.
  class Use {
  public:
    Use(Impl &impl, const std::string &name, const std::stop_token &stop)
        : _impl(impl) {
      {
        std::lock_guard lock(impl.mutex);
        const auto found = impl.entries.find(name);
        if (found == impl.entries.end())
          return;
        _entry = found->second;
        ++_entry->users;
      }
      _onStop.emplace(stop, Ask{&_stop});
      _onGoing.emplace(_entry->going.get_token(), Ask{&_stop});
    }
    ~Use() {
      if (!_entry)
        return;
      _onStop.reset();
      _onGoing.reset();
      // Told under the lock: once it is let go, the server may be gone too.
      std::lock_guard lock(_impl.mutex);
      --_entry->users;
      _impl.left.notify_all();
    }
    Use(const Use &) = delete;
    Use &operator=(const Use &) = delete;

    explicit operator bool() const { return _entry != nullptr; }
    PhAssetSource *operator->() const { return _entry->source.get(); }
    const PhAssetSource &operator*() const { return *_entry->source; }
    std::stop_token stop() const { return _stop.get_token(); }

  private:
    struct Ask {
      std::stop_source *stop;
      void operator()() const { stop->request_stop(); }
    };
    Impl &_impl;
    std::shared_ptr<Entry> _entry;
    std::stop_source _stop;
    std::optional<std::stop_callback<Ask>> _onStop;
    std::optional<std::stop_callback<Ask>> _onGoing;
  };

  static std::string gone(const std::string &name) {
    return std::format("{} is not here: its plugin may be turned off", name);
  }
};

PhOnlineAssetDownload::PhOnlineAssetDownload(PhOnlineAsset asset,
                                             PhOnlineAssetVariant variant,
                                             std::string folder)
    : _asset(std::move(asset)), _variant(std::move(variant)),
      _folder(std::move(folder)) {}

double PhOnlineAssetDownload::likelyScale() const {
  return _longestSide > kLongThing ? 0.01 : 1.0;
}

PhOnlineAssetDownload::~PhOnlineAssetDownload() {
  // The folder is alone in one made for it.
  std::error_code ignored;
  fs::remove_all(PhFilePath::fromUtf8(_folder).parent_path(), ignored);
}

PhAssetSourceServer::PhAssetSourceServer() : _impl(std::make_unique<Impl>()) {
  _impl->requests = std::make_unique<PhOnlineAssetRequests>(*this);
}

PhAssetSourceServer::~PhAssetSourceServer() { finalize(); }

bool PhAssetSourceServer::initialize() {
  // What is on its way is for the project that goes.
  _impl->closingConnection = PhEngine::instance().projectClosing().connect(
      [this](const PhProjectEvent &) { _impl->requests->stop(); });
  return true;
}

void PhAssetSourceServer::finalize() {
  PhEngine::instance().projectClosing().disconnect(
      std::exchange(_impl->closingConnection, 0));
  _impl->requests->stop();
  for (const PhAssetSourceInfo &source : sources())
    removeSource(source.name);
}

void PhAssetSourceServer::addSource(std::shared_ptr<PhAssetSource> source) {
  if (!source)
    return;
  const std::string name = source->name();
  removeSource(name);
  {
    std::lock_guard lock(_impl->mutex);
    auto entry = std::make_shared<Entry>();
    entry->source = std::move(source);
    entry->number = ++_impl->added;
    _impl->entries[name] = std::move(entry);
  }
  _impl->changed.notify({name});
}

void PhAssetSourceServer::removeSource(const std::string &name) {
  std::shared_ptr<Entry> entry;
  {
    std::lock_guard lock(_impl->mutex);
    const auto found = _impl->entries.find(name);
    if (found == _impl->entries.end())
      return;
    entry = found->second;
    _impl->entries.erase(found);
  }
  entry->going.request_stop();
  {
    std::unique_lock lock(_impl->mutex);
    _impl->left.wait(lock, [&] { return entry->users == 0; });
  }
  // Its code goes with its plugin; a Use that is just ending still holds the
  // entry, so the source is let go here.
  entry->source.reset();
  _impl->changed.notify({name});
}

std::vector<PhAssetSourceInfo> PhAssetSourceServer::sources() const {
  std::lock_guard lock(_impl->mutex);
  std::map<uint64_t, const PhAssetSource *> inOrder;
  for (const auto &[name, entry] : _impl->entries)
    inOrder[entry->number] = entry->source.get();
  std::vector<PhAssetSourceInfo> all;
  for (const auto &[number, source] : inOrder)
    all.push_back({source->name(), source->website(), source->credit(),
                   source->kinds(), source->restrictedLicense(),
                   source->licenses(), source->sorts(), source->hasRealSizes(),
                   source->settingsSection()});
  return all;
}

PhSignal<PhAssetSourcesChangedEvent> &PhAssetSourceServer::changed() {
  return _impl->changed;
}

PhOnlineAssetPage PhAssetSourceServer::search(const std::string &source,
                                              const PhOnlineAssetQuery &query,
                                              std::stop_token stop,
                                              std::string &error) {
  error.clear();
  const Impl::Use use(*_impl, source, stop);
  if (!use) {
    error = Impl::gone(source);
    return {};
  }
  PhOnlineAssetPage page;
  return use->search(query, use.stop(), page, error) ? page
                                                     : PhOnlineAssetPage{};
}

std::vector<PhOnlineAssetCategory>
PhAssetSourceServer::categories(const std::string &source,
                                std::optional<PhOnlineAssetKind> kind,
                                std::stop_token stop, std::string &error) {
  error.clear();
  const Impl::Use use(*_impl, source, stop);
  if (!use) {
    error = Impl::gone(source);
    return {};
  }
  std::vector<PhOnlineAssetCategory> found;
  if (!use->categories(kind, use.stop(), found, error))
    return {};
  return found;
}

std::vector<PhOnlineAssetVariant>
PhAssetSourceServer::variants(const std::string &source,
                              const PhOnlineAsset &asset, std::stop_token stop,
                              std::string &error) {
  error.clear();
  const Impl::Use use(*_impl, source, stop);
  if (!use) {
    error = Impl::gone(source);
    return {};
  }
  std::vector<PhOnlineAssetVariant> found;
  if (!use->variants(asset, use.stop(), found, error))
    return {};
  return found;
}

std::string PhAssetSourceServer::picture(const std::string &source,
                                         const PhOnlineAsset &asset,
                                         std::stop_token stop) {
  if (asset.picture.empty())
    return {};
  const Impl::Use use(*_impl, source, stop);
  if (!use)
    return {};
  const std::string key = phHexEncode(phSha256(asset.picture)).substr(0, 32);
  const fs::path file = cacheFolder() / "pictures" / key;
  std::error_code failed;
  if (fs::is_regular_file(file, failed))
    return textOf(file);
  // Under a name of its own until it is whole: another may be fetching it too.
  static std::atomic<uint64_t> next{0};
  const fs::path part =
      cacheFolder() / "pictures" /
      std::format("{}.{}-{}.part", key, std::random_device{}(), ++next);
  std::string error;
  if (!fetch(asset.picture, use->headers(), part, 0, kMostPicture, {},
             use.stop(), {}, error))
    return {};
  // The other one's stays, if that was first: somebody may be reading it.
  static std::mutex placing;
  {
    std::lock_guard lock(placing);
    if (!fs::is_regular_file(file, failed))
      fs::rename(part, file, failed);
  }
  fs::remove(part, failed);
  return fs::is_regular_file(file, failed) ? textOf(file) : std::string();
}

std::shared_ptr<const PhOnlineAssetDownload> PhAssetSourceServer::download(
    const std::string &source, const PhOnlineAsset &asset,
    const PhOnlineAssetVariant &variant, std::stop_token stop,
    const Progress &progress, std::string &error) {
  error.clear();
  const Impl::Use use(*_impl, source, stop);
  if (!use) {
    error = Impl::gone(source);
    return nullptr;
  }
  std::set<std::string> paths;
  for (const PhOnlineAssetFile &file : variant.files)
    if (!phStaysInside(file.path) ||
        !paths.insert(PhString::toLower(file.path)).second) {
      error = std::format("{} names a file that cannot be written: {}", source,
                          file.path);
      return nullptr;
    }
  if (paths.empty()) {
    error = std::format("{} has no files for {}", source, asset.name);
    return nullptr;
  }

  static std::atomic<uint64_t> next{0};
  const fs::path folder = cacheFolder() / "downloads" /
                          std::format("{}-{}", std::random_device{}(), ++next) /
                          PhFilePath::fromUtf8(phAssetFileName(asset.name));
  // Made first: whatever happens next, it takes its files along.
  auto download =
      std::make_shared<PhOnlineAssetDownload>(asset, variant, textOf(folder));
  const fs::path archives = PhFilePath::fromUtf8(textOf(folder) + "-archives");
  const int64_t total = variant.size();
  int64_t before = 0;
  for (PhOnlineAssetFile file : variant.files) {
    int64_t length = 0;
    if (!use->locate(file, use.stop(), error) ||
        !fetch(
            file.url, use->headers(),
            (file.isArchive ? archives : folder) /
                PhFilePath::fromUtf8(file.path),
            file.size, kMostFile, file.md5, use.stop(),
            [&](int64_t received) {
              length = received;
              if (progress)
                progress(before + received, total);
            },
            error))
      return nullptr;
    before += length;
  }
  if (!phUnpackArchives(*use, archives, folder, use.stop(), download->_variant,
                        error) ||
      !phCombineMaps(folder, download->_variant, error))
    return nullptr;
  // Here, where nobody waits for it: a large model takes a while to read.
  if (asset.kind == PhOnlineAssetKind::Model && !use->hasRealSizes())
    download->_longestSide =
        longestSideOf(folder / PhFilePath::fromUtf8(download->_variant.main));
  return download;
}

std::string PhAssetSourceServer::bring(const PhOnlineAssetDownload &download,
                                       std::string &error,
                                       std::optional<double> given) {
  error.clear();
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  if (!assets || !PhEngine::instance().project()) {
    error = "No project is open.";
    return {};
  }
  const PhOnlineAsset &asset = download.asset();
  const PhOnlineAssetVariant &variant = download.variant();
  const bool isMaterial = asset.kind == PhOnlineAssetKind::Material;
  const fs::path from = PhFilePath::fromUtf8(download.folder());
  // It says whether it made one, not whether there is one.
  PhFile::makePath(kPlace);
  std::error_code failed;
  if (!fs::is_directory(PhFilePath::resolve(kPlace), failed)) {
    error = std::format("{} cannot be written.", kPlace);
    return {};
  }

  // One file needs no folder.
  const bool isAlone = !isMaterial && variant.files.size() == 1;
  const PhImportResult result = assets->importBeside(
      isAlone ? textOf(from / PhFilePath::fromUtf8(variant.files[0].path))
              : download.folder(),
      kPlace);
  if (!result.succeeded) {
    error = std::format("{} could not be imported.", asset.name);
    return {};
  }
  PhAssetOrigin origin = asset.origin;
  origin.variant = variant.name;
  origin.name = asset.name;
  for (const PhImportedAsset &imported : result.assets)
    assets->setOrigin(imported.assetPath, origin);
  const double scale = given.value_or(download.likelyScale());
  const auto bringToScale = [&](const std::string &path) {
    if (scale > 0.0 && scale != 1.0)
      assets->setOverride(path, "scale", PhArchive(scale));
    // For whoever wonders where it is in the scene.
    if (download.longestSide() > 0.0f)
      PH_LOG_INFO("{}: its longest side is {:.3g} m at a scale of {}",
                  asset.name, download.longestSide() * scale, scale);
  };
  // Called what the site calls it: a site has one name for every model's file
  // ("scene.gltf"), and what is placed in a scene is named after its asset.
  const auto named = [&](const std::string &path) -> std::string {
    const fs::path file = PhFilePath::fromUtf8(path);
    const std::string name = assets->uniqueAssetBaseName(
        textOf(file.parent_path()), phAssetFileName(asset.name), path);
    if (name == textOf(file.stem()) || !assets->renameAsset(path, name))
      return path;
    return textOf(file.parent_path() / PhFilePath::fromUtf8(name + ".asset"));
  };
  if (isAlone) {
    bringToScale(result.path);
    return asset.kind == PhOnlineAssetKind::Model ? named(result.path)
                                                  : result.path;
  }

  // The asset made of one of the files.
  const fs::path folder = PhFilePath::resolve(result.path);
  const auto assetOf = [&](const std::string &path) -> std::string {
    const fs::path file = folder / PhFilePath::fromUtf8(path);
    for (const PhImportedAsset &imported : result.assets)
      if (std::error_code none; fs::equivalent(
              PhFilePath::resolve(imported.asset.source), file, none))
        return imported.assetPath;
    return {};
  };
  if (!isMaterial) {
    const std::string main = assetOf(variant.main);
    if (main.empty()) {
      error = std::format("{} has nothing in it that can be used.", asset.name);
      return {};
    }
    bringToScale(main);
    return asset.kind == PhOnlineAssetKind::Model ? named(main) : main;
  }

  const std::string name = assets->uniqueNewAssetName(
      kMaterialType, textOf(folder), phAssetFileName(asset.name));
  const std::string path =
      textOf(folder / PhFilePath::fromUtf8(name + ".asset"));
  const auto material =
      assets->createAsset(kMaterialType, path)
          ? std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
                assets->openAsset(path))
          : nullptr;
  if (!material) {
    error = std::format("No material could be made of {}.", asset.name);
    return {};
  }
  for (const auto &[map, file] : variant.maps) {
    const std::string picture = assetOf(file);
    const auto texture = picture.empty()
                             ? nullptr
                             : std::dynamic_pointer_cast<PhTextureResource>(
                                   assets->openAsset(picture));
    if (!texture)
      continue;
    switch (map) {
    case PhOnlineAssetMap::BaseColor:
      material->setBaseColorMap(texture);
      break;
    case PhOnlineAssetMap::Normal:
      material->setNormalMap(texture);
      break;
    case PhOnlineAssetMap::MetalnessRoughness:
      // They scale what the map says.
      material->setBaseMetalness(1.0f);
      material->setSpecularRoughness(1.0f);
      material->setMetalnessRoughnessMap(texture);
      break;
    case PhOnlineAssetMap::Occlusion:
      material->setGeometryOcclusionMap(texture);
      break;
    case PhOnlineAssetMap::Emission:
      material->setEmissionColorMap(texture);
      material->setEmissionLuminance(1.0f);
      break;
    case PhOnlineAssetMap::Roughness:
    case PhOnlineAssetMap::Metalness:
    case PhOnlineAssetMap::Opacity:
      break; // made into others by download()
    }
  }
  if (variant.isCutOut)
    material->setAlphaCutoff(0.5f);
  if (!assets->saveInstanceAsset(path) || !assets->setOrigin(path, origin)) {
    error = std::format("{} cannot be written.", path);
    return {};
  }
  return path;
}

std::vector<PhBroughtAsset> PhAssetSourceServer::brought() const {
  const auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  std::vector<PhBroughtAsset> all;
  if (!assets)
    return all;
  for (const PhAsset *known : assets->allAssets())
    if (!known->origin.provider.empty() && !known->origin.id.empty())
      all.push_back(
          {kindOf(*known), known->origin, assets->pathForId(known->id)});
  return all;
}

std::string
PhAssetSourceServer::findBrought(const PhOnlineAsset &asset,
                                 const PhOnlineAssetVariant &variant) const {
  for (const PhBroughtAsset &each : brought())
    if (each.kind == asset.kind &&
        each.origin.provider == asset.origin.provider &&
        each.origin.id == asset.origin.id &&
        each.origin.variant == variant.name)
      return each.path;
  return {};
}

PhOnlineAssetPage
PhAssetSourceServer::find(const std::string &source, const std::string &words,
                          const std::string &kind, const std::string &category,
                          const std::string &license, const std::string &sort,
                          int offset, int limit) {
  return _impl->requests->find(source, words, kind, category, license, sort,
                               offset, limit);
}

std::vector<PhOnlineAssetCategory>
PhAssetSourceServer::categoriesOf(const std::string &source,
                                  const std::string &kind) {
  return _impl->requests->categoriesOf(source, kind);
}

std::vector<PhOnlineAssetVariant>
PhAssetSourceServer::sizesOf(const std::string &source, const std::string &id) {
  return _impl->requests->sizesOf(source, id);
}

PhOnlineAssetArrival PhAssetSourceServer::add(const std::string &source,
                                              const std::string &id,
                                              const std::string &size,
                                              double scale, int waitMs) {
  return _impl->requests->add(source, id, size, scale, waitMs);
}

bool PhAssetSourceServer::stopAdding(const std::string &source,
                                     const std::string &id) {
  return _impl->requests->stopAdding(source, id);
}

PH_REGISTRATION {
  PhEnum<PhOnlineAssetKind>("OnlineAssetKind")
      .module("Asset")
      .value("Model", PhOnlineAssetKind::Model)
      .value("Material", PhOnlineAssetKind::Material)
      .value("Environment", PhOnlineAssetKind::Environment);
  PhEnum<PhOnlineAssetSort>("OnlineAssetSort")
      .module("Asset")
      .value("Relevance", PhOnlineAssetSort::Relevance)
      .value("Popular", PhOnlineAssetSort::Popular)
      .value("Newest", PhOnlineAssetSort::Newest)
      .value("Name", PhOnlineAssetSort::Name);
  PhEnum<PhOnlineAssetArrivalState>("OnlineAssetArrivalState")
      .module("Asset")
      .value("Downloading", PhOnlineAssetArrivalState::Downloading)
      .value("Added", PhOnlineAssetArrivalState::Added)
      .value("AlreadyThere", PhOnlineAssetArrivalState::AlreadyThere);

  PhType<PhOnlineAsset>("OnlineAsset")
      .module("Asset")
      .constructor<>()
      .property("id", &PhOnlineAsset::id)
      .property("name", &PhOnlineAsset::name)
      .property("kind", &PhOnlineAsset::kind)
      .property("description", &PhOnlineAsset::description)
      .property("tags", &PhOnlineAsset::tags)
      .property("picture", &PhOnlineAsset::picture)
      .meta(PhMeta::Description, "The URL of a small one.")
      .property("origin", &PhOnlineAsset::origin);
  PhType<PhOnlineAssetPage>("OnlineAssetPage")
      .module("Asset")
      .constructor<>()
      .property("assets", &PhOnlineAssetPage::assets)
      .property("total", &PhOnlineAssetPage::total)
      .meta(PhMeta::Description,
            "How many fit, on every page. 0 with assets: the site does not "
            "say.")
      .property("next", &PhOnlineAssetPage::next)
      .meta(PhMeta::Description,
            "The offset of the page after this one, 0 for none.");
  PhType<PhOnlineAssetCategory>("OnlineAssetCategory")
      .module("Asset")
      .constructor<>()
      .property("id", &PhOnlineAssetCategory::id)
      .property("name", &PhOnlineAssetCategory::name);
  PhType<PhOnlineAssetLicense>("OnlineAssetLicense")
      .module("Asset")
      .constructor<>()
      .property("id", &PhOnlineAssetLicense::id)
      .property("name", &PhOnlineAssetLicense::name)
      .property("isRestricted", &PhOnlineAssetLicense::isRestricted)
      .meta(PhMeta::Description,
            "Only a person gets what is under it, who agrees to it in the "
            "editor's Online Assets panel.");
  PhType<PhOnlineAssetVariant>("OnlineAssetVariant")
      .module("Asset")
      .constructor<>()
      .property("name", &PhOnlineAssetVariant::name)
      .readOnlyProperty("bytes", &PhOnlineAssetVariant::size)
      .meta(PhMeta::Description,
            "What there is to download, 0 when the site does not say.");
  PhType<PhAssetSourceInfo>("AssetSourceInfo")
      .module("Asset")
      .constructor<>()
      .property("name", &PhAssetSourceInfo::name)
      .property("website", &PhAssetSourceInfo::website)
      .property("credit", &PhAssetSourceInfo::credit)
      .readOnlyProperty(
          "kinds",
          [](const PhAssetSourceInfo &source) { return namesOf(source.kinds); })
      .property("licenses", &PhAssetSourceInfo::licenses)
      .readOnlyProperty(
          "sorts",
          [](const PhAssetSourceInfo &source) { return namesOf(source.sorts); })
      .property("hasRealSizes", &PhAssetSourceInfo::hasRealSizes)
      .meta(PhMeta::Description,
            "Whether a model is as large as the thing it shows. False where "
            "that is up to who made it: add() may then be given a scale.")
      .property("settingsSection", &PhAssetSourceInfo::settingsSection)
      .meta(PhMeta::Description,
            "Where a person gives the account it needs; empty for none.");
  PhType<PhOnlineAssetArrival>("OnlineAssetArrival")
      .module("Asset")
      .constructor<>()
      .property("state", &PhOnlineAssetArrival::state)
      .property("received", &PhOnlineAssetArrival::received)
      .property("total", &PhOnlineAssetArrival::total)
      .property("path", &PhOnlineAssetArrival::path)
      .property("assetId", &PhOnlineAssetArrival::assetId)
      .property("typeName", &PhOnlineAssetArrival::typeName)
      .property("origin", &PhOnlineAssetArrival::origin)
      .property("longestSide", &PhOnlineAssetArrival::longestSide)
      .meta(PhMeta::Unit, "m");
  PhType<PhAssetSourcesChangedEvent>("AssetSourcesChangedEvent")
      .module("Asset")
      .constructor<>()
      .property("source", &PhAssetSourcesChangedEvent::source);

  PhType<PhAssetSourceServer>("AssetSourceServer")
      .module("Asset")
      .base<PhSubsystem>()
      .typeMeta(PhMeta::Description,
                "Asset sites (Poly Haven, say), and the way from one into the "
                "project: sources, find, sizesOf, add. The plugin Online "
                "Assets brings the sites. What a person has to agree to a "
                "licence for is left out.")
      .signal("changed", &PhAssetSourceServer::changed)
      .method("sources", &PhAssetSourceServer::sources)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Description,
            "The sites there are, and what each has to choose from.")
      .method("find", &PhAssetSourceServer::find)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Waits)
      .params({"source", "words", "kind", "category", "license", "sort",
               "offset", "limit"})
      .defaults({std::string(), std::string(), std::string(), std::string(),
                 std::string(), 0, 20})
      .meta(PhMeta::Description,
            "Look for assets on a site, named as sources does. All of `words` "
            "are to fit; without them, what the site shows first. kind: "
            "Model, Material or Environment. category: an id of "
            "categoriesOf. license: an id of the site's. sort: one of the "
            "site's. limit: 60 at most.")
      .method("categoriesOf", &PhAssetSourceServer::categoriesOf)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Waits)
      .params({"source", "kind"})
      .defaults({std::string()})
      .meta(PhMeta::Description, "What a site sorts its things of a kind into.")
      .method("sizesOf", &PhAssetSourceServer::sizesOf)
      .meta(PhMeta::ReadOnly)
      .meta(PhMeta::Waits)
      .params({"source", "id"})
      .meta(PhMeta::Description,
            "The sizes something find() found is there in, the smallest first.")
      .method("add", &PhAssetSourceServer::add)
      .meta(PhMeta::Waits)
      .params({"source", "id", "size", "scale", "waitMs"})
      .defaults({std::string(), 0.0, 20000})
      .meta(PhMeta::Description,
            "Download something find() found into the open project, under "
            "assets://Online Assets. size: of sizesOf, by itself 2k or the "
            "smallest. scale multiplies a model, for a site without real "
            "sizes; 0: by itself, one of more than 100 m is taken for "
            "centimetres. Waits up to waitMs (30000 at most): when the state "
            "is Downloading, call it again the same way to go on waiting. On "
            "the engine's own thread nothing arrives while it waits: 0 there. "
            "The model is then put in a 3D scene by InstantiateAsset3dCommand "
            "{ parent, asset: <path> }. Where origin.license asks for credit "
            "(CC-BY), tell the person.")
      .method("stopAdding", &PhAssetSourceServer::stopAdding)
      .params({"source", "id"})
      .meta(PhMeta::Description, "Give up a download that add() began.");
}
