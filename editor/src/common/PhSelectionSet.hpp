#pragma once

#include "common/PhEditorApi.hpp"

#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// How a pick combines with what is already selected.
enum class PhSelectOp { Replace, Add, Toggle, Remove };

// An ordered set of ids plus the two cursors a list editor needs: the active
// item (what the Property panel shows, where the gizmo sits) and the anchor a
// Shift range starts from. The scene selection hub and the asset browser both
// hold one, so every panel reads a click the same way.
class PH_EDITOR_API PhSelectionSet {
public:
  PhSelectionSet() = default;
  explicit PhSelectionSet(std::string id);

  const std::vector<std::string> &ids() const { return _ids; }
  const std::string &active() const { return _active; }
  const std::string &anchor() const { return _anchor; }
  bool empty() const { return _ids.empty(); }
  size_t size() const { return _ids.size(); }
  bool contains(std::string_view id) const;

  // A single id becomes active (and the anchor) when it ends up selected: that
  // is a click. Otherwise (a marquee) the active item stays if it survived.
  void apply(PhSelectOp op, std::span<const std::string> ids);
  // Everything between the anchor and `target` in `order` (the rows as the
  // user sees them). The anchor stays put so the range can be dragged out
  // again; an anchor missing from `order` starts the range at the target.
  void selectRange(const std::string &target,
                   std::span<const std::string> order, bool additive);
  void clear();
  // Every id (and both cursors) through `to`: the things selected kept their
  // identity but changed their name, as a file does when it is renamed.
  void remap(const std::function<std::string(const std::string &)> &to);

  // The anchor is a cursor, not content: moving it is not a selection change.
  bool operator==(const PhSelectionSet &other) const {
    return _ids == other._ids && _active == other._active;
  }

private:
  void settleActive(std::span<const std::string> picked);

  std::vector<std::string> _ids;
  std::string _active;
  std::string _anchor;
};
