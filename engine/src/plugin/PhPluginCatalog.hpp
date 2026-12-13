#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <vector>

// The plugins released with this build, as the release's plugins.json lists
// them (tools/ci/release.py writes it beside the .phplugin files).

// One plugin that can be downloaded for this platform.
struct PH_API PhPluginOffer {
  std::string id;
  std::string name;
  std::string version;
  std::string description;
  std::string category;
  std::string url;
  std::string sha256;
  int64_t size = 0;
};

struct PH_API PhPluginCatalog {
  bool succeeded = false;
  // Where it was read from.
  std::string url;
  // Why it could not be read; or, read, what to know before installing.
  std::string message;
  // False when the plugins were built from another commit than this build
  // (a nightly that has moved on): they may not load into it.
  bool sameBuild = true;
  std::vector<PhPluginOffer> plugins;
};

// The list this build's release has (PH_PLUGIN_INDEX_URL).
PH_API std::string phPluginIndexUrl();

// Reads the list, keeping what has a binary for this platform. Blocking, and
// on any thread: it is only the network.
PH_API PhPluginCatalog phFetchPluginCatalog(const std::string &url = {},
                                            std::stop_token stop = {});

// Downloads an offer into `folder` and checks its size and SHA-256; returns
// the file, or nothing with `error` saying why. Blocking, on any thread.
// `progress` hears (received, total) and stops the download by returning
// false.
PH_API std::filesystem::path phDownloadPluginOffer(
    const PhPluginOffer &offer, const std::filesystem::path &folder,
    std::string &error,
    const std::function<bool(int64_t, int64_t)> &progress = {},
    std::stop_token stop = {});
