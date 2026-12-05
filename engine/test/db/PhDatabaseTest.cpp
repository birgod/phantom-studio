#include "db/PhSql.hpp"
#include "db/PhSqlBind.hpp"
#include "db/PhSqlJson.hpp"
#include "resource/database/PhDatabaseResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/database/PhInsertRowNode.hpp"
#include "scene/graph/nodes/database/PhSqlListenNode.hpp"
#include "scene/graph/nodes/database/PhSqlQueryNode.hpp"
#include "scene/graph/nodes/text/PhJsonGetNode.hpp"
#include "PhEngineConfig.hpp"
#include "PhTestProviders.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;

PhSqlDialect question() { return {}; }
PhSqlDialect dollar() {
  PhSqlDialect dialect;
  dialect.placeholder = PhSqlDialect::Placeholder::Dollar;
  return dialect;
}

// What the fake database was asked, and what it is to do next.
struct FakeState {
  std::mutex mutex;
  std::condition_variable changed;
  std::vector<PhSqlStatement> ran;
  std::vector<PhSqlAccess> accesses;
  PhSqlConnectInfo lastInfo;
  int connects = 0;
  int transactions = 0;
  std::vector<std::string> listening;
  std::vector<PhSqlNotification> toSend;
  bool refuse = false;
  bool loseNext = false;
  bool block = false;
  bool cancelled = false;
};

class FakeConnection final : public PhSqlConnection {
public:
  explicit FakeConnection(std::shared_ptr<FakeState> state)
      : _state(std::move(state)) {}

  bool execute(const PhSqlStatement &statement, PhSqlAccess access,
               PhSqlResult &result, PhSqlError &error) override {
    std::unique_lock lock(_state->mutex);
    _state->ran.push_back(statement);
    _state->accesses.push_back(access);
    if (_state->loseNext) {
      _state->loseNext = false;
      error = {"server closed the connection unexpectedly", "08006", true};
      return false;
    }
    if (_state->block) {
      _state->changed.wait(lock, [&] { return _state->cancelled; });
      error = {"canceling statement due to user request", "57014", false};
      return false;
    }
    for (const auto &param : statement.params)
      if (const auto *text = std::get_if<std::string>(&param);
          text && *text == "bad") {
        error = {"duplicate key value", "23505", false};
        return false;
      }
    result.columns = {{"id", "int8"}, {"name", "text"}};
    result.rows = {{int64_t(1), std::string("a")},
                   {int64_t(2), std::monostate{}}};
    return true;
  }
  bool executeAll(std::span<const PhSqlStatement> statements, PhSqlResult &last,
                  PhSqlError &error) override {
    {
      std::lock_guard lock(_state->mutex);
      ++_state->transactions;
    }
    for (const auto &statement : statements)
      if (!execute(statement, PhSqlAccess::Write, last, error))
        return false;
    return true;
  }
  bool ping(PhSqlError &) override { return true; }
  void cancel() override {
    std::lock_guard lock(_state->mutex);
    _state->cancelled = true;
    _state->changed.notify_all();
  }
  std::vector<std::string> tables(PhSqlError &) override {
    return {"visitors", "zones"};
  }
  std::vector<PhSqlColumn> columns(const std::string &table,
                                   PhSqlError &error) override {
    if (table != "visitors") {
      error.message = "no table " + table;
      return {};
    }
    return {{"id", "int8"}, {"name", "text"}};
  }
  std::string describe() const override { return "Fake at test"; }
  bool listen(std::span<const std::string> channels, PhSqlError &) override {
    std::lock_guard lock(_state->mutex);
    _state->listening.assign(channels.begin(), channels.end());
    return true;
  }
  bool notifications(std::vector<PhSqlNotification> &arrived,
                     PhSqlError &) override {
    std::lock_guard lock(_state->mutex);
    arrived.insert(arrived.end(), _state->toSend.begin(), _state->toSend.end());
    _state->toSend.clear();
    return true;
  }

private:
  std::shared_ptr<FakeState> _state;
};

class FakeProvider final : public PhSqlProvider {
public:
  std::shared_ptr<FakeState> state = std::make_shared<FakeState>();
  std::string name() const override { return "Fake"; }
  PhSqlDialect dialect() const override { return dollar(); }
  int defaultPort() const override { return 5432; }
  std::unique_ptr<PhSqlConnection> connect(const PhSqlConnectInfo &info,
                                           PhSqlError &error) override {
    std::lock_guard lock(state->mutex);
    state->lastInfo = info;
    if (state->refuse) {
      error.message = "password authentication failed for user \"x\"";
      return nullptr;
    }
    ++state->connects;
    return std::make_unique<FakeConnection>(state);
  }
};

