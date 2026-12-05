#pragma once

#include <db/PhSql.hpp>

// PostgreSQL through libpq. A Database asset's options are libpq's connection
// keywords (sslmode, connect_timeout ...). Values go as untyped text, so the
// server reads them as the column or operator wants; a blob goes as bytea.
class PhPostgresProvider final : public PhSqlProvider {
public:
  std::string name() const override { return "PostgreSQL"; }
  PhSqlDialect dialect() const override;
  int defaultPort() const override { return 5432; }
  std::unique_ptr<PhSqlConnection> connect(const PhSqlConnectInfo &info,
                                           PhSqlError &error) override;
};
