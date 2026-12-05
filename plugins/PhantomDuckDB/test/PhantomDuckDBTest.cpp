#include <db/PhSqlBind.hpp>
#include <resource/database/PhDatabaseResource.hpp>
#include "PhDuckDbProvider.hpp"
#include "PhTestProviders.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

PhSqlConnectInfo memory() {
  PhSqlConnectInfo info;
  info.database = ":memory:";
  return info;
}

struct DuckDbFixture : ::testing::Test {
  PhDuckDbProvider provider;
  std::unique_ptr<PhSqlConnection> db;

  void SetUp() override {
    PhSqlError error;
    db = provider.connect(memory(), error);
    ASSERT_TRUE(db) << error.message;
  }

  PhSqlResult run(const std::string &sql, PhSqlArgs args = {},
                  PhSqlAccess access = PhSqlAccess::Write) {
    PhSqlResult result;
    PhSqlError error;
    const auto statement =
        phSqlStatement(phSqlBind(sql, provider.dialect()), args);
    EXPECT_TRUE(db->execute(statement, access, result, error))
        << sql << ": " << error.message;
    return result;
  }

  PhSqlError failure(const std::string &sql,
                     PhSqlAccess access = PhSqlAccess::Write) {
    PhSqlResult result;
    PhSqlError error;
    EXPECT_FALSE(db->execute({sql, {}}, access, result, error)) << sql;
    return error;
  }

  std::string text(const std::string &sql) {
    const auto result = run(sql, {}, PhSqlAccess::Read);
    if (result.rows.empty())
      return "(no rows)";
    const auto *value = std::get_if<std::string>(&result.rows[0][0]);
    return value ? *value : "(not text)";
  }
};

fs::path scratchFolder(const std::string &name) {
  const fs::path folder =
      fs::temp_directory_path() /
      ("PhantomDuckDBTest-" + name + "-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::create_directories(folder);
  return folder;
}

} // namespace

TEST_F(DuckDbFixture, ValuesGoInAndComeBackAsTheyWere) {
  run("CREATE TABLE t (id INTEGER, n BIGINT, x DOUBLE, s VARCHAR, b BLOB, "
      "flag BOOLEAN)");
  const auto inserted = run("INSERT INTO t VALUES (1, :n, :x, :s, :b, :flag)",
                            {{"n", int64_t(1) << 40},
                             {"x", 0.25},
                             {"s", std::string("日本語")},
                             {"b", PhSqlBlob{0, 1, 255}},
                             {"flag", true}});
  EXPECT_EQ(inserted.affectedRows, 1);
  EXPECT_TRUE(inserted.columns.empty());
  run("INSERT INTO t VALUES (2, :n, NULL, :s, :b, NULL)",
      {{"n", std::monostate{}}, {"s", std::string()}, {"b", PhSqlBlob{}}});

  const auto read =
      run("SELECT n, x, s, b, flag FROM t ORDER BY id", {}, PhSqlAccess::Read);
  ASSERT_EQ(read.rows.size(), 2u);
  EXPECT_EQ(read.columns[0].name, "n");
  EXPECT_EQ(read.columns[0].type, "BIGINT");
  EXPECT_EQ(std::get<int64_t>(read.rows[0][0]), int64_t(1) << 40);
  EXPECT_EQ(std::get<double>(read.rows[0][1]), 0.25);
  EXPECT_EQ(std::get<std::string>(read.rows[0][2]), "日本語");
  EXPECT_EQ(std::get<PhSqlBlob>(read.rows[0][3]), (PhSqlBlob{0, 1, 255}));
  EXPECT_EQ(std::get<bool>(read.rows[0][4]), true);
  EXPECT_TRUE(std::holds_alternative<std::monostate>(read.rows[1][0]));
  EXPECT_EQ(std::get<std::string>(read.rows[1][2]), "");
  EXPECT_EQ(std::get<PhSqlBlob>(read.rows[1][3]), PhSqlBlob{});
  EXPECT_EQ(read.affectedRows, -1);
  EXPECT_EQ(run("CREATE TABLE u (a INTEGER)").affectedRows, 0);
}

