#include <db/PhSqlBind.hpp>
#include <device/sensor/PhSensors.hpp>
#include <os/PhFilePath.hpp>
#include <resource/database/PhDatabaseResource.hpp>
#include <resource/database/PhSensorLoggerResource.hpp>
#include <resource/device/PhSimulatedImuResource.hpp>
#include "PhSqliteProvider.hpp"
#include "PhTestProviders.hpp"

#include <chrono>
#include <filesystem>
#include <thread>

#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

PhSqlConnectInfo memory() {
  PhSqlConnectInfo info;
  info.database = ":memory:";
  return info;
}

struct SqliteFixture : ::testing::Test {
  PhSqliteProvider provider;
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
};

fs::path scratchFolder(const std::string &name) {
  const fs::path folder =
      fs::temp_directory_path() /
      ("PhantomSQLiteTest-" + name + "-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::create_directories(folder);
  return folder;
}

} // namespace

TEST_F(SqliteFixture, ValuesGoInAndComeBackAsTheyWere) {
  run("CREATE TABLE t (id INTEGER PRIMARY KEY, n INTEGER, x REAL, s TEXT, "
      "b BLOB, flag BOOLEAN)");
  const auto inserted =
      run("INSERT INTO t (n, x, s, b, flag) VALUES (:n, :x, :s, :b, :flag)",
          {{"n", int64_t(1) << 40},
           {"x", 0.25},
           {"s", std::string("日本語")},
           {"b", PhSqlBlob{0, 1, 255}},
           {"flag", true}});
  EXPECT_EQ(inserted.affectedRows, 1);
  ASSERT_TRUE(inserted.lastInsertId);
  EXPECT_EQ(*inserted.lastInsertId, 1);

  run("INSERT INTO t (n, s, b) VALUES (:n, :s, :b)",
      {{"n", std::monostate{}}, {"s", std::string()}, {"b", PhSqlBlob{}}});

  const auto read =
      run("SELECT n, x, s, b, flag FROM t ORDER BY id", {}, PhSqlAccess::Read);
  ASSERT_EQ(read.rows.size(), 2u);
  EXPECT_EQ(read.columns[0].name, "n");
  EXPECT_EQ(read.columns[0].type, "INTEGER");
  EXPECT_EQ(std::get<int64_t>(read.rows[0][0]), int64_t(1) << 40);
  EXPECT_EQ(std::get<double>(read.rows[0][1]), 0.25);
  EXPECT_EQ(std::get<std::string>(read.rows[0][2]), "日本語");
  EXPECT_EQ(std::get<PhSqlBlob>(read.rows[0][3]), (PhSqlBlob{0, 1, 255}));
  EXPECT_EQ(std::get<bool>(read.rows[0][4]), true);
  EXPECT_TRUE(std::holds_alternative<std::monostate>(read.rows[1][0]));
  EXPECT_EQ(std::get<std::string>(read.rows[1][2]), "");
  // An empty blob is a blob, not NULL.
  EXPECT_EQ(std::get<PhSqlBlob>(read.rows[1][3]), PhSqlBlob{});
  EXPECT_EQ(read.affectedRows, -1);
}

TEST_F(SqliteFixture, AReadRefusesAStatementThatWrites) {
  run("CREATE TABLE t (a)");
  const auto error = failure("INSERT INTO t VALUES (1)", PhSqlAccess::Read);
  EXPECT_EQ(error.sqlState, "25006");
  EXPECT_TRUE(run("SELECT count(*) FROM t", {}, PhSqlAccess::Read).rows[0][0] ==
              PhSqlValue(int64_t(0)));
}

TEST_F(SqliteFixture, OneStatementAtATimeThoughACommentMayFollow) {
  run("CREATE TABLE t (a)");
  EXPECT_NE(failure("INSERT INTO t VALUES (1); DROP TABLE t")
                .message.find("One statement"),
            std::string::npos);
  run("INSERT INTO t VALUES (1); -- the end");
  EXPECT_EQ(run("SELECT a FROM t", {}, PhSqlAccess::Read).rows.size(), 1u);
}

