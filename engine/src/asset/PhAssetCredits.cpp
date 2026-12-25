#include "asset/PhAssetCredits.hpp"

#include "asset/PhAsset.hpp"
#include "os/PhFilePath.hpp"

#include <format>
#include <map>
#include <system_error>
#include <utility>

namespace fs = std::filesystem;

std::string phAssetCredits(const fs::path &folder) {
  // Every file of a model says the same, and it may be there in two sizes.
  std::map<std::pair<std::string, std::string>, PhAssetOrigin> origins;
  std::error_code failed;
  for (auto it = fs::recursive_directory_iterator(folder, failed);
       !failed && it != fs::recursive_directory_iterator();
       it.increment(failed)) {
    if (it->path().extension() != ".asset")
      continue;
    PhAssetOrigin origin = PhAsset::load(PhFilePath::toUtf8(it->path())).origin;
    if (origin.isEmpty())
      continue;
    if (origin.name.empty())
      origin.name = origin.id;
    origins.try_emplace({origin.name, origin.url}, std::move(origin));
  }

  std::string text;
  for (const auto &[key, origin] : origins) {
    std::string authors;
    for (const std::string &author : origin.authors)
      authors += (authors.empty() ? ", by " : ", ") + author;
    text += std::format("\n{}{}\n", origin.name, authors);
    text += std::format("  From {}: {}\n", origin.provider, origin.url);
    if (!origin.license.empty())
      text +=
          std::format("  Licence {}{}{}\n", origin.license,
                      origin.licenseUrl.empty() ? "" : ": ", origin.licenseUrl);
    if (origin.isNonCommercial)
      text += "  Not for commercial use\n";
  }
  return text.empty() ? text : "Works by others that are used here.\n" + text;
}
