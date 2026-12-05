#include <PhEngine.hpp>
#include <db/PhSqlBind.hpp>
#include <resource/database/PhDatabaseResource.hpp>
#include "PhMariaDbProvider.hpp"
#include "PhTestProviders.hpp"

#include <chrono>
#include <cstdlib>
#include <future>
#include <sstream>
#include <thread>

#include <gtest/gtest.h>
#include <mysql.h>

// Against a real server, named by PH_TEST_MARIADB in the same words as
// libpq's ("host=127.0.0.1 port=53306 dbname=phantom user=phantom
// password=..."): skipped without one. The README says how to start one in a
// container.

namespace {

std::optional<PhSqlConnectInfo> server() {
  const char *given = std::getenv("PH_TEST_MARIADB");
  if (!given || !*given)
    return std::nullopt;
  PhSqlConnectInfo info;
  std::istringstream words(given);
  std::string word;
  while (words >> word) {
    const size_t equals = word.find('=');
    if (equals == std::string::npos)
      continue;
    const std::string key = word.substr(0, equals);
    const std::string value = word.substr(equals + 1);
    if (key == "host")
      info.host = value;
    else if (key == "port")
      info.port = std::stoi(value);
    else if (key == "dbname")
      info.database = value;
    else if (key == "user")
      info.user = value;
    else if (key == "password")
      info.password = value;
    else
      info.options[key] = value;
  }
  return info;
}

// The library is set up once, as the plugin does.
struct Library : ::testing::Environment {
  void SetUp() override { mysql_library_init(0, nullptr, nullptr); }
  void TearDown() override { mysql_library_end(); }
};
const auto *const kLibrary = ::testing::AddGlobalTestEnvironment(new Library);

#define PH_NEED_SERVER()                                                       \
  if (!server())                                                               \
  GTEST_SKIP() << "PH_TEST_MARIADB names no server"

struct MariaDbFixture : ::testing::Test {
  PhMariaDbProvider provider;
  std::unique_ptr<PhSqlConnection> db;