TEST_F(SqliteFixture, ErrorsCarryTheirSqlState) {
  run("CREATE TABLE t (a UNIQUE)");
  run("INSERT INTO t VALUES (1)");
  EXPECT_EQ(failure("INSERT INTO t VALUES (1)").sqlState, "23000");
  const auto syntax = failure("SELEKT 1");
  EXPECT_NE(syntax.message.find("syntax"), std::string::npos);
  EXPECT_FALSE(syntax.connectionLost);
}

TEST_F(SqliteFixture, AllOrNothing) {
  run("CREATE TABLE t (a UNIQUE)");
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

TEST_F(SqliteFixture, TablesAndTheirColumns) {
  run("CREATE TABLE visitors (id INTEGER, name TEXT)");
  run("CREATE VIEW names AS SELECT name FROM visitors");
  PhSqlError error;
  EXPECT_EQ(db->tables(error), (std::vector<std::string>{"names", "visitors"}));
  const auto columns = db->columns("visitors", error);
  ASSERT_EQ(columns.size(), 2u);
  EXPECT_EQ(columns[1].name, "name");
  EXPECT_EQ(columns[1].type, "TEXT");
  EXPECT_TRUE(db->columns("nope", error).empty());
  EXPECT_FALSE(error.message.empty());
}

TEST_F(SqliteFixture, ALongStatementCanBeStopped) {
  std::thread stopper([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    db->cancel();
  });
  const auto error =
      failure("WITH RECURSIVE c(x) AS (SELECT 1 UNION ALL SELECT x + 1 FROM c) "
              "SELECT count(*) FROM c",
              PhSqlAccess::Read);
  stopper.join();
  EXPECT_EQ(error.sqlState, "57014");
  // The connection goes on.
  EXPECT_EQ(run("SELECT 1", {}, PhSqlAccess::Read).rows.size(), 1u);
}

TEST(PhantomSQLite, AFileIsInWalAndAReadOnlyOneRefusesWrites) {
  const fs::path folder = scratchFolder("file");
  PhSqliteProvider provider;
  PhSqlConnectInfo info;
  info.database = (folder / "data.sqlite").string();
  PhSqlError error;
  {
    auto db = provider.connect(info, error);
    ASSERT_TRUE(db) << error.message;
    PhSqlResult result;
    // A pragma may set as well as read, so SQLite does not count it as a read.
    ASSERT_TRUE(db->execute({"PRAGMA journal_mode", {}}, PhSqlAccess::Write,
                            result, error));
    EXPECT_EQ(std::get<std::string>(result.rows[0][0]), "wal");
    ASSERT_TRUE(db->execute({"CREATE TABLE t (a)", {}}, PhSqlAccess::Write,
                            result, error));
  }
  info.readOnly = true;
  auto db = provider.connect(info, error);
  ASSERT_TRUE(db) << error.message;
  PhSqlResult result;
  EXPECT_FALSE(db->execute({"INSERT INTO t VALUES (1)", {}}, PhSqlAccess::Write,
                           result, error));
  EXPECT_EQ(error.sqlState, "25006");
  db.reset();
  fs::remove_all(folder);
}

TEST(PhantomSQLite, AnOptionIsAPragmaAndNothingElse) {
  PhSqliteProvider provider;
  PhSqlConnectInfo info = memory();
  info.options = {{"cache_size", "-4000"}};
  PhSqlError error;
  auto db = provider.connect(info, error);
  ASSERT_TRUE(db) << error.message;
  PhSqlResult result;
  ASSERT_TRUE(db->execute({"PRAGMA cache_size", {}}, PhSqlAccess::Write, result,
                          error));
  EXPECT_EQ(std::get<int64_t>(result.rows[0][0]), -4000);

  info.options = {{"cache_size", "1; DROP TABLE x"}};
  EXPECT_FALSE(provider.connect(info, error));
  EXPECT_NE(error.message.find("not a pragma"), std::string::npos);
}

// The whole way: an asset in a project folder, asked as a script or the MCP
// tools ask it.
TEST(PhantomSQLite, ADatabaseAssetMakesItsFileAndAnswersInJson) {
  PhTestProviders providers;
  providers.add(std::make_shared<PhSqliteProvider>());
  const fs::path folder = scratchFolder("asset");
  auto db = std::make_shared<PhDatabaseResource>();
  db->setDriver("SQLite");
  db->setFile((folder / "nested" / "show.sqlite").string());

  EXPECT_EQ(db->execute("CREATE TABLE visits (id INTEGER PRIMARY KEY, zone "
                        "TEXT, at REAL)",
                        ""),
            R"({"affected":0,"columns":[],"rows":[]})");
  const std::string inserted =
      db->execute("INSERT INTO visits (zone, at) VALUES (:zone, :at)",
                  R"({"zone": "north", "at": 12.5})");
  EXPECT_NE(inserted.find(R"("insertId":1)"), std::string::npos) << inserted;
  EXPECT_EQ(
      db->select("SELECT zone, at FROM visits WHERE zone = :zone",
                 R"({"zone": "north"})"),
      R"({"columns":[{"name":"zone","type":"TEXT"},)"
      R"({"name":"at","type":"REAL"}],"rows":[{"at":12.5,"zone":"north"}]})");
  EXPECT_NE(db->select("DELETE FROM visits", "").find("error"),
            std::string::npos);
  EXPECT_EQ(db->tables(), (std::vector<std::string>{"visits"}));
  EXPECT_TRUE(fs::exists(folder / "nested" / "show.sqlite"));
  db.reset();
  fs::remove_all(folder);
}

// A shipped app's database: the project's file is where it starts, this
// machine's copy is what it writes.
TEST(PhantomSQLite, UserDataWritesACopyAndLeavesTheProjectsFile) {
  PhTestProviders providers;
  providers.add(std::make_shared<PhSqliteProvider>());
  const fs::path folder = scratchFolder("userdata");
  const fs::path project = folder / "project";
  const fs::path user = folder / "user";
  const auto oldProject = PhFilePath::projectRoot();
  const auto oldUser = PhFilePath::userRoot();
  PhFilePath::setProjectRoot(project);
  PhFilePath::setUserRoot(user);
  {
    auto original = std::make_shared<PhDatabaseResource>();
    original->setDriver("SQLite");
    original->setFile("project://data/show.sqlite");
    original->execute("CREATE TABLE visits (zone TEXT)", "");
    original->execute("INSERT INTO visits VALUES ('north')", "");
  }

  auto db = std::make_shared<PhDatabaseResource>();
  db->setDriver("SQLite");
  db->setFile("project://data/show.sqlite");
  db->setLocation(PhDatabaseLocation::UserData);
  const fs::path copy = db->getOpenedFile();
  EXPECT_EQ(copy.parent_path().parent_path().parent_path(), user / "databases")
      << copy;
  EXPECT_EQ(copy.filename(), "show.sqlite");
  EXPECT_FALSE(fs::exists(copy));

  db->execute("INSERT INTO visits VALUES ('south')", "");
  EXPECT_TRUE(fs::exists(copy));
  EXPECT_NE(db->select("SELECT count(*) AS n FROM visits", "").find(R"("n":2)"),
            std::string::npos);
  // Made once: the copy is not made again over what was written.
  db->setReadOnly(true);
  EXPECT_NE(db->select("SELECT count(*) AS n FROM visits", "").find(R"("n":2)"),
            std::string::npos);

  db->setLocation(PhDatabaseLocation::Project);
  EXPECT_NE(db->select("SELECT count(*) AS n FROM visits", "").find(R"("n":1)"),
            std::string::npos);

  db.reset();
  PhFilePath::setProjectRoot(oldProject);
  PhFilePath::setUserRoot(oldUser);
  fs::remove_all(folder);
}

// Rows from a graph: one transaction for those asked together, the names
// quoted, a value per column.
TEST(PhantomSQLite, RowsGoInTogether) {
  PhTestProviders providers;
  providers.add(std::make_shared<PhSqliteProvider>());
  const fs::path folder = scratchFolder("rows");
  auto db = std::make_shared<PhDatabaseResource>();
  db->setDriver("SQLite");
  db->setFile((folder / "log.sqlite").string());
  db->execute("CREATE TABLE \"sensor log\" (id INTEGER PRIMARY KEY, \"at\" "
              "REAL, value REAL, zone TEXT NOT NULL)",
              "");
  db->enable();
  std::vector<std::future<PhDatabaseResource::Outcome>> rows;
  for (int i = 0; i < 100; ++i)
    rows.push_back(db->insert("sensor log", {"at", "value", "zone"},
                              {i * 0.01, i * 2.0, std::string("north")}));
  auto bad = db->insert("sensor log", {"at", "zone"}, {1.0, std::monostate{}});
  for (auto &row : rows) {
    const auto outcome = row.get();
    EXPECT_TRUE(outcome.ok) << outcome.error.message;
  }
  const auto refused = bad.get();
  EXPECT_FALSE(refused.ok);
  EXPECT_EQ(refused.error.sqlState, "23000");
  db->disable();
  EXPECT_NE(db->select("SELECT count(*) AS n, sum(value) AS total FROM "
                       "\"sensor log\"",
                       "")
                .find(R"("n":100,"total":9900.0)"),
            std::string::npos);
  db.reset();
  fs::remove_all(folder);
}

TEST_F(SqliteFixture, VectorsAreComparedByCosine) {
  PhSqlResult result;
  PhSqlError error;
  ASSERT_TRUE(db->execute({"SELECT vec_distance_cosine('[1, 0]', '[0, 1]'), "
                           "vec_distance_cosine('[1,1]', '[2,2]'), "
                           "vec_distance_cosine(NULL, '[1]')",
                           {}},
                          PhSqlAccess::Read, result, error))
      << error.message;
  EXPECT_NEAR(std::get<double>(result.rows[0][0]), 1.0, 1e-9);
  EXPECT_NEAR(std::get<double>(result.rows[0][1]), 0.0, 1e-9);
  EXPECT_TRUE(std::holds_alternative<std::monostate>(result.rows[0][2]));
  EXPECT_FALSE(db->execute({"SELECT vec_distance_cosine('[1]', '[1, 2]')", {}},
                           PhSqlAccess::Read, result, error));
  EXPECT_NE(error.message.find("different lengths"), std::string::npos);
}

// A knowledge base's records in a table, searched by the database.
TEST(PhantomSQLite, AVectorIndexKeepsItsRecordsInATable) {
  PhTestProviders providers;
  providers.add(std::make_shared<PhSqliteProvider>());
  const fs::path folder = scratchFolder("vectors");
  auto db = std::make_shared<PhDatabaseResource>();
  db->setDriver("SQLite");
  db->setFile((folder / "knowledge.sqlite").string());
  {
    PhDatabaseVectorIndex index(db, "notes");
    EXPECT_EQ(index.size(), 0u); // not made yet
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
  // Another index on the same table finds them: they outlive it.
  PhDatabaseVectorIndex again(db, "notes");
  EXPECT_EQ(again.size(), 3u);
  again.clear();
  EXPECT_EQ(again.size(), 0u);
  db.reset();
  fs::remove_all(folder);
}

// A conversation is rows of a table, read back in the order they were said.
TEST(PhantomSQLite, AConversationKeepsItsMessagesInATable) {
  PhTestProviders providers;
  providers.add(std::make_shared<PhSqliteProvider>());
  const fs::path folder = scratchFolder("conversations");
  auto db = std::make_shared<PhDatabaseResource>();
  db->setDriver("SQLite");
  db->setFile((folder / "memory.sqlite").string());
  {
    PhDatabaseConversationStore store(db, "chat");
    EXPECT_TRUE(store.load("a", 10).empty()); // not made yet
    for (int i = 0; i < 3; ++i)
      store.append("a", {{PhAiRole::User, "q" + std::to_string(i)},
                         {PhAiRole::Assistant, "r" + std::to_string(i)}});
    store.append("b", {{PhAiRole::User, "other"}});
    const auto last = store.load("a", 3);
    ASSERT_EQ(last.size(), 3u);
    EXPECT_EQ(last[0].content, "r1");
    EXPECT_EQ(last[0].role, PhAiRole::Assistant);
    EXPECT_EQ(last[2].content, "r2");
    EXPECT_THROW(PhDatabaseConversationStore(db, "chat; drop"),
                 std::runtime_error);
  }
  PhDatabaseConversationStore again(db, "chat");
  EXPECT_EQ(again.load("a", 100).size(), 6u);
  again.clear("a");
  EXPECT_TRUE(again.load("a", 100).empty());
  EXPECT_EQ(again.load("b", 100).size(), 1u);
  db.reset();
  fs::remove_all(folder);
}

// Every sample of a device, a row each, its values as JSON.
TEST(PhantomSQLite, ASensorLoggerWritesEverySample) {
  PhTestProviders providers;
  providers.add(std::make_shared<PhSqliteProvider>());
  const fs::path folder = scratchFolder("logger");
  auto db = std::make_shared<PhDatabaseResource>();
  db->setDriver("SQLite");
  db->setFile((folder / "log.sqlite").string());
  auto imu = std::make_shared<PhSimulatedImuResource>();
  imu->setName("Body IMU");
  auto logger = std::make_shared<PhSensorLoggerResource>();
  logger->setDevice(imu);
  logger->setDatabase(db);
  logger->setTable("imu log");
  logger->startLogging();
  ASSERT_TRUE(logger->isLogging());

  auto sensor = std::dynamic_pointer_cast<PhImuSensor>(imu->getSensors()[0]);
  ASSERT_TRUE(sensor);
  // Samples count from when the logger first sees the sensor: wait for it.
  const auto statusHas = [&](const std::string &text) {
    for (int i = 0; i < 300; ++i) {
      if (logger->getStatus().message.find(text) != std::string::npos)
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
  };
  ASSERT_TRUE(statusHas("Logging: 0 rows")) << logger->getStatus().message;
  for (int i = 0; i < 5; ++i) {
    PhImuFrame frame;
    frame.accel = PhVector3f(0.0f, 9.8f, float(i));
    frame.hasAccel = true;
    sensor->publish(frame);
  }
  std::string counted;
  for (int i = 0; i < 300; ++i) {
    counted = db->select("SELECT count(*) AS n FROM \"imu log\"", "");
    if (counted.find(R"("n":5)") != std::string::npos)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_NE(counted.find(R"("n":5)"), std::string::npos) << counted;
  EXPECT_TRUE(statusHas("Logging: 5 rows")) << logger->getStatus().message;
  logger->stopLogging();

  const std::string last = db->select(
      "SELECT device, sensor, kind, json_extract(data, '$.accelz') AS z, "
      "time_ns > 1700000000000000000 AS recent FROM \"imu log\" ORDER BY "
      "time_ns DESC LIMIT 1",
      "");
  EXPECT_NE(last.find(R"("device":"Body IMU")"), std::string::npos) << last;
  EXPECT_NE(last.find(R"("kind":"Imu")"), std::string::npos) << last;
  EXPECT_NE(last.find(R"("z":4.0)"), std::string::npos) << last;
  EXPECT_NE(last.find(R"("recent":1)"), std::string::npos) << last;
  EXPECT_NE(logger->getStatus().message.find("Logged 5 rows"),
            std::string::npos)
      << logger->getStatus().message;
  logger.reset();
  db.reset();
  fs::remove_all(folder);
}
