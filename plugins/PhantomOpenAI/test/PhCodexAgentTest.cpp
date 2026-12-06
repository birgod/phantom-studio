#include "PhCodexAgent.hpp"

#include "ai/PhAgentTranscript.hpp"
#include "ai/PhMcpServer.hpp"
#include "ai/PhToolCatalog.hpp"
#include "math/PhRandom.hpp"
#include "network/PhHttpServer.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

#include <gtest/gtest.h>

namespace {
using Json = PhArchive;
namespace fs = std::filesystem;

// The interpreter the build found, where it found one (ph_test_use_python):
// the client below reads TOML with a module Python has had since 3.11, and
// the first python3 on the path may be older -- macOS ships 3.9.
#ifndef PH_TEST_PYTHON
#define PH_TEST_PYTHON "python3"
#endif

// A real HTTP client with Codex's argument and JSONL shapes, without a model.
constexpr const char *kClient = "#!/usr/bin/env " PH_TEST_PYTHON "\n"
                                R"PY(
import json, os, sys, tomllib, urllib.request
args = sys.argv[1:]
config = {}
for i, arg in enumerate(args):
    if arg == '-c':
        config.update(tomllib.loads(args[i + 1]))
assert args[0] == 'exec' and args[-1] == '-'
assert sys.stdin.read() == '--literal prompt'
assert config['developer_instructions'] == 'Use Phantom tools.\nAsk before editing.'
mcp = config['mcp_servers']['phantom']
assert mcp['required'] and mcp['default_tools_approval_mode'] == 'approve'
assert mcp['tool_timeout_sec'] >= 600
assert os.environ['PHANTOM_MCP_TOKEN'] not in '\n'.join(args)
headers = {k: os.environ[v] for k, v in mcp['env_http_headers'].members()}
headers['Authorization'] = 'Bearer ' + os.environ[mcp['bearer_token_env_var']]
headers['Content-Type'] = 'application/json'
def rpc(method, params, n):
    data = json.dumps(dict(jsonrpc='2.0', id=n, method=method, params=params)).encode()
    request = urllib.request.Request(mcp['url'], data=data, headers=headers)
    with urllib.request.urlopen(request, timeout=10) as response:
        value = json.load(response)
    assert 'error' not in value, value
    return value['result']
rpc('initialize', {'protocolVersion':'2025-06-18', 'capabilities':{},
                  'clientInfo':{'name':'test', 'version':'1'}}, 1)
names = [tool['name'] for tool in rpc('tools/list', {}, 2)['tools']]
assert 'read_probe' in names and 'write_probe' in names
assert 'approve_tool_use' not in names
for i, name in enumerate(['read_probe', 'write_probe', 'write_probe']):
    item = dict(id='item_' + str(i), type='mcp_tool_call', server='phantom',
                tool=name, arguments={'value':i}, status='in_progress')
    print(json.dumps(dict(type='item.started', item=item)), flush=True)
    result = rpc('tools/call', {'name':name, 'arguments':item['arguments']}, i + 3)
    assert result['isError'] == (i == 1), result
    item.update(status='completed', result=result)
    print(json.dumps(dict(type='item.completed', item=item)), flush=True)
print(json.dumps(dict(type='turn.completed', usage=dict(input_tokens=100, output_tokens=20))))
)PY";

class PhCodexMcp : public ::testing::Test {
protected:
  PhMcpServer server;
  PhCodexAgent agent;
  fs::path directory =
      fs::temp_directory_path() / ("ph-codex-" + PhRandom::randId());
  PhAgentTranscript transcript;
  std::vector<PhAgentEvent> events;
  int reads = 0;
  int writes = 0;
  int approvals = 0;
  bool done = false;

  void SetUp() override {
    fs::create_directories(directory);
    server.setAuthToken("test-token-with-quote-\"-and-backslash-\\");
    const Json schema = Json::object(
        {{"type", "object"},
         {"properties",
          Json::object({{"value", Json::object({{"type", "integer"}})}})},
         {"required", Json::array({"value"})}});
    server.catalog().add({"read_probe", "Read the test value", schema,
                          [&](const Json &) {
                            ++reads;
                            return Json::object({{"value", 0}});
                          },
                          true});
    server.catalog().add(
        {"write_probe", "Write the test value", schema, [&](const Json &args) {
           ++writes;
           EXPECT_EQ(args["value"], 2);
           return Json::object({{"value", 2}});
         }});
    agent.setMcpServer(&server);
    agent.setWorkingDirectory(directory.string());
    agent.setSystemPrompt("Use Phantom tools.\nAsk before editing.");
    agent.setApprovalCallback([&](const PhAgentToolUse &use) {
      ++approvals;
      EXPECT_EQ(use.name, "write_probe");
      EXPECT_FALSE(use.id.empty());
      EXPECT_EQ(events.back().type, PhAgentEvent::Type::ToolCall);
      EXPECT_EQ(events.back().toolId, use.id);
      EXPECT_EQ(transcript.entries().back().toolId, use.id);
      return use.args.value("value", 0) == 2;
    });
  }

