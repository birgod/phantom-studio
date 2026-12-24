#include "scene/prefab/PhPrefabRows.hpp"

#include "PhEngine.hpp"
#include "graph/PhGraphValue.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/control/PhTableResource.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhSceneNode.hpp"
#include "scene/prefab/PhPrefabServer.hpp"
#include "scene/prefab/PhPrefabUse.hpp"
#include "serialization/PhIdRemap.hpp"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace {

using Members = std::map<std::string, PhVariant>;

constexpr uint32_t kMade = static_cast<uint32_t>(PhNodeFlag::OfPrefab) |
                           static_cast<uint32_t>(PhNodeFlag::NotSerializable);
constexpr const char *kNumber = "row";

struct Row {
  PhRef<PhSceneNode> node;
  std::string identity;
  std::string text; // all that is in it
  int slot = 0;     // what its ids follow from
  size_t place = 0;
};

PhPrefabUse *useOn(PhSceneNode &node) {
  for (PhComponent *component : node.nodeComponents())
    if (PhPrefabUse *use = component ? PhPrefabUse::of(*component) : nullptr)
      return use;
  return nullptr;
}

} // namespace

struct PhPrefabRows::Impl {
  PhComponent &owner;
  std::string path;
  PhRef<PhTableResource> table;
  std::string key;
  int limit = 200;

  std::vector<Row> rows;
  bool isAsked = true; // something here was set since they were made
  uint64_t seen = 0;   // of the table
  uint64_t stamp = 0;  // of the prefab
  int64_t inTable = 0;
  std::string error;
  bool isAnyColumnUsed = true;
  std::vector<std::string> names; // of what the prefab lets out

  explicit Impl(PhComponent &owner) : owner(owner) {}

  PhPrefabRowsHolder &holder() {
    return dynamic_cast<PhPrefabRowsHolder &>(owner);
  }

  void set(const char *what) {
    isAsked = true;
    if (owner.isLoaded())
      holder().prefabRows().prepare();
    holder().tell(what);
  }

  static void drop(const Row &row) {
    PhSceneNode *node = row.node.get();
    if (node && node->parentNode())
      if (auto gone = node->parentNode()->takeChildNode(node))
        gone->invalidateTreeRefs();
  }
  void dropAll() {
    for (const Row &row : std::exchange(rows, {}))
      drop(row);
  }

  // What was made that goes on as each of `wanted`, or nothing for a new one;
  // the others are taken away.
  std::vector<std::optional<Row>> matched(const std::vector<Row> &wanted) {
    std::vector<Row> before = std::exchange(rows, {});
    std::vector<bool> taken(before.size());
    std::map<std::string, std::deque<size_t>> byIdentity;
    for (size_t i = 0; i < before.size(); ++i)
      if (before[i].node.get())
        byIdentity[before[i].identity].push_back(i);
      else
        taken[i] = true;
    std::vector<std::optional<Row>> kept(wanted.size());
    const auto take = [&](size_t row, size_t from) {
      kept[row] = before[from];
      taken[from] = true;
    };
    for (size_t i = 0; i < wanted.size(); ++i)
      if (const auto found = byIdentity.find(wanted[i].identity);
          found != byIdentity.end() && !found->second.empty()) {
        take(i, found->second.front());
        found->second.pop_front();
      }
    if (key.empty())
      for (size_t i = 0; i < std::min(wanted.size(), before.size()); ++i)
        if (!kept[i] && !taken[i])
          take(i, i);
    for (size_t i = 0; i < before.size(); ++i)
      if (!taken[i])
        drop(before[i]);
    return kept;
  }
};

PhPrefabRows::PhPrefabRows(PhComponent &owner)
    : _impl(std::make_unique<Impl>(owner)) {}
PhPrefabRows::~PhPrefabRows() = default;

