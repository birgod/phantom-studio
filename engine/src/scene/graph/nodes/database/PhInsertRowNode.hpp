#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>
#include <vector>

class PhDatabaseResource;

// Writes a row to a table when triggered, without SQL: each of `columns` is an
// input port whose value goes in that column. It does not wait for the
// database, so a row a frame is a row a frame; the asset writes the rows asked
// for together in one transaction, and holds them while it is not connected.
// Outputs: "done" / "failed" (exec, a row's answer), "error", and "waiting"
// (rows not yet answered).
class PH_API PhInsertRowNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhInsertRowNode();
  ~PhInsertRowNode() override;

  PhRef<PhDatabaseResource> database() const;
  void setDatabase(PhRef<PhDatabaseResource> database);
  const std::string &table() const;
  void setTable(const std::string &table);
  const std::vector<std::string> &columns() const;
  void setColumns(const std::vector<std::string> &columns);

  // The database's tables, for `table` to choose from.
  std::string getTableListStr() const;
  // The table's columns as the database has them (all of them, in order),
  // when it has been seen: what `columns` can start from.
  std::vector<std::string> tableColumns() const;

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
};
