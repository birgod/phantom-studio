#pragma once

#include <asset/PhAssetSource.hpp>

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// sketchfab.com: models people share, by its public API
// (https://docs.sketchfab.com/data-api/v3/). Anybody may search; a model is
// given only to who has an account there, by the API token of their own.
//
// What may be used in any work, sold or not: CC0, CC BY and CC BY-SA. For who
// agreed to it also what is not for commercial use: CC BY-NC and CC BY-NC-SA.
class PhSketchfab : public PhAssetSource {
public:
  static constexpr const char *kName = "Sketchfab";

  // Another address, another program's name and a token given here are for a
  // test.
  explicit PhSketchfab(std::string api = "https://api.sketchfab.com",
                       std::string userAgent = {}, std::string token = {});

  std::string name() const override { return kName; }
  std::string website() const override { return "https://sketchfab.com"; }
  std::string credit() const override { return "Models from Sketchfab"; }
  std::vector<PhOnlineAssetKind> kinds() const override {
    return {PhOnlineAssetKind::Model};
  }
  PhRestrictedLicense restrictedLicense() const override;
  std::vector<PhOnlineAssetLicense> licenses() const override;
  std::vector<PhOnlineAssetSort> sorts() const override {
    return {PhOnlineAssetSort::Relevance, PhOnlineAssetSort::Popular,
            PhOnlineAssetSort::Newest};
  }
  // Each is in the units its author drew it in, and nothing says which.
  bool hasRealSizes() const override { return false; }
  std::string settingsSection() const override {
    return "OnlineAssetsSettings";
  }
  PhHttpClient::Headers headers() const override;

  bool categories(std::optional<PhOnlineAssetKind> kind, std::stop_token stop,
                  std::vector<PhOnlineAssetCategory> &categories,
                  std::string &error) override;
  bool search(const PhOnlineAssetQuery &query, std::stop_token stop,
              PhOnlineAssetPage &page, std::string &error) override;
  bool variants(const PhOnlineAsset &asset, std::stop_token stop,
                std::vector<PhOnlineAssetVariant> &variants,
                std::string &error) override;
  bool locate(PhOnlineAssetFile &file, std::stop_token stop,
              std::string &error) override;
  void unpacked(PhOnlineAssetVariant &variant) const override;

private:
  // One answer more of a search, from page.next on.
  bool addAnswer(const std::string &path, bool withRestricted,
                 const std::stop_token &stop, PhOnlineAssetPage &page,
                 std::string &error);

  const std::string _api;
  const std::string _userAgent;
  const std::string _token;
  // The sizes of what was found, by id: only a search says them.
  std::mutex _mutex;
  std::map<std::string, int64_t> _sizes;
};
