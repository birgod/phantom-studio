#include "PhAmbientCg.hpp"

#include <core/PhString.hpp>
#include <network/PhUrl.hpp>
#include "PhSiteApi.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <format>
#include <optional>
#include <string_view>
#include <utility>

namespace {

struct Kind {
  PhOnlineAssetKind kind;
  const char *type; // as the API calls it
};
constexpr std::array<Kind, 3> kKinds = {
    {{PhOnlineAssetKind::Model, "3d-model"},
     {PhOnlineAssetKind::Material, "material"},
     {PhOnlineAssetKind::Environment, "hdri"}}};

// What a map's file is called at the end. Beside these there are files for
// other programs, the normals as DirectX has them, the displacement and a
// picture of the whole.
constexpr std::array<std::pair<std::string_view, PhOnlineAssetMap>, 7> kMaps = {
    {{"color", PhOnlineAssetMap::BaseColor},
     {"normalgl", PhOnlineAssetMap::Normal},
     {"roughness", PhOnlineAssetMap::Roughness},
     {"metalness", PhOnlineAssetMap::Metalness},
     {"ambientocclusion", PhOnlineAssetMap::Occlusion},
     {"emission", PhOnlineAssetMap::Emission},
     {"opacity", PhOnlineAssetMap::Opacity}}};

// The API gives no more in one answer.
constexpr size_t kMostAtOnce = 500;

// "2K-JPG", "8K", "SQ-1K-PNG": the size, how fine a model's mesh is, and how
// its pictures are packed.
struct Size {
  int thousands = 0;
  std::string mesh;
  bool isPng = false;

  std::string name() const {
    return std::format("{}k{}{}", thousands, mesh.empty() ? "" : " " + mesh,
                       isPng ? " PNG" : "");
  }
};

std::optional<Size> sizeOf(const std::string &attributes) {
  Size size;
  for (const std::string_view part : PhString::split(attributes, '-')) {
    if (part == "PNG")
      size.isPng = true;
    else if (part == "LQ" || part == "SQ" || part == "HQ")
      size.mesh = part;
    else if (part.size() > 1 && part.back() == 'K' &&
             part.find_first_not_of("0123456789") == part.size() - 1)
      size.thousands = std::atoi(std::string(part).c_str());
    else if (part != "JPG")
      return std::nullopt; // an animated one, and what may come yet
  }
  return size.thousands > 0 ? std::optional(size) : std::nullopt;
}

// "Bricks_1K-JPG_NormalGL.jpg": "normalgl" and "jpg".
std::pair<std::string, std::string> endsOf(const std::string &path) {
  const std::string lower = PhString::toLower(path);
  const size_t dot = lower.rfind('.');
  if (dot == std::string::npos)
    return {};
  const std::string stem = lower.substr(0, dot);
  return {stem.substr(stem.find_last_of("_/") + 1), lower.substr(dot + 1)};
}

} // namespace

PhAmbientCg::PhAmbientCg(std::string api, std::string userAgent)
    : _api(std::move(api)), _userAgent(phSiteUserAgent(userAgent)) {}

std::vector<PhOnlineAssetKind> PhAmbientCg::kinds() const {
  std::vector<PhOnlineAssetKind> kinds;
  for (const Kind &each : kKinds)
    kinds.push_back(each.kind);
  return kinds;
}

PhHttpClient::Headers PhAmbientCg::headers() const {
  return {{"User-Agent", _userAgent}};
}

bool PhAmbientCg::categories(std::optional<PhOnlineAssetKind> kind,
                             std::stop_token stop,
                             std::vector<PhOnlineAssetCategory> &categories,
                             std::string &error) {
  PhArchive answer;
  if (!phAskSite(_api, "/api/v3/categories", headers(), std::move(stop), answer,
                 error))
    return false;
  if (!answer.isArray()) {
    error = std::format("{} did not answer as it should", _api);
    return false;
  }
  for (const PhArchive &said : answer.elements()) {
    const std::string type = said.value("type", "");
    const std::string id = said.value("id", "");
    const auto of = std::ranges::find(kKinds, type, &Kind::type);
    if (of != kKinds.end() && (!kind || of->kind == *kind) && !id.empty())
      categories.push_back({id, said.value("title", id.c_str())});
  }
  phSortCategories(categories);
  return true;
}

