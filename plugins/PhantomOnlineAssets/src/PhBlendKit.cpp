#include "PhBlendKit.hpp"

#include <asset/PhOnlineAssetFiles.hpp>
#include <core/PhString.hpp>
#include <network/PhUrl.hpp>
#include "PhSiteApi.hpp"

#include <algorithm>
#include <format>
#include <random>
#include <utility>

namespace {

// It is known to give as many in one answer.
constexpr size_t kMostAtOnce = 100;

// The .glb with its meshes as they are. The one called "gltf" has them packed
// by Draco, which the engine does not read.
constexpr const char *kFileType = "gltf_godot";

constexpr const char *kLicenses = "https://www.blendkit.com/docs/licenses/";
constexpr const char *kRoyaltyFree = "BlendKit Royalty Free";
constexpr const char *kCc0 = "CC0-1.0";

const PhArchive *modelFile(const PhArchive &asset) {
  if (const PhArchive *files = asset.find("files"); files && files->isArray())
    for (const PhArchive &file : files->elements())
      if (file.isObject() && file.value("fileType", "") == kFileType)
        return &file;
  return nullptr;
}

const PhArchive *resultsOf(const PhArchive &answer) {
  const PhArchive *results = answer.find("results");
  return results && results->isArray() ? results : nullptr;
}

// A random UUID (version 4).
std::string newUuid() {
  std::random_device random;
  return std::format("{:08x}-{:04x}-4{:03x}-{:04x}-{:08x}{:04x}", random(),
                     random() & 0xffff, random() & 0xfff,
                     (random() & 0x3fff) | 0x8000, random(), random() & 0xffff);
}

} // namespace

// The site counts what is used by the scene it goes into, and gives nothing
// without one. A new one each run says nothing of who asks.
PhBlendKit::PhBlendKit(std::string api, std::string userAgent)
    : _api(std::move(api)), _userAgent(phSiteUserAgent(userAgent)),
      _scene(newUuid()) {}

// 5.4, 5.5, 5.7 and 5.8 of the terms.
PhRestrictedLicense PhBlendKit::restrictedLicense() const {
  return {
      .name = kRoyaltyFree,
      .version = "2026-06-12",
      .url = "https://www.blendkit.com/terms-and-conditions/",
      .terms =
          "You may use these models in any work, sold or not, and show it "
          "anywhere, without naming the author.\n"
          "You may not pass a model on by itself, nor in anything it can be "
          "taken out of again: not in a project folder either. You answer for "
          "it when somebody does take one out.\n"
          "The licence is between you and the author of the model, from when "
          "you download it.",
      .isProtected = true};
}

std::vector<PhOnlineAssetLicense> PhBlendKit::licenses() const {
  return {{kCc0, "CC0"}, {kRoyaltyFree, "Royalty Free", true}};
}

PhHttpClient::Headers PhBlendKit::headers() const {
  return {{"User-Agent", _userAgent}};
}

// They are a tree, for each type of asset one: those right under the models,
// which hold what is further down as well.
bool PhBlendKit::categories(std::optional<PhOnlineAssetKind>,
                            std::stop_token stop,
                            std::vector<PhOnlineAssetCategory> &categories,
                            std::string &error) {
  PhArchive answer;
  if (!phAskSite(_api, "/api/v1/categories/", headers(), std::move(stop),
                 answer, error))
    return false;
  if (const PhArchive *types = resultsOf(answer))
    for (const PhArchive &type : types->elements()) {
      const PhArchive *children = type.find("children");
      if (type.value("slug", "") != "model" || !children ||
          !children->isArray())
        continue;
      for (const PhArchive &said : children->elements())
        if (const std::string id = said.value("slug", "");
            !id.empty() && said.value("active", true))
          categories.push_back({id, said.value("name", id.c_str())});
    }
  phSortCategories(categories);
  return true;
}

