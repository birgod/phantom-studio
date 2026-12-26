#pragma once

#include <asset/PhAssetSource.hpp>

#include <optional>
#include <string>
#include <vector>

// blendkit.com: models people share, each a .glb the site made of what was
// drawn in Blender. The site searches, by the API its own add-ons use; there is
// no other description of it.
//
// Only its models that need no account: those under CC0, and, for who agreed to
// it, those under its Royalty Free licence, which asks that nobody can take a
// model out of what it is used in.
class PhBlendKit : public PhAssetSource {
public:
  static constexpr const char *kName = "BlendKit";

  // Another address and another program's name are for a test.
  explicit PhBlendKit(std::string api = "https://www.blendkit.com",
                      std::string userAgent = {});

  std::string name() const override { return kName; }
  std::string website() const override { return "https://www.blendkit.com"; }
  std::string credit() const override { return "Models from BlendKit"; }
  std::vector<PhOnlineAssetKind> kinds() const override {
    return {PhOnlineAssetKind::Model};
  }
  PhRestrictedLicense restrictedLicense() const override;
  std::vector<PhOnlineAssetLicense> licenses() const override;
  std::vector<PhOnlineAssetSort> sorts() const override {
    return {PhOnlineAssetSort::Relevance, PhOnlineAssetSort::Popular,
            PhOnlineAssetSort::Newest};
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

private:
  const std::string _api;
  const std::string _userAgent;
  const std::string _scene;
};
