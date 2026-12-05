#pragma once

#include <db/PhSql.hpp>

// DuckDB: a file database built for reading many rows at once, whose SQL also
// reads Parquet, CSV and JSON files as tables (FROM 'log.parquet').
class PhDuckDbProvider final : public PhSqlProvider {
public:
  PhDuckDbProvider();
  ~PhDuckDbProvider() override;

  std::string name() const override { return "DuckDB"; }
  PhSqlDialect dialect() const override;
  bool usesFile() const override { return true; }
  std::unique_ptr<PhSqlConnection> connect(const PhSqlConnectInfo &info,
                                           PhSqlError &error) override;

private:
  // duckdb_instance_cache, kept out of the header.
  void *_instances;
};
