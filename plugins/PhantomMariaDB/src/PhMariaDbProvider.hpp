#pragma once

#include <db/PhSql.hpp>

// MariaDB and MySQL through MariaDB Connector/C, with prepared statements so
// values travel by type and never inside the SQL. mysql_library_init must
// have run (the plugin's initialize).
class PhMariaDbProvider final : public PhSqlProvider {
public:
  std::string name() const override { return "MariaDB"; }
  PhSqlDialect dialect() const override;
  int defaultPort() const override { return 3306; }
  std::unique_ptr<PhSqlConnection> connect(const PhSqlConnectInfo &info,
                                           PhSqlError &error) override;
};
