#include "PhPolyHaven.hpp"

#include <core/PhLog.hpp>
#include <core/PhString.hpp>
#include <network/PhUrl.hpp>
#include "PhSiteApi.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <format>
#include <optional>
#include <set>
#include <string_view>
#include <utility>

namespace {

// The API's "type".
std::optional<PhOnlineAssetKind> kindOf(int64_t type) {
  switch (type) {
  case 0:
    return PhOnlineAssetKind::Environment;
  case 1:
    return PhOnlineAssetKind::Material;
  case 2:
    return PhOnlineAssetKind::Model;
  default:
    return std::nullopt;
  }
}

// The pictures are offered as WebP, which not everything that shows them
// reads.
std::string asPng(std::string url) {
  constexpr std::string_view webp = "format=webp";
  if (const size_t at = url.find(webp); at != std::string::npos)
    url.replace(at, webp.size(), "format=png");
  return url;
}

PhOnlineAssetFile fileOf(const PhArchive &said, std::string path) {
  return {std::move(path), said.value("url", ""),
          said.value<int64_t>("size", 0), said.value("md5", "")};
}

// The name a file has at the end of its address.
std::string nameInUrl(const std::string &url) {
  const std::string path = url.substr(0, url.find_first_of("?#"));
  return phUrlDecode(path.substr(path.rfind('/') + 1));
}

// "collection: the_shed": "Collection: The Shed".
std::string titleOf(std::string id) {
  bool isStart = true;
  for (char &c : id) {
    if (c == '_')
      c = ' ';
    if (isStart && c >= 'a' && c <= 'z')
      c = static_cast<char>(c - 'a' + 'A');
    isStart = c == ' ' || c == '-';
  }
  return id;
}

// The first of these formats a size of something comes in.
const PhArchive *formatOf(const PhArchive &size,
                          std::initializer_list<const char *> formats) {
  for (const char *format : formats)
    if (const PhArchive *found = size.find(format);
        found && !found->value("url", "").empty())
      return found;
  return nullptr;
}

} // namespace

PhPolyHaven::PhPolyHaven(std::string api, std::string userAgent,
                         std::chrono::seconds listAge)
    : _api(std::move(api)), _userAgent(phSiteUserAgent(userAgent)),
      _listAge(listAge) {}

std::vector<PhOnlineAssetKind> PhPolyHaven::kinds() const {
  return {PhOnlineAssetKind::Model, PhOnlineAssetKind::Material,
          PhOnlineAssetKind::Environment};
}

PhHttpClient::Headers PhPolyHaven::headers() const {
  return {{"User-Agent", _userAgent}};
}

bool PhPolyHaven::readList(std::stop_token stop, std::string &error) {
  const auto now = std::chrono::steady_clock::now();
  if (!_list.empty() && now - _readAt < _listAge)
    return true;
  PhArchive answer;
  if (!phAskSite(_api, "/assets", headers(), std::move(stop), answer, error)) {
    if (_list.empty() || error == "stopped")
      return false;
    // An old list is better than none.
    PH_LOG_WARN("{}: {}", kName, error);
    error.clear();
    return true;
  }

  std::vector<Listed> list;
  for (const auto &[id, said] : answer.members()) {
    const auto kind = kindOf(said.value<int64_t>("type", -1));
    if (!kind)
      continue;
    Listed each;
    PhOnlineAsset &asset = each.asset;
    asset.id = id;
    asset.name = said.value("name", id.c_str());
    asset.kind = *kind;
    asset.description = said.value("description", "");
    asset.tags = phTextsOf(said["tags"]);
    asset.picture = asPng(said.value("thumbnail_url", ""));
    asset.origin.provider = kName;
    asset.origin.id = id;
    asset.origin.url = "https://polyhaven.com/a/" + phUrlEncode(id);
    asset.origin.license = "CC0-1.0";
    asset.origin.licenseUrl = "https://polyhaven.com/license";
    if (const PhArchive *authors = said.find("authors");
        authors && authors->isObject())
      for (const auto &author : authors->members())
        asset.origin.authors.push_back(author.first);
    each.name = PhString::toLower(asset.name);
    each.text = asset.name + "\n" + said.value("category", "");
    for (const std::string &tag : asset.tags)
      each.text += "\n" + tag;
    each.categories = phTextsOf(said["categories"]);
    for (const std::string &category : each.categories)
      each.text += "\n" + category;
    each.text = PhString::toLower(each.text);
    each.downloads = said.value<int64_t>("download_count", 0);
    each.published = said.value<int64_t>("date_published", 0);
    list.push_back(std::move(each));
  }
  std::ranges::stable_sort(list, std::ranges::greater{}, &Listed::downloads);
  _list = std::move(list);
  _readAt = now;
  return true;
}

bool PhPolyHaven::categories(std::optional<PhOnlineAssetKind> kind,
                             std::stop_token stop,
                             std::vector<PhOnlineAssetCategory> &categories,
                             std::string &error) {
  std::lock_guard lock(_mutex);
  if (!readList(std::move(stop), error))
    return false;
  std::set<std::string> ids;
  for (const Listed &each : _list)
    if (!kind || each.asset.kind == *kind)
      ids.insert(each.categories.begin(), each.categories.end());
  for (const std::string &id : ids)
    categories.push_back({id, titleOf(id)});
  phSortCategories(categories);
  return true;
}

