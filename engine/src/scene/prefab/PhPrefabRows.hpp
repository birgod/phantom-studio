#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <string>

class PhComponent;
class PhSceneNode;
class PhTableResource;

// A prefab used once for every row of a Table: what PhReplicatorLayerComponent
// and PhReplicatorComponent3d are made of, whatever the kind of the node.
//
// Each row is a node under the component's, after those that are there, with
// the prefab on it (PhPrefabUse). What the prefab lets out has the row's value
// in the column of the same name; without such a column "row" is the row's
// number, from 1. They are made, and marked, as what a prefab shows is: not
// saved with the scene, and nobody picks or edits them there.
//
// The table is followed as it changes. A row that is still there goes on as it
// was, wherever it is now: by its value in the column `key`, or without one by
// all that is in it, and one that changed by its place.
//
// On the thread of the scene.
class PH_API PhPrefabRows {
public:
  static constexpr int kMost = 2000;

  explicit PhPrefabRows(PhComponent &owner);
  ~PhPrefabRows();
  PhPrefabRows(const PhPrefabRows &) = delete;
  PhPrefabRows &operator=(const PhPrefabRows &) = delete;

  const std::string &path() const;
  void setPath(const std::string &path);
  PhRef<PhTableResource> table() const;
  void setTable(PhRef<PhTableResource> table);
  const std::string &key() const;
  void setKey(const std::string &column);
  // Rows after so many are left out.
  int limit() const;
  void setLimit(int limit);

  int count() const;
  PhSceneNode *node(size_t row) const;
  PhDiagnostic status() const;

  // Whether the table is another than what was made of it.
  bool isBehind() const;
  // Makes, changes and takes away what has to be.
  void prepare();
  // They are to be put in their places again.
  void settleAll();
  // The component was taken off its node, and they go with it.
  void left();
  // Whether `child` of the component's node is one of them.
  bool made(const PhSceneNode &child) const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// What a component that holds one is, to whoever looks for it.
class PH_API PhPrefabRowsHolder {
public:
  virtual ~PhPrefabRowsHolder() = default;
  virtual PhPrefabRows &prefabRows() = 0;
  // Puts a row, which is where the prefab was saved, in its place.
  virtual void settleRow(PhSceneNode &node, size_t row) = 0;
  // One of its properties is another now.
  virtual void tell(const char *property) = 0;
};
