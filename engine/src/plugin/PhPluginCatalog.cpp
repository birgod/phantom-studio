#include "plugin/PhPluginCatalog.hpp"

#include "core/PhVersion.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhTls.hpp"
#include "os/PhFilePath.hpp"
#include "plugin/PhPluginManifest.hpp"
#include "PhBuildStamp.hpp"

#include <algorithm>
#include <format>
#include <fstream>

#include <nlohmann/json.hpp>
#include <psa/crypto.h>

namespace fs = std::filesystem;

namespace {

PhHttpClient clientFor(const std::string &base, std::stop_token stop) {
  PhHttpClient client(base);
  client.setConnectionTimeout(15);
  client.setReadTimeout(60);
  client.setStopToken(std::move(stop));
  return client;
}

std::string hex(const uint8_t *bytes, size_t size) {
  static constexpr char digits[] = "0123456789abcdef";
  std::string out;
  out.reserve(size * 2);
  for (size_t i = 0; i < size; ++i) {
    out += digits[bytes[i] >> 4];
    out += digits[bytes[i] & 15];
  }
  return out;
}

std::string text(const nlohmann::json &object, const char *key) {
  const auto it = object.find(key);
  return it != object.end() && it->is_string() ? it->get<std::string>()
                                               : std::string();
}

} // namespace

std::string phPluginIndexUrl() { return PH_PLUGIN_INDEX_URL; }

PhPluginCatalog phFetchPluginCatalog(const std::string &url,
                                     std::stop_token stop) {
  PhPluginCatalog catalog;
  catalog.url = url.empty() ? phPluginIndexUrl() : url;
  const auto [base, path] = phSplitUrl(catalog.url);
  PhHttpClient client = clientFor(base, std::move(stop));
  const PhHttpClient::Response response = client.get(path);
  if (!response.ok()) {
    catalog.message =
        response.status == 0
            ? std::format("cannot reach {}: {}", catalog.url, response.error)
        : response.status == 404
            ? std::format("no plugins are released for {} ({})",
                          PhVersion::version(), catalog.url)
            : std::format("{} answered {}", catalog.url, response.status);
    return catalog;
  }

  const auto index = nlohmann::json::parse(response.body, nullptr, false);
  if (!index.is_object() || !index.contains("plugins") ||
      !index["plugins"].is_array()) {
    catalog.message = std::format("{} is not a plugin list", catalog.url);
    return catalog;
  }

  const std::string platform = PhPluginManifest::platformTag();
  for (const auto &entry : index["plugins"]) {
    if (!entry.is_object() || !entry.contains("platforms"))
      continue;
    const auto &platforms = entry["platforms"];
    if (!platforms.is_array() || std::find(platforms.begin(), platforms.end(),
                                           platform) == platforms.end())
      continue;
    PhPluginOffer offer;
    offer.id = text(entry, "id");
    offer.name = text(entry, "name");
    offer.version = text(entry, "version");
    offer.description = text(entry, "description");
    offer.category = text(entry, "category");
    offer.url = text(entry, "url");
    offer.sha256 = text(entry, "sha256");
    if (const auto size = entry.find("size");
        size != entry.end() && size->is_number_integer())
      offer.size = size->get<int64_t>();
    if (offer.id.empty() || offer.url.empty() || offer.sha256.empty())
      continue;
    catalog.plugins.push_back(std::move(offer));
  }
  std::ranges::sort(catalog.plugins, {}, &PhPluginOffer::name);

  // A nightly's plugins are built against that night's engine; the version
  // says nothing about which night. The commit does.
  const std::string commit = text(index, "commit");
  const std::string ours = PhVersion::commit();
  if (!commit.empty() && ours != "unknown" && !commit.starts_with(ours)) {
    catalog.sameBuild = false;
    catalog.message =
        std::format("These plugins were built from {}, and this application "
                    "from {}: update the application before installing them.",
                    commit.substr(0, ours.size()), ours);
  }
  catalog.succeeded = true;
  return catalog;
}

fs::path
phDownloadPluginOffer(const PhPluginOffer &offer, const fs::path &folder,
                      std::string &error,
                      const std::function<bool(int64_t, int64_t)> &progress,
                      std::stop_token stop) {
  if (!phTlsInitialize()) {
    error = "the cryptography library did not start";
    return {};
  }
  std::error_code fsError;
  fs::create_directories(folder, fsError);
  const fs::path file =
      folder / PhFilePath::fromUtf8(offer.id + ".phplugin.part");
  std::ofstream out(file, std::ios::binary | std::ios::trunc);
  if (!out) {
    error = std::format("cannot write {}", PhFilePath::toUtf8(file));
    return {};
  }

  psa_hash_operation_t hash = PSA_HASH_OPERATION_INIT;
  psa_hash_setup(&hash, PSA_ALG_SHA_256);
  int64_t received = 0;
  bool stopped = false;
  const auto [base, path] = phSplitUrl(offer.url);
  PhHttpClient client = clientFor(base, std::move(stop));
  const int status = client.getStream(path, [&](const char *data, size_t size) {
    out.write(data, static_cast<std::streamsize>(size));
    psa_hash_update(&hash, reinterpret_cast<const uint8_t *>(data), size);
    received += static_cast<int64_t>(size);
    if (progress && !progress(received, offer.size)) {
      stopped = true;
      return false;
    }
    return static_cast<bool>(out);
  });
  out.close();

  uint8_t digest[PSA_HASH_MAX_SIZE] = {};
  size_t digestSize = 0;
  psa_hash_finish(&hash, digest, sizeof(digest), &digestSize);
  const auto fail = [&](std::string why) {
    error = std::move(why);
    fs::remove(file, fsError);
    return fs::path();
  };
  if (stopped || client.cancelled())
    return fail("stopped");
  if (status < 200 || status >= 300)
    return fail(status == 0 ? std::format("cannot reach {}", offer.url)
                            : std::format("{} answered {}", offer.url, status));
  if (offer.size > 0 && received != offer.size)
    return fail(std::format("{} came {} bytes long, not {}", offer.url,
                            received, offer.size));
  if (hex(digest, digestSize) != offer.sha256)
    return fail(
        std::format("{} is not the file the list names (SHA-256)", offer.url));

  const fs::path finished =
      folder / PhFilePath::fromUtf8(offer.id + ".phplugin");
  fs::rename(file, finished, fsError);
  if (fsError)
    return fail(std::format("cannot keep {}: {}", PhFilePath::toUtf8(finished),
                            fsError.message()));
  return finished;
}