const std::string &PhPrefabRows::path() const { return _impl->path; }
void PhPrefabRows::setPath(const std::string &path) {
  std::string shorter = path.empty() ? path : PhFilePath::shorten(path);
  if (_impl->path == shorter)
    return;
  _impl->path = std::move(shorter);
  _impl->set("prefab");
}

PhRef<PhTableResource> PhPrefabRows::table() const { return _impl->table; }
void PhPrefabRows::setTable(PhRef<PhTableResource> table) {
  if (_impl->table.shared() == table.shared())
    return;
  _impl->table = table.shared();
  _impl->set("table");
}

const std::string &PhPrefabRows::key() const { return _impl->key; }
void PhPrefabRows::setKey(const std::string &column) {
  if (_impl->key == column)
    return;
  _impl->key = column;
  _impl->set("key");
}

int PhPrefabRows::limit() const { return _impl->limit; }
void PhPrefabRows::setLimit(int limit) {
  limit = std::clamp(limit, 0, kMost);
  if (_impl->limit == limit)
    return;
  _impl->limit = limit;
  _impl->set("limit");
}

int PhPrefabRows::count() const { return static_cast<int>(_impl->rows.size()); }

PhSceneNode *PhPrefabRows::node(size_t row) const {
  return row < _impl->rows.size() ? _impl->rows[row].node.get() : nullptr;
}

PhDiagnostic PhPrefabRows::status() const {
  if (_impl->path.empty())
    return PhDiagnostic::info("Choose a prefab.");
  const auto table = _impl->table.shared();
  if (!table)
    return PhDiagnostic::info("Choose a Table: it is there once for each row.");
  if (!_impl->error.empty())
    return PhDiagnostic::error(_impl->error);
  if (_impl->inTable > count())
    return PhDiagnostic::warning(
        std::format("The first {} of {} rows. The limit leaves out the others.",
                    count(), _impl->inTable));
  if (!_impl->isAnyColumnUsed) {
    std::string names;
    for (const std::string &name : _impl->names)
      names += (names.empty() ? "" : ", ") + name;
    return PhDiagnostic::warning(
        names.empty()
            ? "The prefab lets nothing out, so every row looks the same."
            : "No column has the name of something the prefab lets out: " +
                  names);
  }
  return PhDiagnostic::ok(
      std::format("{} row{}", count(), count() == 1 ? "" : "s"));
}

bool PhPrefabRows::isBehind() const {
  const auto table = _impl->table.shared();
  return _impl->isAsked || (table && table->changes() != _impl->seen);
}