struct DatabaseFixture : ::testing::Test {
  PhTestProviders providers;
  std::shared_ptr<FakeProvider> fake = std::make_shared<FakeProvider>();
  std::shared_ptr<PhDatabaseResource> db =
      std::make_shared<PhDatabaseResource>();

  void SetUp() override {
    providers.add(fake);
    db->setDriver("Fake");
    db->setHost("db.local");
    db->setDatabase("museum");
    db->setUser("phantom");
  }
};

template <typename F> bool eventually(F &&done) {
  for (int i = 0; i < 300; ++i) {
    if (done())
      return true;
    std::this_thread::sleep_for(10ms);
  }
  return done();
}

} // namespace

// --- Named parameters -------------------------------------------------------

TEST(PhSqlBindTest, EachNameBecomesTheDialectsPlaceholder) {
  const auto q = phSqlBind("SELECT * FROM t WHERE a = :a AND b = :b OR c = :a",
                           question());
  EXPECT_EQ(q.sql, "SELECT * FROM t WHERE a = ? AND b = ? OR c = ?");
  EXPECT_EQ(q.params, (std::vector<std::string>{"a", "b", "a"}));

  // $n is numbered per name, so a name used twice is one parameter.
  const auto d =
      phSqlBind("SELECT * FROM t WHERE a = :a AND b = :b OR c = :a", dollar());
  EXPECT_EQ(d.sql, "SELECT * FROM t WHERE a = $1 AND b = $2 OR c = $1");
  EXPECT_EQ(d.params, (std::vector<std::string>{"a", "b"}));
}

TEST(PhSqlBindTest, AColonInsideTextCommentsOrACastIsNotAParameter) {
  const std::string sql =
      "SELECT ':no', \"x:no\", `y:no`, v::text, $$ :no $$, $t$ :no $t$ "
      "-- :no\n"
      "/* :no */ FROM t WHERE id = :id";
  const auto bound = phSqlBind(sql, dollar());
  EXPECT_EQ(bound.params, (std::vector<std::string>{"id"}));
  EXPECT_EQ(bound.sql.substr(bound.sql.size() - 7), "id = $1");
  EXPECT_NE(bound.sql.find("v::text"), std::string::npos);
  EXPECT_NE(bound.sql.find("$t$ :no $t$"), std::string::npos);
}

TEST(PhSqlBindTest, BackslashesEscapeOnlyWhereTheDatabaseSaysSo) {
  // PostgreSQL: a backslash is a character, so 'C:\' ends there.
  EXPECT_EQ(phSqlBind(R"(SELECT 'C:\', :a)", dollar()).params.size(), 1u);
  // ... but escapes in E'...'.
  EXPECT_EQ(phSqlBind(R"(SELECT E'it\'s :no', :a)", dollar()).params,
            (std::vector<std::string>{"a"}));
  // MariaDB: it escapes everywhere.
  PhSqlDialect maria;
  maria.backslashEscapes = true;
  maria.identifierQuote = '`';
  EXPECT_EQ(phSqlBind(R"(SELECT 'it\'s :no', :a)", maria).params,
            (std::vector<std::string>{"a"}));
  // A doubled quote stays inside.
  EXPECT_EQ(phSqlBind("SELECT 'it''s :no', :a", question()).params,
            (std::vector<std::string>{"a"}));
}

TEST(PhSqlBindTest, NamesAreListedOnceInOrderForPorts) {
  EXPECT_EQ(phSqlParamNames("INSERT INTO t VALUES (:b, :a, :b, :_c1)"),
            (std::vector<std::string>{"b", "a", "_c1"}));
  EXPECT_TRUE(phSqlParamNames("SELECT 1 :: int, ':x'").empty());
}

TEST(PhSqlBindTest, ValuesFollowThePlaceholdersAndMissingOnesAreSaid) {
  const auto bound = phSqlBind("SELECT :a, :b, :a", question());
  std::vector<std::string> missing;
  const auto statement = phSqlStatement(bound, {{"a", int64_t(7)}}, &missing);
  ASSERT_EQ(statement.params.size(), 3u);
  EXPECT_EQ(std::get<int64_t>(statement.params[0]), 7);
  EXPECT_TRUE(std::holds_alternative<std::monostate>(statement.params[1]));
  EXPECT_EQ(std::get<int64_t>(statement.params[2]), 7);
  EXPECT_EQ(missing, (std::vector<std::string>{"b"}));
}

