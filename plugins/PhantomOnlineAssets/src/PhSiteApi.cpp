#include "PhSiteApi.hpp"

#include <core/PhString.hpp>
#include <core/PhVersion.hpp>

#include <algorithm>
#include <format>
#include <utility>

std::string phSiteUserAgent(const std::string &other) {
  return other.empty() ? "PhantomStudio/" + PhVersion::version() : other;
}

bool phAskSite(const std::string &api, const std::string &path,
               const PhHttpClient::Headers &headers, std::stop_token stop,
               PhArchive &answer, std::string &error) {
  PhHttpClient client(api);
  client.setConnectionTimeout(15);
  client.setReadTimeout(60);
  client.setRetryPolicy({.retries = 2});
  client.setStopToken(std::move(stop));
  const PhHttpClient::Response response = client.get(path, headers);
  if (!response.ok()) {
    error = client.cancelled() ? "stopped"
            : response.status == 0
                ? std::format("cannot reach {}: {}", api, response.error)
                : std::format("{}{} answered {}", api, path, response.status);
    return false;
  }
  bool isJson = false;
  answer = PhArchive::fromJson(response.body, &isJson);
  if (!isJson || !(answer.isObject() || answer.isArray())) {
    error = std::format("{}{} did not answer as it should", api, path);
    return false;
  }
  return true;
}

std::vector<std::string> phTextsOf(const PhArchive &list) {
  std::vector<std::string> texts;
  if (list.isArray())
    for (const PhArchive &each : list.elements())
      if (each.isString())
        texts.push_back(each.asString());
  return texts;
}

void phSortCategories(std::vector<PhOnlineAssetCategory> &categories) {
  std::ranges::sort(categories, {}, [](const PhOnlineAssetCategory &each) {
    return PhString::toLower(each.name);
  });
}
