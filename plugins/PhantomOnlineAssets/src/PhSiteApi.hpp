#pragma once

#include <asset/PhAssetSource.hpp>
#include <network/PhHttpClient.hpp>
#include <serialization/PhArchive.hpp>

#include <stop_token>
#include <string>
#include <vector>

// What the sites have in common: an HTTP API that answers in JSON.

// How this program names itself to a site; `other` in its place when it is
// not empty.
std::string phSiteUserAgent(const std::string &other);

// The JSON object or list at `path`, from the root, of the host `api`. False,
// with `error`, when there is none.
bool phAskSite(const std::string &api, const std::string &path,
               const PhHttpClient::Headers &headers, std::stop_token stop,
               PhArchive &answer, std::string &error);

// A list's texts; none of what is no list.
std::vector<std::string> phTextsOf(const PhArchive &list);

// In the order of their names, whatever case those are in.
void phSortCategories(std::vector<PhOnlineAssetCategory> &categories);