  void SetUp() override {
    PH_NEED_SERVER();
    PhSqlError error;
    db = provider.connect(*server(), error);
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

  PhSqlError failure(const std::string &sql, PhSqlArgs args = {},
                     PhSqlAccess access = PhSqlAccess::Write) {
    PhSqlResult result;
    PhSqlError error;
    const auto statement =
        phSqlStatement(phSqlBind(sql, provider.dialect()), args);
    EXPECT_FALSE(db->execute(statement, access, result, error)) << sql;
    return error;
  }
};

} // namespace

TEST_F(MariaDbFixture, ValuesGoInAndComeBackByTheirType) {
  run("CREATE TEMPORARY TABLE t (id int AUTO_INCREMENT PRIMARY KEY, n "
      "bigint, small smallint, x double, s text, b blob, flag bool, price "
      "decimal(10,2), at datetime, doc json, u bigint unsigned)");
  const auto inserted =
      run("INSERT INTO t (n, small, x, s, b, flag, price, at, doc, u) VALUES "
          "(:n, :small, :x, :s, :b, :flag, :price, :at, :doc, :u)",
          {{"n", int64_t(1) << 40},
           {"small", int64_t(-3)},
           {"x", 0.1},
           {"s", std::string("日本語 'quoted' \\ 🎉")},
           {"b", PhSqlBlob{0, 1, 255}},
           {"flag", true},
           {"price", std::string("12.30")},
           {"at", std::string("2026-12-05 10:00:00")},
           {"doc", std::string(R"({"zone": "north"})")},
           {"u", int64_t(7)}});
  EXPECT_EQ(inserted.affectedRows, 1);
  EXPECT_EQ(inserted.lastInsertId, 1);
  const auto second = run("INSERT INTO t (n, b) VALUES (:n, :b)",
                          {{"n", std::monostate{}}, {"b", PhSqlBlob{}}});
  EXPECT_EQ(second.lastInsertId, 2);

  const auto read =
      run("SELECT n, small, x, s, b, flag, price, at, "
          "JSON_VALUE(doc, '$.zone') AS zone, u FROM t ORDER BY id",
          {}, PhSqlAccess::Read);
  ASSERT_EQ(read.rows.size(), 2u);
  EXPECT_EQ(read.affectedRows, -1);
  EXPECT_FALSE(read.lastInsertId);
  EXPECT_EQ(read.columns[0].type, "BIGINT");
  EXPECT_EQ(read.columns[4].type, "BLOB");
  EXPECT_EQ(read.columns[5].type, "BOOL");
  EXPECT_EQ(read.columns[6].type, "DECIMAL");
  const auto &row = read.rows[0];
  EXPECT_EQ(std::get<int64_t>(row[0]), int64_t(1) << 40);
  EXPECT_EQ(std::get<int64_t>(row[1]), -3);
  EXPECT_EQ(std::get<double>(row[2]), 0.1);
  EXPECT_EQ(std::get<std::string>(row[3]), "日本語 'quoted' \\ 🎉");
  EXPECT_EQ(std::get<PhSqlBlob>(row[4]), (PhSqlBlob{0, 1, 255}));
  EXPECT_EQ(std::get<bool>(row[5]), true);
  EXPECT_EQ(std::get<std::string>(row[6]), "12.30");
  EXPECT_EQ(std::get<std::string>(row[7]), "2026-12-05 10:00:00");
  EXPECT_EQ(std::get<std::string>(row[8]), "north");
  EXPECT_EQ(std::get<int64_t>(row[9]), 7);
  EXPECT_TRUE(std::holds_alternative<std::monostate>(read.rows[1][0]));
  EXPECT_EQ(std::get<PhSqlBlob>(read.rows[1][4]), PhSqlBlob{});
}

TEST_F(MariaDbFixture, LongValuesComeBackWhole) {
  run("CREATE TEMPORARY TABLE t (s longtext, b longblob)");
  const std::string text(1 << 20, 'x');
  const PhSqlBlob bytes(300000, 7);
  run("INSERT INTO t VALUES (:s, :b)", {{"s", text}, {"b", bytes}});
  run("INSERT INTO t VALUES ('short', NULL)");
  const auto read =
      run("SELECT s, b FROM t ORDER BY length(s) DESC", {}, PhSqlAccess::Read);
  ASSERT_EQ(read.rows.size(), 2u);
  EXPECT_EQ(std::get<std::string>(read.rows[0][0]), text);
  EXPECT_EQ(std::get<PhSqlBlob>(read.rows[0][1]), bytes);
  EXPECT_EQ(std::get<std::string>(read.rows[1][0]), "short");
}

TEST_F(MariaDbFixture, TextIsReadAsTheColumnWantsIt) {
  run("CREATE TEMPORARY TABLE t (n int, s text)");
  run("INSERT INTO t VALUES (:n, :s)",
      {{"n", std::string("42")}, {"s", int64_t(7)}});
  const auto read = run("SELECT n + :n AS sum, s FROM t WHERE n = :n",
                        {{"n", int64_t(42)}}, PhSqlAccess::Read);
  ASSERT_EQ(read.rows.size(), 1u);
  EXPECT_EQ(std::get<int64_t>(read.rows[0][0]), 84);
  EXPECT_EQ(std::get<std::string>(read.rows[0][1]), "7");
}

TEST_F(MariaDbFixture, AReadRefusesToWriteAndTheConnectionGoesOn) {
  // Not a temporary table: those may be written in a read-only transaction.
  run("DROP TABLE IF EXISTS phantom_test_read");
  run("CREATE TABLE phantom_test_read (a int)");
  const auto error = failure("INSERT INTO phantom_test_read VALUES (1)", {},
                             PhSqlAccess::Read);
  EXPECT_EQ(error.sqlState, "25006");
  EXPECT_FALSE(error.connectionLost);
  // DDL commits the transaction it is in; the session's read-only still
  // refuses it.
  EXPECT_EQ(
      failure("CREATE TABLE phantom_test_t (a int)", {}, PhSqlAccess::Read)
          .sqlState,
      "25006");
  EXPECT_EQ(std::get<int64_t>(run("SELECT count(*) FROM phantom_test_read", {},
                                  PhSqlAccess::Read)
                                  .rows[0][0]),
            0);
  // And a write after it is a write again.
  run("INSERT INTO phantom_test_read VALUES (1)");
  run("DROP TABLE phantom_test_read");
}

TEST_F(MariaDbFixture, ErrorsCarryTheirSqlState) {
  run("CREATE TEMPORARY TABLE t (a int UNIQUE)");
  run("INSERT INTO t VALUES (1)");
  EXPECT_EQ(failure("INSERT INTO t VALUES (1)").sqlState, "23000");
  EXPECT_EQ(failure("SELEKT 1").sqlState, "42000");
  // One statement at a time: a prepared statement takes no more.
  EXPECT_EQ(failure("SELECT 1; SELECT 2").sqlState, "42000");
}

TEST_F(MariaDbFixture, AllOrNothing) {
  run("CREATE TEMPORARY TABLE t (a int UNIQUE)");
  const std::vector<PhSqlStatement> clash = {
      {"INSERT INTO t VALUES (?)", {int64_t(1)}},
      {"INSERT INTO t VALUES (?)", {int64_t(1)}}};
  PhSqlResult last;
  PhSqlError error;
  EXPECT_FALSE(db->executeAll(clash, last, error));
  EXPECT_EQ(error.sqlState, "23000");
  const std::vector<PhSqlStatement> fine = {
      {"INSERT INTO t VALUES (?)", {int64_t(1)}},
      {"INSERT INTO t VALUES (?)", {int64_t(2)}}};
  EXPECT_TRUE(db->executeAll(fine, last, error)) << error.message;
  EXPECT_EQ(
      std::get<int64_t>(
          run("SELECT count(*) FROM t", {}, PhSqlAccess::Read).rows[0][0]),
      2);
}

TEST_F(MariaDbFixture, TablesAndTheirColumns) {
  run("DROP TABLE IF EXISTS phantom_test_visitors");
  run("CREATE TABLE phantom_test_visitors (id int AUTO_INCREMENT PRIMARY KEY, "
      "name varchar(64), seen datetime)");
  PhSqlError error;
  const auto tables = db->tables(error);
  EXPECT_NE(std::find(tables.begin(), tables.end(), "phantom_test_visitors"),
            tables.end());
  const auto columns = db->columns("phantom_test_visitors", error);
  ASSERT_EQ(columns.size(), 3u) << error.message;
  EXPECT_EQ(columns[1].name, "name");
  EXPECT_EQ(columns[1].type, "varchar(64)");
  EXPECT_TRUE(db->columns("nope", error).empty());
  run("DROP TABLE phantom_test_visitors");
}

TEST_F(MariaDbFixture, ALongStatementCanBeStopped) {
  std::thread stopper([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    db->cancel();
  });
  const auto started = std::chrono::steady_clock::now();
  const auto error = failure("SELECT SLEEP(30)", {}, PhSqlAccess::Read);
  stopper.join();
  // SLEEP() answers 1 when it is stopped rather than failing, so how long it
  // took tells.
  EXPECT_LT(std::chrono::steady_clock::now() - started,
            std::chrono::seconds(10));
  EXPECT_FALSE(error.connectionLost);
  EXPECT_EQ(run("SELECT 1", {}, PhSqlAccess::Read).rows.size(), 1u);
}

TEST_F(MariaDbFixture, AConnectionEndedByTheServerSaysSo) {
  const auto id = std::get<int64_t>(
      run("SELECT CONNECTION_ID()", {}, PhSqlAccess::Read).rows[0][0]);
  PhSqlError error;
  auto other = provider.connect(*server(), error);
  ASSERT_TRUE(other) << error.message;
  PhSqlResult result;
  ASSERT_TRUE(other->execute({"KILL CONNECTION " + std::to_string(id), {}},
                             PhSqlAccess::Write, result, error))
      << error.message;
  const auto lost = failure("SELECT 1", {}, PhSqlAccess::Read);
  EXPECT_TRUE(lost.connectionLost) << lost.message;
  EXPECT_FALSE(db->ping(error));
  EXPECT_TRUE(error.connectionLost);
}

TEST(PhantomMariaDB, AReadOnlyConnectionCannotWriteAtAll) {
  PH_NEED_SERVER();
  PhMariaDbProvider provider;
  auto info = *server();
  info.readOnly = true;
  PhSqlError error;
  auto db = provider.connect(info, error);
  ASSERT_TRUE(db) << error.message;
  PhSqlResult result;
  EXPECT_FALSE(db->execute({"CREATE TABLE phantom_test_t (a int)", {}},
                           PhSqlAccess::Write, result, error));
  EXPECT_EQ(error.sqlState, "25006");
}

TEST(PhantomMariaDB, AnUnknownOptionNamesTheKnownOnes) {
  PH_NEED_SERVER();
  PhMariaDbProvider provider;
  auto info = *server();
  info.options["sslmode"] = "require";
  PhSqlError error;
  EXPECT_FALSE(provider.connect(info, error));
  EXPECT_NE(error.message.find("ssl_verify_server_cert"), std::string::npos)
      << error.message;
}

TEST(PhantomMariaDB, AWrongPasswordIsTheServersWords) {
  PH_NEED_SERVER();
  PhMariaDbProvider provider;
  auto info = *server();
  info.password = "not-the-password";
  PhSqlError error;
  EXPECT_FALSE(provider.connect(info, error));
  EXPECT_NE(error.message.find("Access denied"), std::string::npos)
      << error.message;
}

// The whole way, with the password given at launch as --db-password does.
TEST(PhantomMariaDB, ADatabaseAssetTakesItsPasswordFromTheLaunch) {
  PH_NEED_SERVER();
  const auto info = *server();
  PhEngineConfig config;
  config.safeMode = true;
  config.gpu = PhEngineGpu::Off;
  config.display = PhEngineDisplay::Off;
  config.addDatabasePassword("test-maria=" + info.password);
  auto &engine = PhEngine::getInstance();
  ASSERT_TRUE(engine.initialize(config));
  {
    PhTestProviders providers;
    providers.add(std::make_shared<PhMariaDbProvider>());
    auto db = std::make_shared<PhDatabaseResource>();
    db->setDriver("MariaDB");
    db->setHost(info.host);
    db->setPort(info.port);
    db->setDatabase(info.database);
    db->setUser(info.user);
    db->setCredential("test-maria");

    const std::string answer = db->select("SELECT :zone AS zone, 1 + :n AS n",
                                          R"({"zone": "north", "n": 2})");
    EXPECT_NE(answer.find(R"("rows":[{"n":3,"zone":"north"}])"),
              std::string::npos)
        << answer;
    EXPECT_NE(
        db->select("CREATE TABLE phantom_test_x (a int)", "").find("25006"),
        std::string::npos);

    // Rows from a graph: together in one transaction, the names quoted, the
    // one that is refused alone.
    db->execute(R"SQL(DROP TABLE IF EXISTS `phantom test rows`)SQL", "");
    db->execute(
        R"SQL(CREATE TABLE `phantom test rows` (id int AUTO_INCREMENT PRIMARY KEY, at double, zone text NOT NULL))SQL",
        "");
    db->enable();
    std::vector<std::future<PhDatabaseResource::Outcome>> rows;
    for (int i = 0; i < 50; ++i)
      rows.push_back(db->insert("phantom test rows", {"at", "zone"},
                                {i * 1.0, std::string("north")}));
    auto bad = db->insert("phantom test rows", {"at", "zone"},
                          {1.0, std::monostate{}});
    for (auto &row : rows) {
      const auto outcome = row.get();
      EXPECT_TRUE(outcome.ok) << outcome.error.message;
    }
    EXPECT_FALSE(bad.get().ok);
    db->disable();
    EXPECT_NE(
        db->select(R"SQL(SELECT count(*) AS n FROM `phantom test rows`)SQL", "")
            .find(R"("n":50)"),
        std::string::npos);
    db->execute(R"SQL(DROP TABLE IF EXISTS `phantom test rows`)SQL", "");
  }
  engine.finalize();
}

// A knowledge base's records in a table, searched by the server.
TEST(PhantomMariaDB, AVectorIndexKeepsItsRecordsInATable) {
  PH_NEED_SERVER();
  const auto info = *server();
  PhEngineConfig config;
  config.safeMode = true;
  config.gpu = PhEngineGpu::Off;
  config.display = PhEngineDisplay::Off;
  config.addDatabasePassword("test-maria=" + info.password);
  auto &engine = PhEngine::getInstance();
  ASSERT_TRUE(engine.initialize(config));
  std::string skipped;
  {
    PhTestProviders providers;
    providers.add(std::make_shared<PhMariaDbProvider>());
    auto db = std::make_shared<PhDatabaseResource>();
    db->setDriver("MariaDB");
    db->setHost(info.host);
    db->setPort(info.port);
    db->setDatabase(info.database);
    db->setUser(info.user);
    db->setCredential("test-maria");
    // VECTOR is MariaDB 11.7's.
    if (db->select("SELECT VEC_FromText('[1]') IS NOT NULL AS v", "")
            .find("error") != std::string::npos) {
      skipped = "the server has no VECTOR (MariaDB 11.7 and later)";
    } else {
      db->execute("DROP TABLE IF EXISTS phantom_test_notes", "");
      PhDatabaseVectorIndex index(db, "phantom_test_notes");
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
      db->execute("DROP TABLE IF EXISTS phantom_test_notes", "");
    }
  }
  engine.finalize();
  if (!skipped.empty())
    GTEST_SKIP() << skipped;
}
