#pragma once

#include "asset/PhAssetSource.hpp"
#include "core/PhSignal.hpp"
#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

// A source came or went. On the main thread.
struct PH_API PhAssetSourcesChangedEvent {
  std::string source;
};

struct PH_API PhAssetSourceInfo {
  std::string name;
  std::string website;
  std::string credit;
  std::vector<PhOnlineAssetKind> kinds;
  PhRestrictedLicense restrictedLicense;
  std::vector<PhOnlineAssetLicense> licenses;
  std::vector<PhOnlineAssetSort> sorts;
  bool hasRealSizes = true;
  std::string settingsSection;
};

// One of the project's assets that is from a site: the material, the model or
// the picture itself, not the files that came along for it.
struct PH_API PhBroughtAsset {
  PhOnlineAssetKind kind = PhOnlineAssetKind::Model;
  PhAssetOrigin origin;
  std::string path;
};

// Files fetched and not yet the project's. They are deleted with this.
class PH_API PhOnlineAssetDownload {
public:
  PhOnlineAssetDownload(PhOnlineAsset asset, PhOnlineAssetVariant variant,
                        std::string folder);
  ~PhOnlineAssetDownload();
  PhOnlineAssetDownload(const PhOnlineAssetDownload &) = delete;
  PhOnlineAssetDownload &operator=(const PhOnlineAssetDownload &) = delete;

  const PhOnlineAsset &asset() const { return _asset; }
  const PhOnlineAssetVariant &variant() const { return _variant; }
  // Holds the variant's files, by their paths, and has the asset's name. They
  // are what was in the variant's archives by now.
  const std::string &folder() const { return _folder; }
  // Of a model from a site that does not say how large its things are
  // (PhAssetSource::hasRealSizes): the longest side of the box around it, in
  // what its file has for a metre. 0 for any other.
  float longestSide() const { return _longestSide; }
  // What brings such a model to metres, as far as its size tells: 0.01 for one
  // of more than a hundred, which is most likely made in centimetres.
  double likelyScale() const;

private:
  friend class PhAssetSourceServer;

  PhOnlineAsset _asset;
  PhOnlineAssetVariant _variant;
  std::string _folder;
  float _longestSide = 0.0f;
};

// The asset sites there are (PhAssetSource), and the way from one of them into
// the project.
//
// What asks the network blocks and may be called from any thread; it ends
// early when `stop` is asked, or its source goes. What changes the project is
// for the main thread.
class PH_API PhAssetSourceServer : public PhSubsystem {
public:
  using Progress = std::function<void(int64_t received, int64_t total)>;

  PhAssetSourceServer();
  ~PhAssetSourceServer() override;

  PhAssetSourceServer(const PhAssetSourceServer &) = delete;
  PhAssetSourceServer &operator=(const PhAssetSourceServer &) = delete;

  bool initialize() override { return true; }
  void finalize() override;

  // From a plugin's initialize(); removeSource from its finalize(), which
  // returns once nothing runs in the source any more.
  void addSource(std::shared_ptr<PhAssetSource> source);
  void removeSource(const std::string &name);
  // In the order they were added.
  std::vector<PhAssetSourceInfo> sources() const;
  PhSignal<PhAssetSourcesChangedEvent> &changed();

  // Empty, with `error`, when the source gave no answer.
  PhOnlineAssetPage search(const std::string &source,
                           const PhOnlineAssetQuery &query,
                           std::stop_token stop, std::string &error);
  std::vector<PhOnlineAssetCategory>
  categories(const std::string &source, std::optional<PhOnlineAssetKind> kind,
             std::stop_token stop, std::string &error);
  std::vector<PhOnlineAssetVariant> variants(const std::string &source,
                                             const PhOnlineAsset &asset,
                                             std::stop_token stop,
                                             std::string &error);
  // The file its picture is in, fetched once and kept in the cache. Empty when
  // it cannot be had.
  std::string picture(const std::string &source, const PhOnlineAsset &asset,
                      std::stop_token stop);
  // Null, with `error`, when a file did not come, or came other than the
  // source says it is.
  std::shared_ptr<const PhOnlineAssetDownload>
  download(const std::string &source, const PhOnlineAsset &asset,
           const PhOnlineAssetVariant &variant, std::stop_token stop,
           const Progress &progress, std::string &error);

  // Makes it the project's, under assets://Online Assets, and says in each
  // asset where it is from. The path of the asset to use; empty, with `error`,
  // when it cannot be. A model is made `scale` times as large as its file has
  // it (its scale property, not its file); without one, by its likelyScale().
  std::string bring(const PhOnlineAssetDownload &download, std::string &error,
                    std::optional<double> scale = {});
  // What the project has from sites by now, wherever it is in it.
  std::vector<PhBroughtAsset> brought() const;
  // The path of this one of them. Empty for none.
  std::string findBrought(const PhOnlineAsset &asset,
                          const PhOnlineAssetVariant &variant) const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
