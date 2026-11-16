#include "common/PhSelectionSet.hpp"

#include <algorithm>
#include <utility>

PhSelectionSet::PhSelectionSet(std::string id) {
  if (id.empty())
    return;
  _ids.push_back(id);
  _anchor = id;
  _active = std::move(id);
}

bool PhSelectionSet::contains(std::string_view id) const {
  return std::find(_ids.begin(), _ids.end(), id) != _ids.end();
}

void PhSelectionSet::apply(PhSelectOp op, std::span<const std::string> ids) {
  auto add = [this](const std::string &id) {
    if (!id.empty() && !contains(id))
      _ids.push_back(id);
  };
  auto remove = [this](const std::string &id) { std::erase(_ids, id); };

  switch (op) {
  case PhSelectOp::Replace:
    _ids.clear();
    for (const auto &id : ids)
      add(id);
    break;
  case PhSelectOp::Add:
    for (const auto &id : ids)
      add(id);
    break;
  case PhSelectOp::Toggle:
    for (const auto &id : ids) {
      if (contains(id))
        remove(id);
      else
        add(id);
    }
    break;
  case PhSelectOp::Remove:
    for (const auto &id : ids)
      remove(id);
    // Taking things away is not a click: the cursors stay where they were.
    settleActive({});
    return;
  }
  settleActive(ids);
}

void PhSelectionSet::selectRange(const std::string &target,
                                 std::span<const std::string> order,
                                 bool additive) {
  const auto targetIt = std::find(order.begin(), order.end(), target);
  if (targetIt == order.end()) {
    apply(additive ? PhSelectOp::Add : PhSelectOp::Replace,
          std::span(&target, 1));
    return;
  }
  auto anchorIt = std::find(order.begin(), order.end(), _anchor);
  if (anchorIt == order.end())
    anchorIt = targetIt;

  const auto first = std::min(anchorIt, targetIt);
  const auto last = std::max(anchorIt, targetIt) + 1;
  if (!additive)
    _ids.clear();
  for (auto it = first; it != last; ++it)
    if (!it->empty() && !contains(*it))
      _ids.push_back(*it);
  _active = target;
  if (anchorIt == targetIt)
    _anchor = target;
}

void PhSelectionSet::clear() {
  _ids.clear();
  _active.clear();
  _anchor.clear();
}

void PhSelectionSet::remap(
    const std::function<std::string(const std::string &)> &to) {
  for (auto &id : _ids)
    id = to(id);
  _active = to(_active);
  _anchor = to(_anchor);
}

void PhSelectionSet::settleActive(std::span<const std::string> picked) {
  // A click moves the anchor even when it toggled the item off: that is still
  // where the user last clicked, and what a following Shift+click ranges from.
  const bool click = picked.size() == 1 && !picked.front().empty();
  if (click) {
    _anchor = picked.front();
    if (contains(_anchor))
      _active = _anchor;
  }
  if (!contains(_active))
    _active = _ids.empty() ? std::string{} : _ids.back();
  if (!click && _ids.empty())
    _anchor.clear();
}