TEST(PhSqlBindTest, IdentifiersAreQuotedWithTheirQuoteDoubled) {
  EXPECT_EQ(phSqlQuoteIdentifier("a\"b", question()), "\"a\"\"b\"");
  PhSqlDialect maria;
  maria.identifierQuote = '`';
  EXPECT_EQ(phSqlQuoteIdentifier("a`b", maria), "`a``b`");
}

// --- JSON -------------------------------------------------------------------

TEST(PhSqlJsonTest, RowsAreObjectsByColumnName) {
  PhSqlResult result;
  result.columns = {
      {"id", "int8"}, {"name", "text"}, {"data", "bytea"}, {"x", "float8"}};
  result.rows = {{int64_t(1), std::string("a"), PhSqlBlob{'h', 'i'},
                  std::numeric_limits<double>::quiet_NaN()},
                 {int64_t(2), std::monostate{}, PhSqlBlob{}, 0.5}};
  EXPECT_EQ(phSqlRowsJson(result),
            R"([{"data":"aGk=","id":1,"name":"a","x":null},)"
            R"({"data":"","id":2,"name":null,"x":0.5}])");
  result.affectedRows = 2;
  result.lastInsertId = 9;
  const std::string all = phSqlResultJson(result);
  EXPECT_NE(all.find(R"("affected":2)"), std::string::npos);
  EXPECT_NE(all.find(R"("insertId":9)"), std::string::npos);
  EXPECT_NE(all.find(R"({"name":"id","type":"int8"})"), std::string::npos);
}

TEST(PhSqlJsonTest, ArgumentsAreAnObjectOfValues) {
  std::string error;
  const auto args = phSqlArgsFromJson(
      R"({"n": 3, "x": 0.5, "s": "t", "b": true, "z": null, "o": {"k": 1}})",
      error);
  ASSERT_TRUE(args);
  EXPECT_EQ(std::get<int64_t>(args->at("n")), 3);
  EXPECT_EQ(std::get<double>(args->at("x")), 0.5);
  EXPECT_EQ(std::get<std::string>(args->at("s")), "t");
  EXPECT_EQ(std::get<bool>(args->at("b")), true);
  EXPECT_TRUE(std::holds_alternative<std::monostate>(args->at("z")));
  EXPECT_EQ(std::get<std::string>(args->at("o")), R"({"k":1})");
  EXPECT_TRUE(phSqlArgsFromJson("", error)->empty());
  EXPECT_FALSE(phSqlArgsFromJson("[1]", error));
  EXPECT_FALSE(error.empty());
}

TEST(PhSqlJsonTest, GraphValuesKeepTheirKind) {
  EXPECT_EQ(std::get<int64_t>(phSqlValueFrom(PhVariant(int32_t(4)))), 4);
  EXPECT_EQ(std::get<double>(phSqlValueFrom(PhVariant(1.5))), 1.5);
  EXPECT_EQ(std::get<std::string>(phSqlValueFrom(PhVariant(std::string("4")))),
            "4");
  EXPECT_TRUE(std::holds_alternative<std::monostate>(phSqlValueFrom({})));
}

// --- Passwords at launch ----------------------------------------------------

TEST(PhDatabasePasswordTest, ALaunchGivesNamesAndVariables) {
  PhEngineConfig config;
  EXPECT_TRUE(config.addDatabasePassword("museum-db=s3=cret"));
  EXPECT_EQ(config.databasePasswords.at("museum-db"), "s3=cret");
  EXPECT_FALSE(config.addDatabasePassword("no-equals"));
  EXPECT_FALSE(config.addDatabasePassword("=x"));
  EXPECT_EQ(PhEngineConfig::credentialVariable("museum-db.v2"),
            "PH_DB_PASSWORD_MUSEUM_DB_V2");
}

// --- The asset ---------------------------------------------------------------

TEST_F(DatabaseFixture, AStatementRunsWithItsParametersInPlace) {
  const auto outcome = db->run(
      "SELECT * FROM v WHERE zone = :zone AND id > :id OR z2 = :zone",
      {{"zone", std::string("north")}, {"id", int64_t(3)}}, PhSqlAccess::Read);
  ASSERT_TRUE(outcome.ok) << outcome.error.message;
  EXPECT_EQ(outcome.result.rows.size(), 2u);

  std::lock_guard lock(fake->state->mutex);
  ASSERT_EQ(fake->state->ran.size(), 1u);
  EXPECT_EQ(fake->state->ran[0].sql,
            "SELECT * FROM v WHERE zone = $1 AND id > $2 OR z2 = $1");
  ASSERT_EQ(fake->state->ran[0].params.size(), 2u);
  EXPECT_EQ(std::get<std::string>(fake->state->ran[0].params[0]), "north");
  EXPECT_EQ(fake->state->accesses[0], PhSqlAccess::Read);
  // The driver's port stands in for 0.
  EXPECT_EQ(fake->state->lastInfo.port, 5432);
  EXPECT_EQ(fake->state->lastInfo.database, "museum");
}