bool PhAmbientCg::search(const PhOnlineAssetQuery &query, std::stop_token stop,
                         PhOnlineAssetPage &page, std::string &error) {
  std::string types;
  for (const Kind &each : kKinds)
    if (!query.kind || *query.kind == each.kind)
      types += (types.empty() ? "" : ",") + std::string(each.type);
  std::string path = std::format(
      "/api/v3/assets?type={}&q={}&sort={}&limit={}&offset={}"
      "&include=type,title,url,tags,thumbnails",
      types, phUrlEncode(query.words),
      query.sort == PhOnlineAssetSort::Newest ? "latest"
      : query.sort == PhOnlineAssetSort::Name ? "alphabet"
                                              : "popular",
      std::clamp(query.limit, size_t{1}, kMostAtOnce), query.offset);
  if (!query.category.empty())
    path += "&category=" + phUrlEncode(query.category);
  PhArchive answer;
  if (!phAskSite(_api, path, headers(), std::move(stop), answer, error))
    return false;

  page.total = static_cast<size_t>(
      std::max<int64_t>(0, answer.value<int64_t>("totalResults", 0)));
  const PhArchive *assets = answer.find("assets");
  if (!assets || !assets->isArray()) {
    error = std::format("{} did not answer as it should", _api);
    return false;
  }
  for (const PhArchive &said : assets->elements()) {
    const std::string type = said.value("type", "");
    const auto kind = std::ranges::find(kKinds, type, &Kind::type);
    PhOnlineAsset asset;
    asset.id = said.value("id", "");
    if (kind == kKinds.end() || asset.id.empty())
      continue;
    asset.name = said.value("title", asset.id.c_str());
    asset.kind = kind->kind;
    asset.tags = phTextsOf(said["tags"]);
    if (const PhArchive *pictures = said.find("thumbnails");
        pictures && pictures->isObject())
      asset.picture = pictures->value("256-JPG-242424", "");
    asset.origin.provider = kName;
    asset.origin.id = asset.id;
    asset.origin.url =
        said.value("url", ("https://ambientcg.com/a/" + asset.id).c_str());
    asset.origin.license = "CC0-1.0";
    asset.origin.licenseUrl = "https://docs.ambientcg.com/license/";
    page.assets.push_back(std::move(asset));
  }
  return true;
}

bool PhAmbientCg::variants(const PhOnlineAsset &asset, std::stop_token stop,
                           std::vector<PhOnlineAssetVariant> &variants,
                           std::string &error) {
  PhArchive answer;
  if (!phAskSite(_api,
                 "/api/v3/assets?id=" + phUrlEncode(asset.id) +
                     "&include=downloads",
                 headers(), std::move(stop), answer, error))
    return false;
  const PhArchive *assets = answer.find("assets");
  const PhArchive *downloads =
      assets && assets->isArray() && !assets->elements().empty()
          ? assets->elements().front().find("downloads")
          : nullptr;
  if (downloads && downloads->isArray())
    for (const PhArchive &said : downloads->elements()) {
      const std::string attributes = said.value("attributes", "");
      const auto size = sizeOf(attributes);
      const bool isModel = asset.kind == PhOnlineAssetKind::Model;
      // A model is offered in enough sizes without the PNG ones.
      if (!size || (isModel && size->isPng) ||
          said.value("extension", "") != "zip")
        continue;
      const std::string stem = asset.id + "_" + attributes;
      PhOnlineAssetVariant variant;
      variant.name = size->name();
      PhOnlineAssetFile file;
      file.path = stem + ".zip";
      file.url = said.value("url", "");
      file.size = said.value<int64_t>("size", 0);
      file.isArchive = true;
      variant.files.push_back(std::move(file));
      if (isModel)
        variant.main = stem + ".obj";
      else if (asset.kind == PhOnlineAssetKind::Environment)
        variant.main = stem + "_HDR.exr";
      variants.push_back(std::move(variant));
    }
  if (variants.empty()) {
    error = std::format("{} has no files of {} that can be used here", kName,
                        asset.name);
    return false;
  }
  // "2k" before "16k", and each before its PNG.
  std::ranges::stable_sort(variants, {}, [](const PhOnlineAssetVariant &each) {
    return std::atoi(each.name.c_str());
  });
  return true;
}

void PhAmbientCg::unpacked(PhOnlineAssetVariant &variant) const {
  const std::string wanted = endsOf(variant.main).second;
  std::string main;
  std::erase_if(variant.files, [&](const PhOnlineAssetFile &file) {
    const auto [what, extension] = endsOf(file.path);
    if (!wanted.empty() && extension == wanted) {
      // The one it is said to be, should there be more.
      if (main.empty() || file.path == variant.main)
        main = file.path;
      return false;
    }
    if (wanted == "exr")
      return true;
    if (wanted == "obj" && extension == "mtl")
      return false;
    const auto map = std::ranges::find_if(
        kMaps, [&](const auto &each) { return what == each.first; });
    if (map == kMaps.end() || (extension != "jpg" && extension != "png"))
      return true;
    if (wanted.empty()) {
      variant.maps[map->second] = file.path;
      return false;
    }
    // What an .obj's material takes.
    return map->second != PhOnlineAssetMap::BaseColor &&
           map->second != PhOnlineAssetMap::Normal;
  });
  if (!wanted.empty() && main.empty())
    variant.files.clear(); // the pictures alone are no model
  variant.main = main;
}
