#include "PhSketchfab.hpp"

#include <core/PhString.hpp>
#include <network/PhUrl.hpp>
#include "PhOnlineAssetsSettings.hpp"
#include "PhSiteApi.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <format>
#include <utility>

namespace {

struct License {
  const char *label; // as a search says it
  const char *slug;  // as one asks for it
  const char *id;    // SPDX's
  const char *name;
  const char *url;
  bool isNonCommercial = false;
};
// Left out: those that allow no changes, and the site's own.
constexpr std::array<License, 5> kLicenses = {
    {{"CC0 Public Domain", "cc0", "CC0-1.0", "CC0",
      "https://creativecommons.org/publicdomain/zero/1.0/"},
     {"CC Attribution", "by", "CC-BY-4.0", "CC BY",
      "https://creativecommons.org/licenses/by/4.0/"},
     {"CC Attribution-ShareAlike", "by-sa", "CC-BY-SA-4.0", "CC BY-SA",
      "https://creativecommons.org/licenses/by-sa/4.0/"},
     {"CC Attribution-NonCommercial", "by-nc", "CC-BY-NC-4.0", "CC BY-NC",
      "https://creativecommons.org/licenses/by-nc/4.0/", true},
     {"CC Attribution-NonCommercial-ShareAlike", "by-nc-sa", "CC-BY-NC-SA-4.0",
      "CC BY-NC-SA", "https://creativecommons.org/licenses/by-nc-sa/4.0/",
      true}}};

// The API gives 24 in one answer, and some of them are passed over: it is asked
// this often at most to fill a page.
constexpr int kMostAnswers = 3;

// A picture as wide as a tile, or the next one there is.
std::string pictureOf(const PhArchive &thumbnails) {
  std::string best;
  int64_t width = 0;
  if (const PhArchive *images = thumbnails.find("images");
      images && images->isArray())
    for (const PhArchive &image : images->elements()) {
      const int64_t own = image.value<int64_t>("width", 0);
      if (best.empty() || std::abs(own - 256) < std::abs(width - 256)) {
        best = image.value("url", "");
        width = own;
      }
    }
  return best;
}

} // namespace

PhSketchfab::PhSketchfab(std::string api, std::string userAgent,
                         std::string token)
    : _api(std::move(api)), _userAgent(phSiteUserAgent(userAgent)),
      _token(std::move(token)) {}

PhRestrictedLicense PhSketchfab::restrictedLicense() const {
  return {
      .name = "Creative Commons NonCommercial",
      .version = "4.0",
      .url = "https://creativecommons.org/licenses/by-nc/4.0/legalcode.en",
      .terms =
          "You may use these models, changed or not, if you name the author, "
          "the model's page and the licence.\n"
          "You may not use them in work that is mainly for commercial "
          "advantage or payment, such as work for a client or an application "
          "that is sold. For that, ask the author.\n"
          "Under the ones that are ShareAlike too, what you make of a model is "
          "to be under the same licence.",
      .isNonCommercial = true};
}

std::vector<PhOnlineAssetLicense> PhSketchfab::licenses() const {
  std::vector<PhOnlineAssetLicense> licenses;
  for (const License &each : kLicenses)
    licenses.push_back({each.id, each.name, each.isNonCommercial});
  return licenses;
}

PhHttpClient::Headers PhSketchfab::headers() const {
  return {{"User-Agent", _userAgent}};
}

bool PhSketchfab::categories(std::optional<PhOnlineAssetKind>,
                             std::stop_token stop,
                             std::vector<PhOnlineAssetCategory> &categories,
                             std::string &error) {
  PhArchive answer;
  if (!phAskSite(_api, "/v3/categories", headers(), std::move(stop), answer,
                 error))
    return false;
  if (const PhArchive *results = answer.find("results");
      results && results->isArray())
    for (const PhArchive &said : results->elements())
      if (const std::string id = said.value("slug", ""); !id.empty())
        categories.push_back({id, said.value("name", id.c_str())});
  phSortCategories(categories);
  return true;
}

bool PhSketchfab::search(const PhOnlineAssetQuery &query, std::stop_token stop,
                         PhOnlineAssetPage &page, std::string &error) {
  std::string path = "/v3/search?type=models&downloadable=true";
  if (!query.words.empty())
    path += "&q=" + phUrlEncode(query.words);
  if (query.sort == PhOnlineAssetSort::Newest)
    path += "&sort_by=-publishedAt";
  else if (query.sort == PhOnlineAssetSort::Popular || query.words.empty())
    path += "&sort_by=-likeCount";
  if (!query.category.empty())
    path += "&categories=" + phUrlEncode(query.category);
  // It takes one licence or none: the others are passed over below.
  if (const auto license =
          std::ranges::find(kLicenses, query.license, &License::id);
      license != kLicenses.end())
    path += std::string("&license=") + license->slug;
  page.next = query.offset;
  for (int answers = 0; answers < kMostAnswers; ++answers) {
    if (!addAnswer(path, query.withRestricted, stop, page, error))
      return false;
    if (page.next == 0 || page.assets.size() >= query.limit)
      break;
  }
  return true;
}

