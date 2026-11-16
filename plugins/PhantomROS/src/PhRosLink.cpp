#include "PhRosLink.hpp"

#include <algorithm>
#include <vector>

namespace {

std::mutex g_linksMutex;
std::vector<std::weak_ptr<PhRosLink>> g_links;

} // namespace

std::shared_ptr<PhRosLink> PhRosLink::make() {
  auto link = std::shared_ptr<PhRosLink>(new PhRosLink());
  std::lock_guard<std::mutex> lock(g_linksMutex);
  std::erase_if(g_links, [](const auto &weak) { return weak.expired(); });
  g_links.push_back(link);
  return link;
}

void PhRosLink::releaseAll() {
  std::vector<std::shared_ptr<PhRosLink>> live;
  {
    std::lock_guard<std::mutex> lock(g_linksMutex);
    for (const auto &weak : g_links)
      if (auto link = weak.lock())
        live.push_back(std::move(link));
  }
  for (auto &link : live)
    link->release();
}