TEST_F(DatabaseFixture, AParameterWithNoValueFailsWithoutRunning) {
  const auto outcome =
      db->run("SELECT :a, :b", {{"a", int64_t(1)}}, PhSqlAccess::Read);
  EXPECT_FALSE(outcome.ok);
  EXPECT_NE(outcome.error.message.find(":b"), std::string::npos);
  std::lock_guard lock(fake->state->mutex);
  EXPECT_TRUE(fake->state->ran.empty());
}

TEST_F(DatabaseFixture, AReadOnlyDatabaseIsOpenedSoAndRefusesWrites) {
  db->setReadOnly(true);
  const auto write = db->run("DELETE FROM v", {}, PhSqlAccess::Write);
  EXPECT_FALSE(write.ok);
  EXPECT_NE(write.error.message.find("read-only"), std::string::npos);
  const auto read = db->run("SELECT 1", {}, PhSqlAccess::Read);
  EXPECT_TRUE(read.ok);
  std::lock_guard lock(fake->state->mutex);
  EXPECT_TRUE(fake->state->lastInfo.readOnly);
  EXPECT_EQ(fake->state->ran.size(), 1u);
}

TEST_F(DatabaseFixture, NothingIsAskedOfADatabaseNotInUse) {
  auto future = db->submit("SELECT 1", {}, PhSqlAccess::Read);
  ASSERT_EQ(future.wait_for(1s), std::future_status::ready);
  EXPECT_FALSE(future.get().ok);

  db->enable();
  auto inUse = db->submit("SELECT 1", {}, PhSqlAccess::Read);
  ASSERT_EQ(inUse.wait_for(5s), std::future_status::ready);
  EXPECT_TRUE(inUse.get().ok);
  db->disable();
}

TEST_F(DatabaseFixture, ADroppedConnectionIsMadeAgain) {
  db->enable();
  {
    std::lock_guard lock(fake->state->mutex);
    fake->state->loseNext = true;
  }
  const auto lost = db->run("SELECT 1", {}, PhSqlAccess::Read);
  EXPECT_FALSE(lost.ok);
  EXPECT_TRUE(lost.error.connectionLost);
  const auto again = db->run("SELECT 1", {}, PhSqlAccess::Read);
  EXPECT_TRUE(again.ok) << again.error.message;
  std::lock_guard lock(fake->state->mutex);
  EXPECT_EQ(fake->state->connects, 2);
  db->disable();
}

TEST_F(DatabaseFixture, AStatementTakingTooLongIsStopped) {
  db->setTimeout(0.2);
  {
    std::lock_guard lock(fake->state->mutex);
    fake->state->block = true;
  }
  const auto outcome = db->run("SELECT pg_sleep(60)", {}, PhSqlAccess::Read);
  EXPECT_FALSE(outcome.ok);
  EXPECT_NE(outcome.error.message.find("No answer"), std::string::npos);
  std::lock_guard lock(fake->state->mutex);
  EXPECT_TRUE(fake->state->cancelled);
}

TEST_F(DatabaseFixture, ARefusedConnectionSaysWhyInItsStatus) {
  {
    std::lock_guard lock(fake->state->mutex);
    fake->state->refuse = true;
  }
  db->enable();
  EXPECT_TRUE(eventually([&] {
    return db->getStatus().message.find("password authentication") !=
           std::string::npos;
  })) << db->getStatus().message;
  EXPECT_EQ(db->getStatus().severity, PhSeverity::Error);

  // Between tries, what is asked is answered with the refusal at once, not
  // when the next try comes (this held every call 3 s).
  const auto started = std::chrono::steady_clock::now();
  const auto outcome = db->run("SELECT 1", {}, PhSqlAccess::Read);
  EXPECT_LT(std::chrono::steady_clock::now() - started,
            std::chrono::seconds(1));
  EXPECT_NE(outcome.error.message.find("password authentication"),
            std::string::npos)
      << outcome.error.message;

  // Changed settings are tried rather than answered with the old refusal.
  {
    std::lock_guard lock(fake->state->mutex);
    fake->state->refuse = false;
  }
  db->setUser("someone-else");
  EXPECT_TRUE(db->run("SELECT 1", {}, PhSqlAccess::Read).ok);
  db->disable();
}

