#pragma once

#include <asset/PhAssetSource.hpp>

#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

// polyhaven.com: CC0 models, materials and HDRIs, by its public API
// (https://github.com/Poly-Haven/Public-API). It asks that every request names
// the program it is from, and that a person sees whose assets they are.
//
// The API lists all there is in one answer, a few megabytes long. That is
// asked for once and looked through here.
class PhPolyHaven : public PhAssetSource {
public:
  static constexpr const char *kName = "Poly Haven";

  // The API says its answers are good for 12 hours. Anything else than what is
  // here is for a test.
  explicit PhPolyHaven(std::string api = "https://api.polyhaven.com",
                       std::string userAgent = {},
                       std::chrono::seconds listAge = std::chrono::hours(12));

  std::string name() const override { return kName; }
  std::string website() const override { return "https://polyhaven.com"; }
  std::string credit() const override { return "Powered by Poly Haven"; }
  std::vector<PhOnlineAssetKind> kinds() const override;
  std::vector<PhOnlineAssetSort> sorts() const override {
    return {PhOnlineAssetSort::Relevance, PhOnlineAssetSort::Popular,
            PhOnlineAssetSort::Newest, PhOnlineAssetSort::Name};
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

private:
  struct Listed {
    PhOnlineAsset asset;
    std::string name; // in lower case
    std::string text; // all there is to look for words in, in lower case
    std::vector<std::string> categories;
    int64_t downloads = 0;
    int64_t published = 0; // seconds since 1970
  };

  // Under _mutex.
  bool readList(std::stop_token stop, std::string &error);

  const std::string _api;
  const std::string _userAgent;
  const std::chrono::seconds _listAge;
  std::mutex _mutex;
  std::vector<Listed> _list; // the most downloaded first
  std::chrono::steady_clock::time_point _readAt;
};