// Each as DuckDB itself writes it: text round-trips through every database.
TEST_F(DuckDbFixture, TheRestComeAsTheirText) {
  EXPECT_EQ(text("SELECT DATE '2026-12-05'"), "2026-12-05");
  EXPECT_EQ(text("SELECT TIMESTAMP '2026-12-05 13:04:05.25'"),
            "2026-12-05 13:04:05.25");
  EXPECT_EQ(text("SELECT TIMESTAMP '2026-12-05 13:04:05'"),
            "2026-12-05 13:04:05");
  EXPECT_EQ(text("SELECT '1969-12-31 23:59:59.999999999'::TIMESTAMP_NS"),
            "1969-12-31 23:59:59.999999999");
  EXPECT_EQ(text("SELECT TIME '07:08:09.5'"), "07:08:09.5");
  EXPECT_EQ(text("SELECT 'infinity'::DATE"), "infinity");
  EXPECT_EQ(text("SELECT -12.345::DECIMAL(10, 3)"), "-12.345");
  EXPECT_EQ(text("SELECT 0.05::DECIMAL(4, 2)"), "0.05");
  EXPECT_EQ(text("SELECT 123456789012345678901234567.8::DECIMAL(38, 1)"),
            "123456789012345678901234567.8");
  EXPECT_EQ(text("SELECT -170141183460469231731687303715884105727::HUGEINT"),
            "-170141183460469231731687303715884105727");
  EXPECT_EQ(text("SELECT 340282366920938463463374607431768211455::UHUGEINT"),
            "340282366920938463463374607431768211455");
  EXPECT_EQ(text("SELECT 18446744073709551615::UBIGINT"),
            "18446744073709551615");
  EXPECT_EQ(text("SELECT '1f0e2d3c-4b5a-6978-8796-a5b4c3d2e1f0'::UUID"),
            "1f0e2d3c-4b5a-6978-8796-a5b4c3d2e1f0");
  EXPECT_EQ(text("SELECT INTERVAL 14 MONTH + INTERVAL 3 DAY + INTERVAL 90 "
                 "SECOND"),
            "1 year 2 months 3 days 00:01:30");
  EXPECT_EQ(text("SELECT [1, 2, NULL]"), "[1,2,null]");
  EXPECT_EQ(text("SELECT [0.5, 1]::FLOAT[2]"), "[0.5,1.0]");
  EXPECT_EQ(text("SELECT {'name': 'north', 'at': [1.5]}"),
            R"({"name":"north","at":[1.5]})");
  EXPECT_EQ(text("SELECT MAP {'a': 1, 'b': 2}"), R"({"a":1,"b":2})");
  run("CREATE TYPE mood AS ENUM ('calm', 'busy')");
  EXPECT_EQ(text("SELECT 'busy'::mood"), "busy");
  // A small hugeint is a number like any other.
  const auto small =
      run("SELECT 42::HUGEINT, 7::UTINYINT", {}, PhSqlAccess::Read);
  EXPECT_EQ(std::get<int64_t>(small.rows[0][0]), 42);
  EXPECT_EQ(std::get<int64_t>(small.rows[0][1]), 7);
  const auto typed = run("SELECT [1]::INTEGER[], [1, 2, 3]::INTEGER[3]", {},
                         PhSqlAccess::Read);
  EXPECT_EQ(typed.columns[0].type, "INTEGER[]");
  EXPECT_EQ(typed.columns[1].type, "INTEGER[3]");
}

TEST_F(DuckDbFixture, AReadRefusesAStatementThatWrites) {
  run("CREATE TABLE t (a INTEGER)");
  run("CREATE SEQUENCE s");
  EXPECT_EQ(failure("INSERT INTO t VALUES (1)", PhSqlAccess::Read).sqlState,
            "25006");
  // A SELECT that writes all the same.
  EXPECT_EQ(failure("SELECT nextval('s')", PhSqlAccess::Read).sqlState,
            "25006");
  EXPECT_EQ(std::get<int64_t>(run("SELECT nextval('s')").rows[0][0]), 1);
  EXPECT_EQ(
      std::get<int64_t>(
          run("SELECT count(*) FROM t", {}, PhSqlAccess::Read).rows[0][0]),
      0);
}

TEST_F(DuckDbFixture, OneStatementAtATimeThoughACommentMayFollow) {
  run("CREATE TABLE t (a INTEGER)");
  EXPECT_NE(failure("INSERT INTO t VALUES (1); DROP TABLE t")
                .message.find("One statement"),
            std::string::npos);
  run("INSERT INTO t VALUES (1); -- the end");
  EXPECT_EQ(run("SELECT a FROM t", {}, PhSqlAccess::Read).rows.size(), 1u);
}