bool PhSketchfab::addAnswer(const std::string &path, bool withRestricted,
                            const std::stop_token &stop,
                            PhOnlineAssetPage &page, std::string &error) {
  PhArchive answer;
  if (!phAskSite(_api,
                 page.next == 0 ? path
                                : std::format("{}&cursor={}", path, page.next),
                 headers(), stop, answer, error))
    return false;
  const PhArchive *results = answer.find("results");
  if (!results || !results->isArray()) {
    error = std::format("{} did not answer as it should", _api);
    return false;
  }

  // Its cursors are offsets, as text.
  page.next = 0;
  if (const PhArchive *cursors = answer.find("cursors");
      cursors && cursors->isObject()) {
    const std::string next = cursors->value("next", "");
    std::from_chars(next.data(), next.data() + next.size(), page.next);
  }
  for (const PhArchive &said : results->elements()) {
    PhOnlineAsset asset;
    asset.id = said.value("uid", "");
    const std::string label = said["license"].value("label", "");
    const auto license = std::ranges::find(kLicenses, label, &License::label);
    const int64_t size = said["archives"]["gltf"].value<int64_t>("size", 0);
    if (asset.id.empty() || license == kLicenses.end() ||
        (license->isNonCommercial && !withRestricted) || size <= 0 ||
        said.value("isAgeRestricted", false))
      continue;
    asset.name = said.value("name", asset.id.c_str());
    asset.kind = PhOnlineAssetKind::Model;
    asset.description = said.value("description", "");
    if (const PhArchive *tags = said.find("tags"); tags && tags->isArray())
      for (const PhArchive &tag : tags->elements())
        asset.tags.push_back(tag.value("name", ""));
    asset.picture = pictureOf(said["thumbnails"]);
    asset.origin.provider = kName;
    asset.origin.id = asset.id;
    asset.origin.url = said.value(
        "viewerUrl", ("https://sketchfab.com/3d-models/" + asset.id).c_str());
    const PhArchive &user = said["user"];
    std::string author = user.value("displayName", "");
    if (author.empty())
      author = user.value("username", "");
    if (!author.empty())
      asset.origin.authors = {std::move(author)};
    asset.origin.license = license->id;
    asset.origin.licenseUrl = license->url;
    asset.origin.isNonCommercial = license->isNonCommercial;
    {
      std::lock_guard lock(_mutex);
      _sizes[asset.id] = size;
    }
    page.assets.push_back(std::move(asset));
  }
  return true;
}

bool PhSketchfab::variants(const PhOnlineAsset &asset, std::stop_token,
                           std::vector<PhOnlineAssetVariant> &variants,
                           std::string &) {
  PhOnlineAssetFile file;
  file.path = asset.id + ".zip";
  file.url = _api + "/v3/models/" + phUrlEncode(asset.id) + "/download";
  file.isArchive = true;
  {
    std::lock_guard lock(_mutex);
    if (const auto found = _sizes.find(asset.id); found != _sizes.end())
      file.size = found->second;
  }
  PhOnlineAssetVariant variant;
  variant.name = "glTF";
  variant.main = "scene.gltf";
  variant.files.push_back(std::move(file));
  variants.push_back(std::move(variant));
  return true;
}

bool PhSketchfab::locate(PhOnlineAssetFile &file, std::stop_token stop,
                         std::string &error) {
  const std::string token = _token.empty() ? phSketchfabToken() : _token;
  if (token.empty()) {
    error = std::format(
        "{} gives models only to who has an account there: copy your API token "
        "from https://sketchfab.com/settings/password into Settings > Online "
        "Assets",
        kName);
    return false;
  }
  // To the site's API alone: what fetches the files does not know the token.
  PhHttpClient::Headers signedIn = headers();
  signedIn.emplace_back("Authorization", "Token " + token);
  PhArchive answer;
  if (!phAskSite(_api, phSplitUrl(file.url).second, signedIn, std::move(stop),
                 answer, error)) {
    if (error.ends_with("answered 401"))
      error = std::format(
          "{} does not know the API token in Settings > Online Assets", kName);
    return false;
  }
  const PhArchive &gltf = std::as_const(answer)["gltf"];
  file.url = gltf.value("url", "");
  file.size = gltf.value<int64_t>("size", 0);
  if (file.url.empty())
    error = std::format("{} has no glTF file of this model", kName);
  return !file.url.empty();
}

void PhSketchfab::unpacked(PhOnlineAssetVariant &variant) const {
  std::string main;
  std::erase_if(variant.files, [&](const PhOnlineAssetFile &file) {
    const std::string path = PhString::toLower(file.path);
    if (path.ends_with(".gltf") && (main.empty() || file.path == variant.main))
      main = file.path;
    return path.ends_with(".txt"); // the licence, which the origin has
  });
  if (main.empty())
    variant.files.clear();
  variant.main = main;
}