TEST_F(DatabaseFixture, AMissingPasswordIsSaidByItsName) {
  db->setCredential("nobody-has-this");
  db->enable();
  EXPECT_TRUE(eventually([&] {
    return db->getStatus().message.find("nobody-has-this") != std::string::npos;
  })) << db->getStatus().message;
  db->disable();
  std::lock_guard lock(fake->state->mutex);
  EXPECT_EQ(fake->state->connects, 0);
}

TEST_F(DatabaseFixture, AConnectionWhoseDriverGoesAnswersSo) {
  db->enable();
  ASSERT_TRUE(db->run("SELECT 1", {}, PhSqlAccess::Read).ok);
  providers.remove<PhSqlProvider>("Fake");
  const auto outcome = db->run("SELECT 1", {}, PhSqlAccess::Read);
  EXPECT_FALSE(outcome.ok);
  EXPECT_TRUE(eventually([&] {
    return db->getStatus().message.find("No SQL driver") != std::string::npos;
  })) << db->getStatus().message;
  db->disable();
}

TEST_F(DatabaseFixture, TablesAndColumnsAreJsonForTheTools) {
  EXPECT_EQ(db->tables(), (std::vector<std::string>{"visitors", "zones"}));
  EXPECT_EQ(db->columns("visitors"),
            R"([{"name":"id","type":"int8"},{"name":"name","type":"text"}])");
  EXPECT_NE(db->columns("nope").find("error"), std::string::npos);
  const std::string rows =
      db->select("SELECT * FROM visitors WHERE id = :id", R"({"id": 1})");
  EXPECT_NE(rows.find(R"("rows":[{"id":1,"name":"a"})"), std::string::npos)
      << rows;
  EXPECT_NE(db->select("SELECT 1", "not json").find("error"),
            std::string::npos);
}

// --- The node
// -----------------------------------------------------------------

TEST_F(DatabaseFixture, AQueryNodeHasAnInputPerParameter) {
  PhSqlQueryNode node;
  node.setSql("SELECT * FROM v WHERE zone = :zone AND id > :id");
  EXPECT_TRUE(node.findInput("zone"));
  EXPECT_TRUE(node.findInput("id"));
  auto *zone = node.findInput("zone");
  node.setSql("SELECT * FROM v WHERE zone = :zone");
  EXPECT_EQ(node.findInput("zone"), zone); // kept, with what it is wired to
  EXPECT_FALSE(node.findInput("id"));
  EXPECT_TRUE(node.findInput("trigger"));
}

TEST_F(DatabaseFixture, AQueryNodeRunsWhenTriggered) {
  PhSqlQueryNode node;
  node.setDatabase(db);
  node.setSql("SELECT * FROM v WHERE zone = :zone");
  node.start();
  node.findInput("zone")->setValue(PhVariant(std::string("north")));
  node.findInput("trigger")->setValue(PhVariant(std::string("go")));
  EXPECT_TRUE(eventually([&] {
    node.process();
    return node.findOutput("done")->value().isValid();
  }));
  EXPECT_EQ(node.findOutput("rows")->value().toString(),
            R"([{"id":1,"name":"a"},{"id":2,"name":null}])");
  EXPECT_EQ(node.findOutput("first")->value().toInteger(), 1);
  EXPECT_EQ(node.findOutput("rowCount")->value().toInteger(), 2);
  EXPECT_FALSE(node.findOutput("failed")->value().isValid());
  node.stop();

  std::lock_guard lock(fake->state->mutex);
  ASSERT_EQ(fake->state->ran.size(), 1u);
  EXPECT_EQ(std::get<std::string>(fake->state->ran[0].params[0]), "north");
}

TEST_F(DatabaseFixture, AQueryNodeWithoutADatabaseFails) {
  PhSqlQueryNode node;
  node.setSql("SELECT 1");
  node.start();
  node.findInput("trigger")->setValue(PhVariant(std::string("go")));
  EXPECT_TRUE(eventually([&] {
    node.process();
    return node.findOutput("failed")->value().isValid();
  }));
  EXPECT_NE(node.findOutput("error")->value().toString().find("No database"),
            std::string::npos);
  node.stop();
}

// --- Rows, stopping, the tables known ----------------------------------------