TEST_F(DuckDbFixture, ErrorsCarryTheirSqlState) {
  run("CREATE TABLE t (a INTEGER UNIQUE)");
  run("INSERT INTO t VALUES (1)");
  EXPECT_EQ(failure("INSERT INTO t VALUES (1)").sqlState, "23000");
  const auto syntax = failure("SELEKT 1");
  EXPECT_NE(syntax.message.find("syntax"), std::string::npos);
  EXPECT_FALSE(syntax.connectionLost);
  EXPECT_EQ(failure("SELECT * FROM nowhere").sqlState, "42P01");
}

TEST_F(DuckDbFixture, AllOrNothing) {
  run("CREATE TABLE t (a INTEGER UNIQUE)");
  const std::vector<PhSqlStatement> statements = {
      {"INSERT INTO t VALUES (?)", {int64_t(1)}},
      {"INSERT INTO t VALUES (?)", {int64_t(1)}}};
  PhSqlResult last;
  PhSqlError error;
  EXPECT_FALSE(db->executeAll(statements, last, error));
  EXPECT_EQ(
      std::get<int64_t>(
          run("SELECT count(*) FROM t", {}, PhSqlAccess::Read).rows[0][0]),
      0);
  const std::vector<PhSqlStatement> fine = {
      {"INSERT INTO t VALUES (?)", {int64_t(1)}},
      {"INSERT INTO t VALUES (?)", {int64_t(2)}}};
  EXPECT_TRUE(db->executeAll(fine, last, error)) << error.message;
  EXPECT_EQ(
      std::get<int64_t>(
          run("SELECT count(*) FROM t", {}, PhSqlAccess::Read).rows[0][0]),
      2);
}

TEST_F(DuckDbFixture, TablesAndTheirColumns) {
  run("CREATE TABLE visitors (id INTEGER, name VARCHAR)");
  run("CREATE VIEW names AS SELECT name FROM visitors");
  run("CREATE SCHEMA hall");
  run("CREATE TABLE hall.doors (opened TIMESTAMP)");
  PhSqlError error;
  EXPECT_EQ(db->tables(error),
            (std::vector<std::string>{"hall.doors", "names", "visitors"}));
  const auto columns = db->columns("visitors", error);
  ASSERT_EQ(columns.size(), 2u);
  EXPECT_EQ(columns[1].name, "name");
  EXPECT_EQ(columns[1].type, "VARCHAR");
  const auto doors = db->columns("hall.doors", error);
  ASSERT_EQ(doors.size(), 1u);
  EXPECT_EQ(doors[0].type, "TIMESTAMP");
  EXPECT_TRUE(db->columns("nope", error).empty());
  EXPECT_FALSE(error.message.empty());
}

TEST_F(DuckDbFixture, ALongStatementCanBeStopped) {
  std::thread stopper([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    db->cancel();
  });
  const auto error = failure("SELECT sum(i) FROM range(1000000000000) t(i)",
                             PhSqlAccess::Read);
  stopper.join();
  EXPECT_EQ(error.sqlState, "57014") << error.message;
  // The connection goes on.
  EXPECT_EQ(run("SELECT 1", {}, PhSqlAccess::Read).rows.size(), 1u);
}

TEST(PhantomDuckDB, AnOptionIsASettingAndNothingElse) {
  PhDuckDbProvider provider;
  PhSqlConnectInfo info = memory();
  info.options = {{"threads", "2"}};
  PhSqlError error;
  auto db = provider.connect(info, error);
  ASSERT_TRUE(db) << error.message;
  PhSqlResult result;
  ASSERT_TRUE(db->execute({"SELECT current_setting('threads')", {}},
                          PhSqlAccess::Read, result, error))
      << error.message;
  EXPECT_EQ(std::get<int64_t>(result.rows[0][0]), 2);

  info.options = {{"no_such_setting", "1"}};
  EXPECT_FALSE(provider.connect(info, error));
  EXPECT_NE(error.message.find("no_such_setting"), std::string::npos);
}

