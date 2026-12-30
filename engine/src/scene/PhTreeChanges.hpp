#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

class PhObject;
class PhScene;
class PhSceneNode;

// A node of a scene that something was done to.
struct PH_API PhTreeChange {
  // It came or was moved, or what is on it did: all that is under it is to be
  // looked at anew. Else it left, with all that was under it.
  bool isThere = false;
  uint64_t serial = 0;  // PhObject::serial
  PhRef<PhObject> node; // of one that is there
  explicit PhTreeChange(PhSceneNode &node, bool isThere = true);

  // Null once it is gone, whatever was put in its place.
  PhSceneNode *find() const;
};

// What was done to the tree of a scene, for who keeps something of its
// thousands of nodes: only where that was does it have to look again.
class PH_API PhTreeChanges {
public:
  // How many there were.
  uint64_t now() const { return _count.load(); }
  // Any thread that may touch the node.
  void add(PhSceneNode &node, bool isThere = true);
  // Adds those there were since `after`, and brings that up to now. False when
  // that is too long ago to say: any node may be another.
  bool since(uint64_t &after, std::vector<PhTreeChange> &changes) const;

  static constexpr size_t kKept = 1 << 13;

private:
  mutable std::mutex _mutex;
  std::deque<PhTreeChange> _last;
  std::atomic<uint64_t> _count{0};
};

// `one` comes before `other` in document order; both are in one tree. A node
// comes before its components, and those before the nodes under it.
PH_API bool phIsBefore(const PhObject &one, const PhObject &other);

// Where in a list of all nodes of a tree, in document order, each has the one
// it is under, and the end of what is under it. What is on a node may be in the
// list as well, right after it.
struct PH_API PhTreeSpans {
  static constexpr uint32_t kNone = ~0u;
  std::vector<uint32_t> above; // kNone for one at the top
  std::vector<uint32_t> end;   // one past the last

  void clear() {
    above.clear();
    end.clear();
  }
  // Works out `end` anew by `above`: of all from `first` on, and of those above
  // them.
  void close(uint32_t first);
};

// How such a list becomes the one of the tree as it is now.
struct PH_API PhTreePlan {
  struct Cut {
    uint32_t from = 0, to = 0;
  };
  // A node, with all under it, comes before what is at `at`.
  struct Put {
    uint32_t at = 0;
    PhSceneNode *node = nullptr;
    uint32_t index = 0; // among its siblings
  };
  std::vector<Cut> cuts; // in order, none in another
  std::vector<Put> puts; // in document order

  bool isEmpty() const { return cuts.empty() && puts.empty(); }
  // All before that stays where it is.
  uint32_t first() const {
    return std::min(cuts.empty() ? ~0u : cuts.front().from,
                    puts.empty() ? ~0u : puts.front().at);
  }
  size_t cutCount() const {
    size_t count = 0;
    for (const Cut &cut : cuts)
      count += cut.to - cut.from;
    return count;
  }
  // From first() on, in the order of the new list: `keep(from, to)` for what
  // stays of the `size` there were, `put(put)` for what comes.
  template <typename Keep, typename Come>
  void follow(uint32_t size, const Keep &keep, const Come &come) const {
    uint32_t at = first();
    size_t cut = 0;
    const auto keepUntil = [&](uint32_t to) {
      for (; cut < cuts.size() && cuts[cut].from < to; ++cut) {
        if (at < cuts[cut].from)
          keep(at, cuts[cut].from);
        at = cuts[cut].to;
      }
      if (at < to)
        keep(at, to);
      at = std::max(at, to);
    };
    for (const Put &each : puts) {
      keepUntil(each.at);
      come(each);
    }
    keepUntil(size);
  }
};

// The plan for `list`, by what was done to its nodes. It has
//   find(serial)       the place of a node, or PhTreeSpans::kNone
//   endOf(place)       one past what is under it
//   isIn(node)         whether a node is to be in it, if the one above it is
//   firstUnder(place)  where the first node under one is or would be
//   startOfAll()       the same of those at the top, when that is no node of
//                      the list; else kNone
// Nothing when something was done to the root of the scene.
template <typename List>
std::optional<PhTreePlan> phPlanTree(const PhSceneNode &root,
                                     std::span<const PhTreeChange> changes,
                                     const List &list);

namespace PhTreePlanning {

// The nodes that are to be put somewhere, in document order: of `changes`,
// those in the tree under `root` that are not under another of them.
struct PH_API Coming {
  PhSceneNode *node = nullptr;
  uint32_t index = 0;
};
PH_API std::optional<std::vector<Coming>>
coming(const PhSceneNode &root, std::span<const PhTreeChange> changes);

PH_API const PhSceneNode *parentOf(const PhSceneNode &node);
PH_API uint64_t serialOfChild(const PhSceneNode &parent, uint32_t index);
PH_API uint64_t serialOf(const PhSceneNode &node);

} // namespace PhTreePlanning

template <typename List>
std::optional<PhTreePlan> phPlanTree(const PhSceneNode &root,
                                     std::span<const PhTreeChange> changes,
                                     const List &list) {
  constexpr uint32_t kNone = PhTreeSpans::kNone;
  auto coming = PhTreePlanning::coming(root, changes);
  if (!coming)
    return std::nullopt;

  PhTreePlan plan;
  std::unordered_set<uint64_t> cut; // each that is no longer where it was
  for (const PhTreeChange &change : changes)
    if (cut.insert(change.serial).second)
      if (const uint32_t at = list.find(change.serial); at != kNone)
        plan.cuts.push_back({at, list.endOf(at)});
  std::ranges::sort(plan.cuts, {}, &PhTreePlan::Cut::from);
  uint32_t until = 0;
  std::erase_if(plan.cuts, [&](const PhTreePlan::Cut &each) {
    if (each.from < until)
      return true; // in the one before
    until = each.to;
    return false;
  });

  // Under a node, up to which child was looked, and where the next would go.
  std::unordered_map<const PhSceneNode *, std::pair<uint32_t, uint32_t>> looked;
  for (const PhTreePlanning::Coming &each : *coming) {
    const PhSceneNode *const parent = PhTreePlanning::parentOf(*each.node);
    if (!list.isIn(*each.node))
      continue;
    const auto [found, isNew] = looked.try_emplace(parent, 0u, kNone);
    auto &[before, at] = found->second;
    if (isNew) {
      const uint32_t above = list.find(PhTreePlanning::serialOf(*parent));
      at = above != kNone    ? list.firstUnder(above)
           : parent == &root ? list.startOfAll()
                             : kNone;
    }
    if (at == kNone)
      continue; // what it is under is not in the list
    for (uint32_t i = each.index; i-- > before;) {
      const uint64_t serial = PhTreePlanning::serialOfChild(*parent, i);
      if (cut.contains(serial))
        continue;
      if (const uint32_t sibling = list.find(serial); sibling != kNone) {
        at = list.endOf(sibling);
        break;
      }
    }
    before = each.index;
    plan.puts.push_back({at, each.node, each.index});
  }
  return plan;
}
