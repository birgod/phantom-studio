#include <PhEngine.hpp>
#include <db/PhSqlBind.hpp>
#include <resource/database/PhDatabaseResource.hpp>
#include "PhPostgresProvider.hpp"
#include "PhTestProviders.hpp"

#include <chrono>
#include <cstdlib>
#include <future>
#include <sstream>
#include <thread>

#include <gtest/gtest.h>

// Against a real server, named by PH_TEST_POSTGRES in libpq's own form
// ("host=127.0.0.1 port=55432 dbname=phantom user=phantom password=..."):
// skipped without one. The README says how to start one in a container.

namespace {

std::optional<PhSqlConnectInfo> server() {
  const char *given = std::getenv("PH_TEST_POSTGRES");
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

#define PH_NEED_SERVER()                                                       \
  if (!server())                                                               \
  GTEST_SKIP() << "PH_TEST_POSTGRES names no server"

struct PostgresFixture : ::testing::Test {
  PhPostgresProvider provider;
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

TEST_F(PostgresFixture, ValuesGoInAndComeBackByTheirType) {
  run("CREATE TEMP TABLE t (id serial PRIMARY KEY, n int8, small int2, x "
      "float8, s text, b bytea, flag bool, price numeric(10,2), at "
      "timestamptz, doc jsonb)");
  const auto inserted =
      run("INSERT INTO t (n, small, x, s, b, flag, price, at, doc) VALUES "
          "(:n, :small, :x, :s, :b, :flag, :price, :at, :doc)",
          {{"n", int64_t(1) << 40},
           {"small", int64_t(-3)},
           {"x", 0.1},
           {"s", std::string("日本語 'quoted'")},
           {"b", PhSqlBlob{0, 1, 255}},
           {"flag", true},
           {"price", std::string("12.30")},
           {"at", std::string("2026-12-05 10:00:00+09")},
           {"doc", std::string(R"({"zone": "north"})")}});
  EXPECT_EQ(inserted.affectedRows, 1);
  run("INSERT INTO t (n, b) VALUES (:n, :b)",
      {{"n", std::monostate{}}, {"b", PhSqlBlob{}}});

  const auto read = run("SELECT n, small, x, s, b, flag, price, "
                        "at AT TIME ZONE 'UTC' AS at, doc->>'zone' AS zone "
                        "FROM t ORDER BY id",
                        {}, PhSqlAccess::Read);
  ASSERT_EQ(read.rows.size(), 2u);
  EXPECT_EQ(read.affectedRows, -1);
  EXPECT_EQ(read.columns[0].type, "bigint");
  EXPECT_EQ(read.columns[6].type, "numeric");
  const auto &row = read.rows[0];
  EXPECT_EQ(std::get<int64_t>(row[0]), int64_t(1) << 40);
  EXPECT_EQ(std::get<int64_t>(row[1]), -3);
  EXPECT_EQ(std::get<double>(row[2]), 0.1);
  EXPECT_EQ(std::get<std::string>(row[3]), "日本語 'quoted'");
  EXPECT_EQ(std::get<PhSqlBlob>(row[4]), (PhSqlBlob{0, 1, 255}));
  EXPECT_EQ(std::get<bool>(row[5]), true);
  EXPECT_EQ(std::get<std::string>(row[6]), "12.30");
  EXPECT_EQ(std::get<std::string>(row[7]), "2026-12-05 01:00:00");
  EXPECT_EQ(std::get<std::string>(row[8]), "north");
  EXPECT_TRUE(std::holds_alternative<std::monostate>(read.rows[1][0]));
  EXPECT_EQ(std::get<PhSqlBlob>(read.rows[1][4]), PhSqlBlob{});
}

TEST_F(PostgresFixture, TextIsReadAsTheColumnWantsIt) {
  // A graph's values are mostly text: "42" goes into an integer, a number
  // into text, a name used twice is one parameter.
  run("CREATE TEMP TABLE t (n int4, s text)");
  run("INSERT INTO t VALUES (:n, :s)",
      {{"n", std::string("42")}, {"s", int64_t(7)}});
  const auto read = run("SELECT n + :n AS sum, s FROM t WHERE n = :n",
                        {{"n", std::string("42")}}, PhSqlAccess::Read);
  ASSERT_EQ(read.rows.size(), 1u);
  EXPECT_EQ(std::get<int64_t>(read.rows[0][0]), 84);
  EXPECT_EQ(std::get<std::string>(read.rows[0][1]), "7");
}

TEST_F(PostgresFixture, AReadRefusesToWriteAndTheConnectionGoesOn) {
  // Not a temporary table: PostgreSQL lets a read-only transaction write
  // those.
  run("DROP TABLE IF EXISTS phantom_test_read");
  run("CREATE TABLE phantom_test_read (a int)");
  const auto error = failure("INSERT INTO phantom_test_read VALUES (1)", {},
                             PhSqlAccess::Read);
  EXPECT_EQ(error.sqlState, "25006");
  EXPECT_FALSE(error.connectionLost);
  EXPECT_EQ(std::get<int64_t>(run("SELECT count(*) FROM phantom_test_read", {},
                                  PhSqlAccess::Read)
                                  .rows[0][0]),
            0);
  run("DROP TABLE phantom_test_read");
}

TEST_F(PostgresFixture, ErrorsCarryTheirSqlState) {
  run("CREATE TEMP TABLE t (a int UNIQUE)");
  run("INSERT INTO t VALUES (1)");
  EXPECT_EQ(failure("INSERT INTO t VALUES (1)").sqlState, "23505");
  EXPECT_EQ(failure("SELEKT 1").sqlState, "42601");
  // One statement at a time: the extended protocol takes no more.
  EXPECT_EQ(failure("SELECT 1; SELECT 2").sqlState, "42601");
}

TEST_F(PostgresFixture, AllOrNothing) {
  run("CREATE TEMP TABLE t (a int UNIQUE)");
  const std::vector<PhSqlStatement> clash = {
      {"INSERT INTO t VALUES ($1)", {int64_t(1)}},
      {"INSERT INTO t VALUES ($1)", {int64_t(1)}}};
  PhSqlResult last;
  PhSqlError error;
  EXPECT_FALSE(db->executeAll(clash, last, error));
  EXPECT_EQ(error.sqlState, "23505");
  const std::vector<PhSqlStatement> fine = {
      {"INSERT INTO t VALUES ($1)", {int64_t(1)}},
      {"INSERT INTO t VALUES ($1)", {int64_t(2)}}};
  EXPECT_TRUE(db->executeAll(fine, last, error)) << error.message;
  EXPECT_EQ(
      std::get<int64_t>(
          run("SELECT count(*) FROM t", {}, PhSqlAccess::Read).rows[0][0]),
      2);
}

TEST_F(PostgresFixture, TablesAndTheirColumns) {
  run("DROP TABLE IF EXISTS phantom_test_visitors");
  run("CREATE TABLE phantom_test_visitors (id serial, name text, seen "
      "timestamptz)");
  PhSqlError error;
  const auto tables = db->tables(error);
  EXPECT_NE(std::find(tables.begin(), tables.end(), "phantom_test_visitors"),
            tables.end());
  const auto columns = db->columns("phantom_test_visitors", error);
  ASSERT_EQ(columns.size(), 3u) << error.message;
  EXPECT_EQ(columns[2].name, "seen");
  EXPECT_EQ(columns[2].type, "timestamp with time zone");
  EXPECT_TRUE(db->columns("public.phantom_test_visitors", error).size() == 3);
  EXPECT_TRUE(db->columns("nope", error).empty());
  run("DROP TABLE phantom_test_visitors");
}

TEST_F(PostgresFixture, ALongStatementCanBeStopped) {
  std::thread stopper([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    db->cancel();
  });
  const auto error = failure("SELECT pg_sleep(30)", {}, PhSqlAccess::Read);
  stopper.join();
  EXPECT_EQ(error.sqlState, "57014");
  EXPECT_FALSE(error.connectionLost);
  EXPECT_EQ(run("SELECT 1", {}, PhSqlAccess::Read).rows.size(), 1u);
}

TEST_F(PostgresFixture, AConnectionEndedByTheServerSaysSo) {
  const auto pid = std::get<int64_t>(
      run("SELECT pg_backend_pid()::int8", {}, PhSqlAccess::Read).rows[0][0]);
  PhSqlError error;
  auto other = provider.connect(*server(), error);
  ASSERT_TRUE(other) << error.message;
  PhSqlResult result;
  ASSERT_TRUE(other->execute({"SELECT pg_terminate_backend($1)", {pid}},
                             PhSqlAccess::Write, result, error))
      << error.message;
  const auto lost = failure("SELECT 1", {}, PhSqlAccess::Read);
  EXPECT_TRUE(lost.connectionLost) << lost.message;
}

TEST(PhantomPostgreSQL, AReadOnlyConnectionCannotWriteAtAll) {
  PH_NEED_SERVER();
  PhPostgresProvider provider;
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

TEST(PhantomPostgreSQL, AWrongPasswordIsTheServersWords) {
  PH_NEED_SERVER();
  PhPostgresProvider provider;
  auto info = *server();
  info.password = "not-the-password";
  PhSqlError error;
  EXPECT_FALSE(provider.connect(info, error));
  EXPECT_NE(error.message.find("password authentication failed"),
            std::string::npos)
      << error.message;
}

// The whole way, with the password given at launch as --db-password does.
TEST(PhantomPostgreSQL, ADatabaseAssetTakesItsPasswordFromTheLaunch) {
  PH_NEED_SERVER();
  const auto info = *server();
  PhEngineConfig config;
  config.safeMode = true;
  config.gpu = PhEngineGpu::Off;
  config.display = PhEngineDisplay::Off;
  config.addDatabasePassword("test-pg=" + info.password);
  auto &engine = PhEngine::getInstance();
  ASSERT_TRUE(engine.initialize(config));
  {
    PhTestProviders providers;
    providers.add(std::make_shared<PhPostgresProvider>());
    auto db = std::make_shared<PhDatabaseResource>();
    db->setDriver("PostgreSQL");
    db->setHost(info.host);
    db->setPort(info.port);
    db->setDatabase(info.database);
    db->setUser(info.user);
    db->setCredential("test-pg");

    const std::string answer =
        db->select("SELECT :zone::text AS zone, 1 + :n AS n",
                   R"({"zone": "north", "n": 2})");
    EXPECT_NE(answer.find(R"("rows":[{"n":3,"zone":"north"}])"),
              std::string::npos)
        << answer;
    EXPECT_NE(
        db->select("CREATE TABLE phantom_test_x (a int)", "").find("25006"),
        std::string::npos);

    // Rows from a graph: together in one transaction, the names quoted, the
    // one that is refused alone.
    db->execute(R"SQL(DROP TABLE IF EXISTS "phantom test rows")SQL", "");
    db->execute(
        R"SQL(CREATE TABLE "phantom test rows" (id serial PRIMARY KEY, at float8, zone text NOT NULL))SQL",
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
        db->select(R"SQL(SELECT count(*) AS n FROM "phantom test rows")SQL", "")
            .find(R"("n":50)"),
        std::string::npos);
    db->execute(R"SQL(DROP TABLE IF EXISTS "phantom test rows")SQL", "");
  }
  engine.finalize();
}

TEST_F(PostgresFixture, NotificationsArriveOnTheChannelsListenedTo) {
  ASSERT_TRUE(provider.dialect().notifications);
  PhSqlError error;
  const std::vector<std::string> channels = {"zones", "Alarms"};
  ASSERT_TRUE(db->listen(channels, error)) << error.message;
  auto other = provider.connect(*server(), error);
  ASSERT_TRUE(other) << error.message;
  PhSqlResult result;
  for (const char *sql : {"SELECT pg_notify('zones', 'north')",
                          "SELECT pg_notify('Alarms', 'door')",
                          "SELECT pg_notify('elsewhere', 'x')"})
    ASSERT_TRUE(other->execute({sql, {}}, PhSqlAccess::Write, result, error))
        << error.message;
  std::vector<PhSqlNotification> arrived;
  for (int i = 0; i < 100 && arrived.size() < 2; ++i) {
    ASSERT_TRUE(db->notifications(arrived, error)) << error.message;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  ASSERT_EQ(arrived.size(), 2u);
  EXPECT_EQ(arrived[0].channel, "zones");
  EXPECT_EQ(arrived[0].payload, "north");
  EXPECT_EQ(arrived[1].channel, "Alarms");

  // No longer listened to, nothing more comes.
  ASSERT_TRUE(db->listen(std::vector<std::string>{"Alarms"}, error));
  ASSERT_TRUE(other->execute({"SELECT pg_notify('zones', 'south')", {}},
                             PhSqlAccess::Write, result, error));
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  arrived.clear();
  ASSERT_TRUE(db->notifications(arrived, error));
  EXPECT_TRUE(arrived.empty());
}

TEST(PhantomPostgreSQL, AReadOnlyConnectionStillListens) {
  PH_NEED_SERVER();
  PhPostgresProvider provider;
  auto info = *server();
  info.readOnly = true;
  PhSqlError error;
  auto db = provider.connect(info, error);
  ASSERT_TRUE(db) << error.message;
  const std::vector<std::string> channels = {"zones"};
  EXPECT_TRUE(db->listen(channels, error)) << error.message;
}

// A knowledge base's records in a table, searched by the server.
TEST(PhantomPostgreSQL, AVectorIndexKeepsItsRecordsInATable) {
  PH_NEED_SERVER();
  const auto info = *server();
  PhEngineConfig config;
  config.safeMode = true;
  config.gpu = PhEngineGpu::Off;
  config.display = PhEngineDisplay::Off;
  config.addDatabasePassword("test-pg=" + info.password);
  auto &engine = PhEngine::getInstance();
  ASSERT_TRUE(engine.initialize(config));
  std::string skipped;
  {
    PhTestProviders providers;
    providers.add(std::make_shared<PhPostgresProvider>());
    auto db = std::make_shared<PhDatabaseResource>();
    db->setDriver("PostgreSQL");
    db->setHost(info.host);
    db->setPort(info.port);
    db->setDatabase(info.database);
    db->setUser(info.user);
    db->setCredential("test-pg");
    // pgvector is an extension: postgres:16 has none, pgvector/pgvector does.
    if (db->execute("CREATE EXTENSION IF NOT EXISTS vector", "")
            .find("error") != std::string::npos) {
      skipped = "the server has no pgvector";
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