TEST(PhantomDuckDB, AFileIsSharedInTheProcessAndAReadOnlyOneRefusesWrites) {
  const fs::path folder = scratchFolder("file");
  PhDuckDbProvider provider;
  PhSqlConnectInfo info;
  info.database = (folder / "data.duckdb").string();
  PhSqlError error;
  PhSqlResult result;
  {
    auto writer = provider.connect(info, error);
    ASSERT_TRUE(writer) << error.message;
    // DuckDB locks a file to one database: a second asset on it shares it.
    auto reader = provider.connect(info, error);
    ASSERT_TRUE(reader) << error.message;
    ASSERT_TRUE(writer->execute({"CREATE TABLE t (a INTEGER)", {}},
                                PhSqlAccess::Write, result, error))
        << error.message;
    ASSERT_TRUE(writer->execute({"INSERT INTO t VALUES (7)", {}},
                                PhSqlAccess::Write, result, error));
    ASSERT_TRUE(reader->execute({"SELECT a FROM t", {}}, PhSqlAccess::Read,
                                result, error))
        << error.message;
    EXPECT_EQ(std::get<int64_t>(result.rows[0][0]), 7);
  }
  info.readOnly = true;
  auto db = provider.connect(info, error);
  ASSERT_TRUE(db) << error.message;
  EXPECT_FALSE(db->execute({"INSERT INTO t VALUES (1)", {}}, PhSqlAccess::Write,
                           result, error));
  EXPECT_EQ(error.sqlState, "25006") << error.message;
  ASSERT_TRUE(
      db->execute({"SELECT a FROM t", {}}, PhSqlAccess::Read, result, error));
  EXPECT_EQ(std::get<int64_t>(result.rows[0][0]), 7);
  db.reset();
  fs::remove_all(folder);
}

// What DuckDB is for beside the others: files read as tables.
TEST_F(DuckDbFixture, ReadsCsvAndParquetFilesAsTables) {
  const fs::path folder = scratchFolder("files");
  const std::string csv = (folder / "visits.csv").generic_string();
  const std::string parquet = (folder / "visits.parquet").generic_string();
  std::ofstream(csv) << "zone,count\nnorth,3\nsouth,5\nnorth,4\n";
  const auto sums = run("SELECT zone, sum(count) AS total FROM '" + csv +
                            "' GROUP BY zone ORDER BY zone",
                        {}, PhSqlAccess::Read);
  ASSERT_EQ(sums.rows.size(), 2u);
  EXPECT_EQ(std::get<std::string>(sums.rows[0][0]), "north");
  EXPECT_EQ(std::get<int64_t>(sums.rows[0][1]), 7); // a HUGEINT that fits
  run("COPY (SELECT * FROM '" + csv + "') TO '" + parquet +
      "' (FORMAT parquet)");
  EXPECT_EQ(std::get<int64_t>(run("SELECT count(*) FROM '" + parquet + "'", {},
                                  PhSqlAccess::Read)
                                  .rows[0][0]),
            3);
  fs::remove_all(folder);
}

TEST(PhantomDuckDB, AVectorIndexKeepsItsRecordsInATable) {
  PhTestProviders providers;
  providers.add(std::make_shared<PhDuckDbProvider>());
  const fs::path folder = scratchFolder("vectors");
  auto db = std::make_shared<PhDatabaseResource>();
  db->setDriver("DuckDB");
  db->setFile((folder / "knowledge.duckdb").string());
  {
    PhDatabaseVectorIndex index(db, "notes");
    index.add("north", "the north hall", {1.0f, 0.0f, 0.0f});
    index.add("south", "the south hall", {0.0f, 1.0f, 0.0f});
    index.add("roof", "the roof", {0.0f, 0.0f, 1.0f});
    index.add("north", "the north hall, again", {0.9f, 0.1f, 0.0f});
    EXPECT_EQ(index.size(), 3u);
    const auto found = index.search({1.0f, 0.2f, 0.0f}, 2);
    ASSERT_EQ(found.size(), 2u);
    EXPECT_EQ(found[0].id, "north");
    EXPECT_EQ(found[0].text, "the north hall, again");
    EXPECT_GT(found[0].score, 0.99f);
    EXPECT_EQ(found[1].id, "south");
  }
  EXPECT_NE(db->select("SELECT embedding FROM notes WHERE id = 'roof'", "")
                .find(R"("embedding":"[0.0,0.0,1.0]")"),
            std::string::npos);
  db.reset();
  fs::remove_all(folder);
}
