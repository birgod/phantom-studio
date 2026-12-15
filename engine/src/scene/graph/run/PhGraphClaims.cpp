#include "scene/graph/run/PhGraphClaims.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "os/PhFilePath.hpp"
#include "scene/graph/PhGraphRun.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <set>

namespace {

bool isInside(const std::shared_ptr<PhGraphRun> &run,
              const std::shared_ptr<PhGraphRun> &outer) {
  for (auto at = run; at; at = at->outer)
    if (at == outer)
      return true;
  return false;
}

} // namespace

void PhGraphClaims::readAssets() {
  std::map<std::string, std::pair<std::string, std::string>> known;
  std::set<std::string> ambiguous;
  if (const auto *assets =
          PhEngine::getInstance().findSubsystem<PhAssetServer>())
    for (const auto &path : assets->assetPaths())
      if (const PhAsset *asset = assets->getByPath(path)) {
        const std::string name = std::filesystem::path(path).stem().string();
        const std::pair entry{asset->id, name};
        known[asset->id] = known[path] = known[PhFilePath::shorten(path)] =
            entry;
        if (!known.try_emplace(name, entry).second)
          ambiguous.insert(name);
      }
  for (const auto &name : ambiguous)
    known.erase(name);
  std::lock_guard lock(_mutex);
  _assets = std::move(known);
}

std::string PhGraphClaims::take(const std::vector<std::string> &assets,
                                const std::shared_ptr<PhGraphRun> &run,
                                const std::string &task) {
  std::lock_guard lock(_mutex);
  std::vector<std::pair<std::string, std::string>> wanted;
  for (const auto &written : assets)
    if (const auto it = _assets.find(written); it != _assets.end())
      wanted.push_back(it->second);
    else if (!written.empty())
      wanted.emplace_back(written, written);
  for (const auto &[id, name] : wanted) {
    auto &claims = _claims[id];
    std::erase_if(claims, [](const Claim &c) { return c.run.expired(); });
    if (!claims.empty() && !isInside(run, claims.back().run.lock()))
      return std::format("\"{}\" is in use by \"{}\"", name,
                         claims.back().task);
  }
  for (const auto &[id, name] : wanted)
    _claims[id].push_back({run, task});
  return {};
}

void PhGraphClaims::release(const std::shared_ptr<PhGraphRun> &run) {
  std::lock_guard lock(_mutex);
  for (auto &[id, claims] : _claims)
    std::erase_if(claims, [&](const Claim &c) { return c.run.lock() == run; });
  std::erase_if(_claims,
                [](const auto &entry) { return entry.second.empty(); });
}