namespace {

// Holds the asset's connection on a statement that waits to be cancelled, so
// what is asked meanwhile is taken together on the next turn.
struct Held {
  std::shared_ptr<FakeState> state;
  std::future<PhDatabaseResource::Outcome> blocked;

  Held(PhDatabaseResource &db, std::shared_ptr<FakeState> s)
      : state(std::move(s)) {
    {
      std::lock_guard lock(state->mutex);
      state->block = true;
      state->cancelled = false;
    }
    blocked = db.submit("SELECT pg_sleep(60)", {}, PhSqlAccess::Read);
    eventually([&] {
      std::lock_guard lock(state->mutex);
      return !state->ran.empty();
    });
  }
  void release() {
    {
      std::lock_guard lock(state->mutex);
      state->block = false;
      state->cancelled = true;
      state->changed.notify_all();
    }
    blocked.wait();
  }
};

bool settled(std::future<PhDatabaseResource::Outcome> &future) {
  return future.wait_for(2s) == std::future_status::ready;
}

} // namespace

TEST_F(DatabaseFixture, RowsAskedForTogetherAreOneTransaction) {
  db->enable();
  Held held(*db, fake->state);
  std::vector<std::future<PhDatabaseResource::Outcome>> rows;
  for (int64_t i = 0; i < 3; ++i)
    rows.push_back(
        db->insert("public.visits", {"zone", "at"}, {std::string("north"), i}));
  held.release();
  for (auto &row : rows) {
    ASSERT_TRUE(settled(row));
    const auto outcome = row.get();
    EXPECT_TRUE(outcome.ok) << outcome.error.message;
    EXPECT_EQ(outcome.result.affectedRows, 1);
  }
  std::lock_guard lock(fake->state->mutex);
  EXPECT_EQ(fake->state->transactions, 1);
  ASSERT_EQ(fake->state->ran.size(), 4u);
  EXPECT_EQ(fake->state->ran[1].sql,
            R"(INSERT INTO "public"."visits" ("zone", "at") VALUES ($1, $2))");
  EXPECT_EQ(std::get<int64_t>(fake->state->ran[3].params[1]), 2);
  db->disable();
}

TEST_F(DatabaseFixture, ARowThatSpoilsTheTransactionFailsAlone) {
  db->enable();
  Held held(*db, fake->state);
  auto good = db->insert("visits", {"zone"}, {std::string("north")});
  auto bad = db->insert("visits", {"zone"}, {std::string("bad")});
  auto after = db->insert("visits", {"zone"}, {std::string("south")});
  held.release();
  ASSERT_TRUE(settled(good) && settled(bad) && settled(after));
  EXPECT_TRUE(good.get().ok);
  const auto failed = bad.get();
  EXPECT_FALSE(failed.ok);
  EXPECT_EQ(failed.error.sqlState, "23505");
  EXPECT_TRUE(after.get().ok);
  db->disable();
}

TEST_F(DatabaseFixture, RowsWaitForARefusedConnection) {
  {
    std::lock_guard lock(fake->state->mutex);
    fake->state->refuse = true;
  }
  db->setQueueLimit(2);
  db->enable();
  EXPECT_TRUE(eventually(
      [&] { return db->getStatus().severity == PhSeverity::Error; }));
  auto first = db->insert("visits", {"zone"}, {std::string("a")});
  auto second = db->insert("visits", {"zone"}, {std::string("b")});
  auto third = db->insert("visits", {"zone"}, {std::string("c")});
  // Past the limit the oldest goes; the others wait, while a statement is
  // answered with the refusal at once.
  ASSERT_TRUE(settled(first));
  EXPECT_NE(first.get().error.message.find("Dropped"), std::string::npos);
  EXPECT_EQ(second.wait_for(100ms), std::future_status::timeout);
  EXPECT_FALSE(db->run("SELECT 1", {}, PhSqlAccess::Read).ok);

  {
    std::lock_guard lock(fake->state->mutex);
    fake->state->refuse = false;
  }
  db->setUser("someone-else"); // tried again now
  ASSERT_TRUE(settled(second) && settled(third));
  EXPECT_TRUE(second.get().ok);
  EXPECT_TRUE(third.get().ok);
  db->disable();
}

TEST_F(DatabaseFixture, RowsAreNotTakenForAnAssetNotInUse) {
  auto row = db->insert("visits", {"zone"}, {std::string("a")});
  ASSERT_TRUE(settled(row));
  EXPECT_NE(row.get().error.message.find("not in use"), std::string::npos);
  auto noColumns = db->insert("visits", {}, {});
  ASSERT_TRUE(settled(noColumns));
  EXPECT_FALSE(noColumns.get().ok);
}