void PhPrefabRows::prepare() {
  PhSceneNode *host = _impl->owner.ownerNode();
  auto *prefabs = PhEngine::instance().findSubsystem<PhPrefabServer>();
  if (!host || !prefabs || !_impl->owner.isLoaded())
    return;
  const uint64_t stamp =
      _impl->path.empty() ? 0 : prefabs->stampOf(_impl->path);
  if (!isBehind() && stamp == _impl->stamp)
    return;
  _impl->isAsked = false;
  _impl->error.clear();
  _impl->isAnyColumnUsed = true;
  _impl->inTable = 0;
  const auto table = _impl->table.shared();
  // Before it is read: what changes meanwhile is another change.
  _impl->seen = table ? table->changes() : 0;
  const auto finish = [this] {
    for (const char *each : {"count", "status"})
      _impl->holder().tell(each);
  };
  if (_impl->path.empty() || !table) {
    _impl->dropAll();
    return finish();
  }
  const auto definition = prefabs->find(_impl->path);
  const bool isAnother =
      std::exchange(_impl->stamp, prefabs->stampOf(_impl->path)) !=
      _impl->stamp;
  // Gone for now, perhaps: what was made from it stays.
  if (!definition->error.empty()) {
    _impl->error = definition->error;
    return finish();
  }
  if (PhPrefabUse::isInside(*host, _impl->path)) {
    _impl->dropAll();
    _impl->error =
        _impl->path + " has itself inside it, which would never end.";
    return finish();
  }

  const std::vector<std::string> columns = table->columns();
  const bool isNumbered = std::ranges::find(columns, kNumber) == columns.end();
  _impl->inTable = table->rowCount();
  const int64_t many = std::min<int64_t>(_impl->inTable, _impl->limit);
  std::vector<Row> wanted;
  std::vector<PhVariant> values;
  for (int64_t i = 0; i < many; ++i) {
    const auto cells = table->row(i).getAs<Members>();
    auto held = std::make_shared<Members>(cells ? *cells : Members());
    Row row;
    row.place = static_cast<size_t>(i);
    row.text = phValueJson(PhVariant(held));
    const auto by = held->find(_impl->key);
    row.identity = _impl->key.empty()  ? row.text
                   : by == held->end() ? std::string()
                                       : phValueText(by->second);
    if (isNumbered)
      (*held)[kNumber] = PhVariant(i + 1);
    wanted.push_back(std::move(row));
    values.push_back(PhVariant(std::move(held)));
  }

  std::vector<std::optional<Row>> kept = _impl->matched(wanted);
  std::set<int> slots;
  for (const auto &row : kept)
    if (row)
      slots.insert(row->slot);
  int nextSlot = 0;
  for (size_t i = 0; i < wanted.size(); ++i) {
    Row row = wanted[i];
    PhSceneNode *node = kept[i] ? kept[i]->node.get() : nullptr;
    if (node && useOn(*node)) {
      row.node = kept[i]->node;
      row.slot = kept[i]->slot;
      if (isAnother)
        PhPrefabUse::pose(*node, _impl->path);
      PhPrefabUse *use = useOn(*node);
      use->setPath(_impl->path);
      if (kept[i]->text != row.text || kept[i]->place != row.place)
        use->setValues(values[i]);
      use->prepare();
    } else {
      while (slots.contains(nextSlot))
        ++nextSlot;
      row.slot = nextSlot;
      slots.insert(nextSlot);
      auto made = host->makeNode("");
      made->setId(PhIdRemap::derived(_impl->owner.id(),
                                     "row " + std::to_string(row.slot)));
      made->setFlags(made->flags() | kMade);
      if (!PhPrefabUse::place(*made, _impl->path, values[i])) {
        _impl->error = _impl->path + " was made for another kind of scene.";
        break;
      }
      node = made.get();
      row.node = PhRef<PhSceneNode>(node);
      host->insertChildNode(std::move(made));
    }
    _impl->rows.push_back(std::move(row));
  }
  if (!_impl->error.empty()) {
    _impl->dropAll();
    return finish();
  }

  // Last among the children, in the order of the rows; moved, not made again.
  const size_t others = host->childCount() - _impl->rows.size();
  for (size_t i = 0; i < _impl->rows.size(); ++i) {
    PhSceneNode *node = _impl->rows[i].node.get();
    if (host->childNode(others + i) != node)
      node->moveNodeTo(*host, others + i);
    node->setName(std::format("Row {}", i + 1));
  }
  settleAll();

  if (PhSceneNode *first = node(0)) {
    _impl->names = useOn(*first)->controlNames();
    _impl->isAnyColumnUsed =
        std::ranges::any_of(_impl->names, [&](const std::string &name) {
          return name == kNumber ||
                 std::ranges::find(columns, name) != columns.end();
        });
  }
  finish();
}

void PhPrefabRows::settleAll() {
  for (size_t i = 0; i < _impl->rows.size(); ++i)
    if (PhSceneNode *node = _impl->rows[i].node.get())
      _impl->holder().settleRow(*node, i);
}

void PhPrefabRows::left() {
  _impl->dropAll();
  _impl->isAsked = true;
}

bool PhPrefabRows::made(const PhSceneNode &child) const {
  return std::ranges::any_of(
      _impl->rows, [&](const Row &row) { return row.node.get() == &child; });
}