bool PhBlendKit::search(const PhOnlineAssetQuery &query, std::stop_token stop,
                        PhOnlineAssetPage &page, std::string &error) {
  // "+" and ":" are the query's own: a word is not to add a condition.
  std::string words = query.words;
  std::ranges::replace_if(
      words, [](char c) { return c == '+' || c == ':'; }, ' ');
  const size_t size = std::clamp(query.limit, size_t{1}, kMostAtOnce);
  std::string license;
  if (query.license == kRoyaltyFree)
    license = "+license:royalty_free";
  else if (query.license == kCc0 || !query.withRestricted)
    license = "+license:cc_zero";
  std::string rest;
  if (!query.category.empty())
    rest += "+category_subtree:" + phUrlEncode(query.category);
  if (query.sort == PhOnlineAssetSort::Popular)
    rest += "+order:-downloads";
  else if (query.sort == PhOnlineAssetSort::Newest)
    rest += "+order:-created";
  const std::string path =
      std::format("/api/v1/search/?query={}+asset_type:model{}+is_free:true"
                  "+verification_status:validated+sexualizedContent:false{}"
                  "&page_size={}&page={}",
                  phUrlEncode(PhString::trim(words)), license, rest, size,
                  query.offset / size + 1);
  PhArchive answer;
  if (!phAskSite(_api, path, headers(), std::move(stop), answer, error))
    return false;
  const PhArchive *results = resultsOf(answer);
  if (!results) {
    error = std::format("{} did not answer as it should", _api);
    return false;
  }

  page.total = static_cast<size_t>(
      std::max<int64_t>(0, answer.value<int64_t>("count", 0)));
  page.next = query.offset + results->elements().size();
  for (const PhArchive &said : results->elements()) {
    PhOnlineAsset asset;
    asset.id = said.value("assetBaseId", "");
    // What the query asks for, seen to: the origin says it is so.
    const std::string license = said.value("license", "");
    const bool isRoyaltyFree = license == "royalty_free";
    if (asset.id.empty() ||
        !(license == "cc_zero" || (isRoyaltyFree && query.withRestricted)) ||
        !said.value("isFree", false) || !modelFile(said))
      continue;
    asset.name = said.value("displayName", "");
    if (asset.name.empty())
      asset.name = said.value("name", asset.id.c_str());
    asset.kind = PhOnlineAssetKind::Model;
    asset.description = said.value("description", "");
    asset.tags = phTextsOf(said["tags"]);
    asset.picture = said.value("thumbnailSmallUrl", "");
    asset.origin.provider = kName;
    asset.origin.id = asset.id;
    asset.origin.url =
        "https://www.blendkit.com/asset-gallery-detail/" + asset.id + "/";
    if (const PhArchive *author = said.find("author");
        author && author->isObject())
      if (std::string who = author->value("fullName", ""); !who.empty())
        asset.origin.authors = {std::move(who)};
    asset.origin.license = isRoyaltyFree ? kRoyaltyFree : kCc0;
    asset.origin.licenseUrl = kLicenses;
    asset.origin.isProtected = isRoyaltyFree;
    page.assets.push_back(std::move(asset));
  }
  return true;
}

bool PhBlendKit::variants(const PhOnlineAsset &asset, std::stop_token stop,
                          std::vector<PhOnlineAssetVariant> &variants,
                          std::string &error) {
  PhArchive answer;
  if (!phAskSite(_api,
                 "/api/v1/search/?query=asset_base_id:" + phUrlEncode(asset.id),
                 headers(), std::move(stop), answer, error))
    return false;
  const PhArchive *results = resultsOf(answer);
  const PhArchive *said = results && !results->elements().empty()
                              ? modelFile(results->elements().front())
                              : nullptr;
  PhOnlineAssetFile file;
  if (said) {
    file.url = said->value("downloadUrl", "");
    file.size = said->value<int64_t>("fileUploadSize", 0);
  }
  if (file.url.empty()) {
    error = std::format("{} has no files of {} that can be used here", kName,
                        asset.name);
    return false;
  }
  file.path = phAssetFileName(asset.name) + ".glb";
  PhOnlineAssetVariant variant;
  variant.name = "glTF";
  variant.main = file.path;
  variant.files.push_back(std::move(file));
  variants.push_back(std::move(variant));
  return true;
}

bool PhBlendKit::locate(PhOnlineAssetFile &file, std::stop_token stop,
                        std::string &error) {
  PhArchive answer;
  if (!phAskSite(_api, phSplitUrl(file.url).second + "?scene_uuid=" + _scene,
                 headers(), std::move(stop), answer, error))
    return false;
  file.url = answer.value("filePath", "");
  if (file.url.empty())
    error = std::format("{} did not say where {} is", kName, file.path);
  return !file.url.empty();
}