bool PhPolyHaven::search(const PhOnlineAssetQuery &query, std::stop_token stop,
                         PhOnlineAssetPage &page, std::string &error) {
  std::lock_guard lock(_mutex);
  if (!readList(std::move(stop), error))
    return false;
  const std::string wanted = PhString::toLower(query.words);
  const std::vector<std::string_view> words = PhString::split(wanted, ' ');
  // One that is called so comes before one that only has to do with it.
  std::vector<const Listed *> called;
  std::vector<const Listed *> others;
  for (const Listed &each : _list) {
    if (query.kind && each.asset.kind != *query.kind)
      continue;
    if (!query.category.empty() &&
        std::ranges::count(each.categories, query.category) == 0)
      continue;
    const auto isIn = [&](const std::string &text) {
      return std::ranges::all_of(words, [&](std::string_view word) {
        return text.find(word) != std::string::npos;
      });
    };
    if (isIn(each.name))
      called.push_back(&each);
    else if (isIn(each.text))
      others.push_back(&each);
  }
  called.insert(called.end(), others.begin(), others.end());
  switch (query.sort.value_or(PhOnlineAssetSort::Relevance)) {
  case PhOnlineAssetSort::Relevance:
    break;
  case PhOnlineAssetSort::Popular:
    std::ranges::stable_sort(called, std::ranges::greater{},
                             &Listed::downloads);
    break;
  case PhOnlineAssetSort::Newest:
    std::ranges::stable_sort(called, std::ranges::greater{},
                             &Listed::published);
    break;
  case PhOnlineAssetSort::Name:
    std::ranges::stable_sort(called, {}, &Listed::name);
    break;
  }
  page.total = called.size();
  for (size_t i = query.offset;
       i < called.size() && page.assets.size() < query.limit; ++i)
    page.assets.push_back(called[i]->asset);
  return true;
}

bool PhPolyHaven::variants(const PhOnlineAsset &asset, std::stop_token stop,
                           std::vector<PhOnlineAssetVariant> &variants,
                           std::string &error) {
  PhArchive files;
  if (!phAskSite(_api, "/files/" + phUrlEncode(asset.id), headers(),
                 std::move(stop), files, error))
    return false;

  switch (asset.kind) {
  case PhOnlineAssetKind::Environment:
    if (const PhArchive *sizes = files.find("hdri"); sizes && sizes->isObject())
      for (const auto &[size, formats] : sizes->members())
        if (const PhArchive *said = formatOf(formats, {"hdr", "exr"})) {
          const std::string name = nameInUrl(said->value("url", ""));
          variants.push_back({size, {fileOf(*said, name)}, name, {}});
        }
    break;

  case PhOnlineAssetKind::Model:
    if (const PhArchive *sizes = files.find("gltf"); sizes && sizes->isObject())
      for (const auto &[size, formats] : sizes->members())
        if (const PhArchive *said = formatOf(formats, {"gltf"})) {
          const std::string name = nameInUrl(said->value("url", ""));
          PhOnlineAssetVariant variant{size, {fileOf(*said, name)}, name, {}};
          if (const PhArchive *beside = said->find("include");
              beside && beside->isObject())
            for (const auto &[path, file] : beside->members())
              variant.files.push_back(fileOf(file, path));
          variants.push_back(std::move(variant));
        }
    break;

  case PhOnlineAssetKind::Material: {
    // "arm" is occlusion, roughness and metalness, in red, green and blue.
    constexpr std::array<std::pair<const char *, PhOnlineAssetMap>, 4> maps = {
        {{"Diffuse", PhOnlineAssetMap::BaseColor},
         {"nor_gl", PhOnlineAssetMap::Normal},
         {"arm", PhOnlineAssetMap::MetalnessRoughness},
         {"arm", PhOnlineAssetMap::Occlusion}}};
    for (const auto &[key, map] : maps) {
      const PhArchive *sizes = files.find(key);
      if (!sizes || !sizes->isObject())
        continue;
      for (const auto &[size, formats] : sizes->members()) {
        const PhArchive *said = formatOf(formats, {"jpg", "png"});
        if (!said)
          continue;
        auto variant =
            std::ranges::find(variants, size, &PhOnlineAssetVariant::name);
        if (variant == variants.end())
          variant = variants.insert(variants.end(), {size, {}, {}, {}});
        const std::string name = nameInUrl(said->value("url", ""));
        if (std::ranges::find(variant->files, name, &PhOnlineAssetFile::path) ==
            variant->files.end())
          variant->files.push_back(fileOf(*said, name));
        variant->maps[map] = name;
      }
    }
    break;
  }
  }

  if (variants.empty()) {
    error = std::format("{} has no files of {} that can be used here", kName,
                        asset.name);
    return false;
  }
  // "2k" before "16k".
  std::ranges::stable_sort(variants, {}, [](const PhOnlineAssetVariant &each) {
    return std::atoi(each.name.c_str());
  });
  return true;
}
