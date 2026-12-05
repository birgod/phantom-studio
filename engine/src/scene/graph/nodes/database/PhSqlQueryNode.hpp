#pragma once

#include "core/PhRef.hpp"
#include "db/PhSql.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>
#include <string>

class PhDatabaseResource;

// Runs its SQL on a Database asset when triggered. Each `:name` in the SQL is
// an input port of that name, whose value goes in as a parameter (never into
// the SQL's text). Outputs: "rows" (JSON: [{column: value}]), "first" (the
// first row's first value), "rowCount", "affected", "insertId", "error", and
// "done" / "failed" (exec). Stopping the graph stops the statement under way.
class PH_API PhSqlQueryNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSqlQueryNode();
  ~PhSqlQueryNode() override;

  PhRef<PhDatabaseResource> database() const;
  void setDatabase(PhRef<PhDatabaseResource> database);
  const std::string &sql() const;
  void setSql(const std::string &sql);
  PhSqlAccess access() const;
  void setAccess(PhSqlAccess access);

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
  // Stops the statement under way rather than waiting for it.
  void onStop() override;
};
