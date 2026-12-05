#pragma once

#include <db/PhSql.hpp>

// SQLite: the database is a file (or ":memory:"). A Database asset's options
// are pragmas by name; unless they say otherwise a connection is in WAL mode
// (others read while it writes), waits 5 s for another writer and keeps
// foreign keys.
class PhSqliteProvider final : public PhSqlProvider {
public:
  std::string name() const override { return "SQLite"; }
  PhSqlDialect dialect() const override { return {}; }
  bool usesFile() const override { return true; }
  std::unique_ptr<PhSqlConnection> connect(const PhSqlConnectInfo &info,
                                           PhSqlError &error) override;
};
