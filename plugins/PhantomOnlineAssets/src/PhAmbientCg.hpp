#pragma once

#include <asset/PhAssetSource.hpp>

#include <optional>
#include <string>
#include <vector>

// ambientcg.com: CC0 materials, HDRIs and a few models, by its public API
// (https://docs.ambientcg.com/api/v3/). The site searches; what it offers is a
// zip for each size.
//
// One person runs it: ask for no more than is shown.
class PhAmbientCg : public PhAssetSource {
public:
  static constexpr const char *kName = "ambientCG";

  // Another address and another program's name are for a test.
  explicit PhAmbientCg(std::string api = "https://ambientcg.com",
                       std::string userAgent = {});

  std::string name() const override { return kName; }
  std::string website() const override { return "https://ambientcg.com"; }
  std::string credit() const override { return "Assets from ambientCG.com"; }
  std::vector<PhOnlineAssetKind> kinds() const override;
  std::vector<PhOnlineAssetSort> sorts() const override {
    return {PhOnlineAssetSort::Popular, PhOnlineAssetSort::Newest,
            PhOnlineAssetSort::Name};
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
  void unpacked(PhOnlineAssetVariant &variant) const override;

private:
  const std::string _api;
  const std::string _userAgent;
};