  void TearDown() override {
    agent.cancel();
    server.stop();
    fs::remove_all(directory);
  }

  std::string program(const std::string &contents) {
    const auto path = directory / "client";
    std::ofstream(path) << contents;
    fs::permissions(path, fs::perms::owner_all);
    return path.string();
  }

  void run() {
    agent.runTurn("--literal prompt", [&](const PhAgentEvent &event) {
      EXPECT_NE(event.type, PhAgentEvent::Type::Error) << event.text;
      transcript.apply(event);
      events.push_back(event);
      if (event.type == PhAgentEvent::Type::Done)
        done = true;
    });
  }

  void checkCalls() {
    EXPECT_TRUE(done);
    EXPECT_EQ(reads, 1);
    EXPECT_EQ(writes, 1);
    EXPECT_EQ(approvals, 2);
    size_t calls = 0;
    size_t results = 0;
    for (const auto &event : events) {
      calls += event.type == PhAgentEvent::Type::ToolCall;
      results += event.type == PhAgentEvent::Type::ToolResult;
    }
    EXPECT_EQ(calls, 3u);
    EXPECT_EQ(results, 3u);
    ASSERT_GE(transcript.entries().size(), 3u);
    EXPECT_EQ(transcript.entries()[0].toolStatus,
              PhAgentEntry::ToolStatus::Succeeded);
    EXPECT_EQ(transcript.entries()[1].toolStatus,
              PhAgentEntry::ToolStatus::Failed);
    EXPECT_EQ(transcript.entries()[2].toolStatus,
              PhAgentEntry::ToolStatus::Succeeded);
  }
};

#if !defined(_WIN32)
TEST_F(PhCodexMcp, StartsAuthenticatedServerAndRoutesApprovalAndEvents) {
  agent.setProgram(program(kClient));
  EXPECT_EQ(server.httpPort(), 0);
  run();
  EXPECT_NE(server.httpPort(), 0);
  checkCalls();
}

TEST_F(PhCodexMcp, RecognizesStructuredCodexFailureWithoutReportingDone) {
  agent.setProgram(program("#!/bin/sh\ncat >/dev/null\nprintf '%s\\n' "
                           "'{\"type\":\"turn.failed\",\"error\":{\"message\":"
                           "\"MCP startup failed\"}}'\n"));
  std::vector<PhAgentEvent> failures;
  EXPECT_NO_THROW(agent.runTurn(
      "hi", [&](const PhAgentEvent &event) { failures.push_back(event); }));
  ASSERT_EQ(failures.size(), 1u);
  EXPECT_EQ(failures[0].type, PhAgentEvent::Type::Error);
  EXPECT_EQ(failures[0].text, "MCP startup failed");
}

TEST_F(PhCodexMcp,
       CancellationWhileAwaitingApprovalCannotExecuteOrEmitAfterReturn) {
  agent.setProgram(program(kClient));
  std::mutex mutex;
  std::condition_variable changed;
  bool waiting = false;
  bool released = false;
  agent.setApprovalCallback([&](const PhAgentToolUse &) {
    std::unique_lock lock(mutex);
    waiting = true;
    changed.notify_all();
    changed.wait(lock, [&] { return released; });
    return true;
  });
  std::thread worker([&] { run(); });
  {
    std::unique_lock lock(mutex);
    EXPECT_TRUE(changed.wait_for(lock, std::chrono::seconds(10),
                                 [&] { return waiting; }));
  }
  agent.cancel();
  worker.join();
  const size_t count = events.size();
  {
    std::lock_guard lock(mutex);
    released = true;
  }
  changed.notify_all();
  server.stop();
  EXPECT_EQ(writes, 0);
  EXPECT_FALSE(done);
  EXPECT_EQ(events.size(), count);
}