TEST_F(DatabaseFixture, AStopEndsTheWaitAndTheStatement) {
  {
    std::lock_guard lock(fake->state->mutex);
    fake->state->block = true;
  }
  std::stop_source stop;
  std::jthread stopper([&] {
    std::this_thread::sleep_for(100ms);
    stop.request_stop();
  });
  const auto started = std::chrono::steady_clock::now();
  const auto outcome =
      db->run("SELECT pg_sleep(60)", {}, PhSqlAccess::Read, stop.get_token());
  EXPECT_LT(std::chrono::steady_clock::now() - started, 1s);
  EXPECT_EQ(outcome.error.message, "Stopped.");
  std::lock_guard lock(fake->state->mutex);
  EXPECT_TRUE(fake->state->cancelled);
}

TEST_F(DatabaseFixture, StoppingAQueryNodeStopsItsStatement) {
  {
    std::lock_guard lock(fake->state->mutex);
    fake->state->block = true;
  }
  PhSqlQueryNode node;
  node.setDatabase(db);
  node.setSql("SELECT pg_sleep(60)");
  node.start();
  node.findInput("trigger")->setValue(PhVariant(std::string("go")));
  node.process();
  ASSERT_TRUE(eventually([&] {
    std::lock_guard lock(fake->state->mutex);
    return !fake->state->ran.empty();
  }));
  // Waited for the statement's 30 s before.
  const auto started = std::chrono::steady_clock::now();
  node.stop();
  EXPECT_LT(std::chrono::steady_clock::now() - started, 1s);
}

TEST_F(DatabaseFixture, TheTablesAreKnownWithoutWaiting) {
  EXPECT_TRUE(db->knownTables().empty()); // looked up meanwhile
  EXPECT_TRUE(eventually([&] { return db->knownTables().size() == 2; }));
  EXPECT_EQ(db->getTableListStr(), "visitors\nzones\n");
  EXPECT_TRUE(
      eventually([&] { return db->knownColumns("visitors").size() == 2; }));
  EXPECT_EQ(db->knownColumns("visitors")[1].name, "name");
  // Not in use once it is looked up.
  EXPECT_TRUE(eventually([&] { return !db->isEnabled(); }));
}

TEST_F(DatabaseFixture, AnInsertRowNodeWritesARowPerTrigger) {
  PhInsertRowNode node;
  node.setDatabase(db);
  node.setTable("visits");
  node.setColumns({"zone", "count", "zone", ""});
  EXPECT_EQ(node.columns(), (std::vector<std::string>{"zone", "count"}));
  auto *zone = node.findInput("zone");
  ASSERT_TRUE(zone);
  ASSERT_TRUE(node.findInput("count"));
  node.setColumns({"zone"});
  EXPECT_EQ(node.findInput("zone"), zone);
  EXPECT_FALSE(node.findInput("count"));

  db->enable(); // as the scene's claim does
  node.start();
  zone->setValue(PhVariant(std::string("north")));
  for (int i = 1; i <= 3; ++i) {
    node.findInput("trigger")->setValue(PhVariant(int64_t(i)));
    node.process();
  }
  EXPECT_TRUE(eventually([&] {
    node.process();
    return !node.needsGraphTick();
  }));
  EXPECT_EQ(node.findOutput("done")->value().toInteger(), 3);
  EXPECT_FALSE(node.findOutput("failed")->value().isValid());
  EXPECT_EQ(node.findOutput("waiting")->value().toInteger(), 0);
  node.stop();
  db->disable();

  std::lock_guard lock(fake->state->mutex);
  ASSERT_EQ(fake->state->ran.size(), 3u);
  EXPECT_EQ(fake->state->ran[0].sql,
            R"(INSERT INTO "visits" ("zone") VALUES ($1))");
}

TEST(PhJsonGetTest, APathLeadsToOneValue) {
  const std::string rows =
      R"({"rows":[{"zone":"north","n":3,"x":0.5,"ok":true,"gone":null,)"
      R"("tags":["a","b"]}]})";
  EXPECT_EQ(phJsonGet(rows, "rows[0].zone")->toString(), "north");
  EXPECT_EQ(phJsonGet(rows, "$.rows.0.n")->toInteger(), 3);
  EXPECT_EQ(phJsonGet(rows, "rows[0].x")->toReal(), 0.5);
  EXPECT_TRUE(phJsonGet(rows, "rows[0].ok")->toBool());
  EXPECT_FALSE(phJsonGet(rows, "rows[0].gone")->isValid());
  EXPECT_EQ(phJsonGet(rows, "rows[0].tags")->toString(), R"(["a","b"])");
  EXPECT_EQ(phJsonGet(rows, "rows[0].tags[1]")->toString(), "b");
  EXPECT_FALSE(phJsonGet(rows, "rows[1]"));
  EXPECT_FALSE(phJsonGet(rows, "rows[0].nope"));
  EXPECT_FALSE(phJsonGet(rows, "rows[x]"));
  EXPECT_FALSE(phJsonGet("not json", ""));
  EXPECT_EQ(phJsonGet("[1,2]", "")->toString(), "[1,2]");
}

TEST(PhJsonGetTest, TheNodeSaysWhetherItFoundIt) {
  PhJsonGetNode node;
  node.setPath("[0].zone");
  node.findInput("json")->setValue(PhVariant(std::string(R"([{"zone":"n"}])")));
  node.process();
  EXPECT_EQ(node.findOutput("value")->value().toString(), "n");
  EXPECT_TRUE(node.findOutput("found")->value().toBool());
  node.setPath("[1].zone");
  node.process();
  EXPECT_FALSE(node.findOutput("found")->value().toBool());
}

// --- Notifications -----------------------------------------------------------

TEST_F(DatabaseFixture, AListenerIsToldWhatArrivesOnItsChannel) {
  db->enable();
  auto zones = db->listen("zones");
  auto alarms = db->listen("alarms");
  ASSERT_TRUE(eventually([&] {
    std::lock_guard lock(fake->state->mutex);
    return fake->state->listening.size() == 2;
  }));
  {
    std::lock_guard lock(fake->state->mutex);
    fake->state->toSend = {
        {"zones", "north"}, {"other", "x"}, {"zones", "south"}};
  }
  std::vector<PhSqlNotification> taken;
  ASSERT_TRUE(eventually([&] {
    for (auto &n : zones->take())
      taken.push_back(n);
    return taken.size() == 2;
  }));
  EXPECT_EQ(taken[0].payload, "north");
  EXPECT_EQ(taken[1].payload, "south");
  EXPECT_TRUE(alarms->take().empty());

  // Gone, it is not listened to.
  zones.reset();
  EXPECT_TRUE(eventually([&] {
    std::lock_guard lock(fake->state->mutex);
    return fake->state->listening == std::vector<std::string>{"alarms"};
  }));
  db->disable();
}

TEST_F(DatabaseFixture, AConnectionMadeAgainListensAgain) {
  db->enable();
  auto zones = db->listen("zones");
  ASSERT_TRUE(eventually([&] {
    std::lock_guard lock(fake->state->mutex);
    return !fake->state->listening.empty();
  }));
  {
    std::lock_guard lock(fake->state->mutex);
    fake->state->listening.clear();
    fake->state->loseNext = true;
  }
  EXPECT_FALSE(db->run("SELECT 1", {}, PhSqlAccess::Read).ok);
  EXPECT_TRUE(eventually([&] {
    std::lock_guard lock(fake->state->mutex);
    return fake->state->connects == 2 && !fake->state->listening.empty();
  }));
  db->disable();
}

TEST_F(DatabaseFixture, AListenNodeFiresOncePerNotification) {
  db->enable(); // as the scene's claim does
  PhSqlListenNode node;
  node.setDatabase(db);
  node.setChannel("zones");
  node.start();
  ASSERT_TRUE(eventually([&] {
    std::lock_guard lock(fake->state->mutex);
    return !fake->state->listening.empty();
  }));
  {
    std::lock_guard lock(fake->state->mutex);
    fake->state->toSend = {{"zones", "north"}, {"zones", "south"}};
  }
  std::vector<std::string> payloads;
  uint64_t lastPulse = 0;
  EXPECT_TRUE(eventually([&] {
    node.process();
    const auto pulse = node.findOutput("received")->value();
    if (pulse.isValid() &&
        static_cast<uint64_t>(pulse.toInteger()) != lastPulse) {
      lastPulse = static_cast<uint64_t>(pulse.toInteger());
      payloads.push_back(node.findOutput("payload")->value().toString());
    }
    return payloads.size() == 2;
  }));
  EXPECT_EQ(payloads, (std::vector<std::string>{"north", "south"}));
  node.stop();
  EXPECT_FALSE(node.needsGraphTick());
  db->disable();
}