// Uses the installed CLI outside Git against a local Responses fixture.
TEST_F(PhCodexMcp, DISABLED_InstalledCodexUsesAuthenticatedPhantomTools) {
  ASSERT_FALSE(fs::exists(directory / ".git"));
  PhHttpServer model;
  std::atomic<int> requests = 0;
  model.post("/responses", [&](const PhHttpServer::Request &request,
                               PhHttpServer::Reply &reply) {
    const auto body = Json::fromJson(request.body);
    const int step = requests++;
    EXPECT_LE(step, 4);
    if (step > 1) {
      bool found = false;
      for (const auto &input : body["input"].elements()) {
        if (input.value("type", std::string()) != "function_call_output" ||
            input.value("call_id", std::string()) !=
                "call_" + std::to_string(step - 1))
          continue;
        found = true;
        if (step == 3)
          EXPECT_NE(input["output"].toJson().find("rejected"),
                    std::string::npos);
        else
          EXPECT_NE(input["output"].toJson().find("value"), std::string::npos);
      }
      EXPECT_TRUE(found);
    }
    Json item;
    if (step == 0) {
      item = Json::object(
          {{"type", "tool_search_call"},
           {"execution", "client"},
           {"call_id", "search_0"},
           {"status", "completed"},
           {"arguments",
            Json::object({{"query", "+phantom read_probe write_probe"},
                          {"limit", 2}})}});
    } else if (step < 4) {
      const std::string name = step == 1 ? "read_probe" : "write_probe";
      item = Json::object(
          {{"type", "function_call"},
           {"id", "fc_" + std::to_string(step)},
           {"call_id", "call_" + std::to_string(step)},
           {"name", name},
           {"namespace", "mcp__phantom"},
           {"arguments", Json::object({{"value", step - 1}}).toJson()},
           {"status", "completed"}});
    } else {
      item = Json::object(
          {{"type", "message"},
           {"id", "msg_final"},
           {"role", "assistant"},
           {"status", "completed"},
           {"content",
            Json::array({Json::object({{"type", "output_text"},
                                       {"text", "Finished"},
                                       {"annotations", Json::array()}})})}});
    }
    Json response = Json::object(
        {{"id", "resp_" + std::to_string(step)},
         {"object", "response"},
         {"status", "completed"},
         {"output", Json::array({item})},
         {"usage", Json::object({{"input_tokens", 100},
                                 {"output_tokens", 20},
                                 {"total_tokens", 120},
                                 {"input_tokens_details",
                                  Json::object({{"cached_tokens", 0}})}})}});
    const auto event = [](const Json &value) {
      return "data: " + value.toJson() + "\n\n";
    };
    reply.set(200,
              event(Json::object(
                  {{"type", "response.created"},
                   {"response", Json::object({{"id", response["id"]}})}})) +
                  event(Json::object({{"type", "response.output_item.added"},
                                      {"output_index", 0},
                                      {"item", item}})) +
                  event(Json::object({{"type", "response.output_item.done"},
                                      {"output_index", 0},
                                      {"item", item}})) +
                  event(Json::object({{"type", "response.completed"},
                                      {"response", response}})),
              "text/event-stream");
  });
  ASSERT_TRUE(model.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  const std::string url = "http://127.0.0.1:" + std::to_string(model.port());
  agent.setProgram(program(
      "#!/bin/sh\nshift\nexec codex exec --ignore-user-config "
      "-c 'model_provider=\"fixture\"' -c 'model=\"gpt-5.5\"' "
      "-c 'model_providers.fixture={name=\"fixture\",base_url=\"" +
      url + "\",wire_api=\"responses\",requires_openai_auth=false}' \"$@\"\n"));
  run();
  checkCalls();
  EXPECT_EQ(requests.load(), 5);
  model.stop();
}

std::string writeFakeCodex() {
  namespace fs = std::filesystem;
  const std::string path =
      (fs::temp_directory_path() / "ph-fake-codex.sh").string();
  std::ofstream out(path);
  out << "#!/bin/sh\n"
         "printf '%s\\n' "
         "'{\"type\":\"thread.started\",\"thread_id\":\"fake\"}' "
         "'{\"type\":\"turn.started\"}' "
         "'{\"type\":\"item.completed\",\"item\":{\"id\":\"item_1\","
         "\"type\":\"agent_message\",\"text\":\"codex reply\"}}' "
         "'{\"type\":\"turn.completed\"}'\n";
  out.close();
  fs::permissions(path, fs::perms::owner_all | fs::perms::group_read |
                            fs::perms::others_read);
  return path;
}

std::string writeFailingCodex() {
  namespace fs = std::filesystem;
  const std::string path =
      (fs::temp_directory_path() / "ph-failing-codex.sh").string();
  std::ofstream out(path);
  out << "#!/bin/sh\n"
         "echo \"unexpected argument\" >&2\n"
         "exit 2\n";
  out.close();
  fs::permissions(path, fs::perms::owner_all | fs::perms::group_read |
                            fs::perms::others_read);
  return path;
}

TEST(PhCodexAgent, ParsesCodexJsonTurn) {
  PhCodexAgent agent;
  agent.setProgram(writeFakeCodex());

  std::string text;
  bool done = false;
  agent.runTurn("hi", [&](const PhAgentEvent &e) {
    if (e.type == PhAgentEvent::Type::AssistantText)
      text = e.text;
    else if (e.type == PhAgentEvent::Type::Done)
      done = true;
  });

  EXPECT_EQ(text, "codex reply");
  EXPECT_TRUE(done);
}

TEST(PhCodexAgent, ReportsCodexNonJsonErrorOutput) {
  PhCodexAgent agent;
  agent.setProgram(writeFailingCodex());

  std::string error;
  agent.runTurn("hi", [&](const PhAgentEvent &e) {
    if (e.type == PhAgentEvent::Type::Error)
      error = e.text;
  });

  EXPECT_NE(error.find("Codex exited with code 2"), std::string::npos);
  EXPECT_NE(error.find("unexpected argument"), std::string::npos);
}
#endif
} // namespace
