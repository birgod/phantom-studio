#include "PhAntigravityAgent.hpp"

#include "ai/PhMcpServer.hpp"
#include "ai/PhToolCatalog.hpp"
#include "math/PhRandom.hpp"
#include "network/PhHttpServer.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

#include <gtest/gtest.h>

#if !defined(_WIN32)
namespace {
using Json = PhArchive;
namespace fs = std::filesystem;

class PhAntigravity : public ::testing::Test {
protected:
  fs::path directory =
      fs::temp_directory_path() / ("ph-agy-" + PhRandom::randId());
  std::unique_ptr<PhMcpServer> server;
  int reads = 0, writes = 0, approvals = 0;
  PhAntigravityAgent agent;
  std::vector<PhAgentEvent> events;
  void SetUp() override {
    fs::create_directories(directory);
    agent.setWorkingDirectory(directory.string());
  }
  void TearDown() override {
    agent.reset();
    fs::remove_all(directory);
  }
  void setupMcp() {
    server = std::make_unique<PhMcpServer>();
    server->setAuthToken("fixture-token");
    const Json schema = Json::object(
        {{"type", "object"},
         {"properties",
          Json::object({{"value", Json::object({{"type", "integer"}})}})}});
    server->catalog().add({"read_probe", "Read fixture", schema,
                           [&](const Json &) {
                             ++reads;
                             return Json::object({{"value", 0}});
                           },
                           true});
    server->catalog().add(
        {"write_probe", "Write fixture", schema, [&](const Json &args) {
           ++writes;
           EXPECT_EQ(args["value"], 2);
           return Json::object({{"value", 2}});
         }});
    agent.setMcpServer(server.get());
    agent.setApprovalCallback([&](const PhAgentToolUse &use) {
      ++approvals;
      EXPECT_EQ(use.name, "write_probe");
      return use.args["value"] == 2;
    });
  }
  void checkMcp() {
    EXPECT_EQ(reads, 1);
    EXPECT_EQ(writes, 1);
    EXPECT_EQ(approvals, 2);
    EXPECT_EQ(count(PhAgentEvent::Type::ToolCall), 3);
    EXPECT_EQ(count(PhAgentEvent::Type::ToolResult), 3);
    EXPECT_EQ(count(PhAgentEvent::Type::Done), 1);
    for (const auto &event : events)
      EXPECT_NE(event.type, PhAgentEvent::Type::Error) << event.text;
  }
  void script(const std::string &code) {
    const auto path = directory / "agy.py";
    std::ofstream(path) << "#!/usr/bin/env python3\nimport sys,json,time\n"
                        << code;
    fs::permissions(path, fs::perms::owner_all);
    agent.setProgram(path.string());
  }
  void run(const std::string &text = "hello") {
    events.clear();
    agent.runTurn(text,
                  [&](const PhAgentEvent &event) { events.push_back(event); });
  }
  int count(PhAgentEvent::Type type) {
    return std::count_if(events.begin(), events.end(),
                         [&](auto &e) { return e.type == type; });
  }
};

std::string writeFakeAntigravity() {
  namespace fs = std::filesystem;
  const std::string path =
      (fs::temp_directory_path() / "ph-fake-antigravity.sh").string();
  std::ofstream out(path);
  out << "#!/bin/sh\n"
         "read -r line\n"
         "printf '%s\\n' "
         "'{\"event\":\"result\",\"result\":{\"status\":\"SUCCESS\","
         "\"response\":\"antigravity reply\"}}'\n";
  out.close();
  fs::permissions(path, fs::perms::owner_all | fs::perms::group_read |
                            fs::perms::others_read);
  return path;
}
} // namespace

TEST_F(PhAntigravity, StreamsOnceAndResumesWithSystemContextAndUsage) {
  script(R"PY(
args=sys.argv[1:]
assert '--dangerously-skip-permissions' not in args
assert args[args.index('--input-format')+1] == 'stream-json'
assert args[args.index('--output-format')+1] == 'stream-json'
assert '--disable-slash-commands' in args
message=json.loads(sys.stdin.readline())
assert message['event']=='user'
assert message['message']['content']=='Context\n\n--literal'
assert sys.stdin.read()==''
resumed='--conversation' in args
if resumed: assert args[args.index('--conversation')+1]=='session-7'
def emit(event, **value): print(json.dumps(dict(event=event, **value)), flush=True)
emit('init', conversation_id='session-7', init={})
emit('step_update', step_update=dict(step_type='agent_response', step_index=1, state='ACTIVE', text_delta='Hel'))
emit('step_update', step_update=dict(step_type='agent_response', step_index=1, state='DONE', text_delta='lo', usage=dict(input_tokens=100, cache_read_tokens=20)))
emit('result', result=dict(status='SUCCESS', conversation_id='session-7', response='Hello', usage=dict(input_tokens=200 if resumed else 100, output_tokens=18 if resumed else 10)))
)PY");
  agent.setSystemPrompt("Context");
  run("--literal");
  ASSERT_EQ(count(PhAgentEvent::Type::Error), 0);
  EXPECT_EQ(count(PhAgentEvent::Type::AssistantText), 0);
  EXPECT_EQ(count(PhAgentEvent::Type::Done), 1);
  EXPECT_EQ(events[0].text + events[1].text, "Hello");
  EXPECT_EQ(events[2].contextTokens, 120);
  EXPECT_EQ(events[2].outputTokens, 10);
  const auto state = agent.saveState();
  agent.reset();
  EXPECT_TRUE(agent.saveState().isNull());
  agent.restoreState(state);
  run("--literal");
  ASSERT_EQ(count(PhAgentEvent::Type::Error), 0);
  EXPECT_EQ(events[2].outputTokens, 8);
}

TEST_F(PhAntigravity, ReportsToolPairsEvenWhenOnlyDoneArrives) {
  script(R"PY(
json.loads(sys.stdin.readline())
for step in [dict(step_index=2,state='ACTIVE',step_type='tool',tool_info=dict(name='read_file',parameters={'path':'notes'})),dict(step_index=2,state='DONE',step_type='tool',tool_info=dict(name='read_file',output='contents')),dict(step_index=3,state='ERROR',step_type='tool',tool_info=dict(name='run_command',parameters={},error=dict(type='denied',message='permission required')))]:
 print(json.dumps(dict(event='step_update',step_update=step)))
print(json.dumps(dict(event='result',result=dict(status='SUCCESS',response='summary'))))
)PY");
  run();
  ASSERT_EQ(count(PhAgentEvent::Type::Error), 0);
  ASSERT_EQ(count(PhAgentEvent::Type::ToolCall), 2);
  ASSERT_EQ(count(PhAgentEvent::Type::ToolResult), 2);
  EXPECT_EQ(events[0].toolId, events[1].toolId);
  EXPECT_EQ(events[2].toolId, events[3].toolId);
  EXPECT_NE(events[0].toolId, events[2].toolId);
  EXPECT_EQ(events[0].toolArgs["path"], "notes");
  EXPECT_EQ(events[1].toolResult, "contents");
  EXPECT_TRUE(events[3].toolError);
  EXPECT_EQ(count(PhAgentEvent::Type::AssistantText), 1);
}

TEST_F(PhAntigravity, FailureStatusCannotBecomeSuccessEvenWithZeroExit) {
  for (const auto *status :
       {"ERROR", "CANCELED", "INTERRUPTED", "INVALID", "WAITING"}) {
    script("json.loads(sys.stdin.readline())\nprint(" +
           Json(Json::object(
                    {{"event", "result"},
                     {"result", Json::object({{"status", status},
                                              {"error", "failed turn"}})}})
                    .toJson())
               .toJson() +
           ")\n");
    run();
    ASSERT_EQ(count(PhAgentEvent::Type::Error), 1) << status;
    EXPECT_EQ(count(PhAgentEvent::Type::Done), 0);
    EXPECT_EQ(events[0].text, "failed turn");
  }
}

TEST_F(PhAntigravity, ReportsMalformedAndTruncatedStreams) {
  for (const auto &output :
       {std::string("diagnostic only"),
        Json::object({{"event", "step_update"}, {"step_update", 123}})
            .toJson()}) {
    script("json.loads(sys.stdin.readline())\nprint(" + Json(output).toJson() +
           ")\n");
    run();
    EXPECT_EQ(count(PhAgentEvent::Type::Error), 1);
    EXPECT_EQ(count(PhAgentEvent::Type::Done), 0);
  }
}

// More than a pipe holds: the write fails once the program has ended.
TEST_F(PhAntigravity, HearsOneThatEndedBeforeReadingThePrompt) {
  const std::string unread(1 << 20, 'x');
  script(R"PY(
print(json.dumps(dict(event='result', result=dict(status='SUCCESS', response='early reply'))))
)PY");
  run(unread);
  EXPECT_EQ(count(PhAgentEvent::Type::Error), 0);
  EXPECT_EQ(count(PhAgentEvent::Type::Done), 1);
  ASSERT_EQ(count(PhAgentEvent::Type::AssistantText), 1);
  EXPECT_EQ(events[0].text, "early reply");

  script("print('unexpected argument')\nsys.exit(2)\n");
  run(unread);
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].type, PhAgentEvent::Type::Error);
  EXPECT_NE(events[0].text.find("exited with code 2"), std::string::npos)
      << events[0].text;
  EXPECT_NE(events[0].text.find("unexpected argument"), std::string::npos)
      << events[0].text;
}

TEST_F(PhAntigravity, RejectsUnsupportedAttachmentsBeforeLaunching) {
  agent.setProgram("should-not-launch");
  PhAgentAttachment image;
  image.kind = PhAgentAttachment::Kind::Image;
  image.base64 = "image";
  agent.runTurn(PhAgentTurn{"look", {image}},
                [&](const auto &e) { events.push_back(e); });
  ASSERT_EQ(events.size(), 1);
  EXPECT_EQ(events[0].type, PhAgentEvent::Type::Error);
  EXPECT_NE(events[0].text.find("text only"), std::string::npos);
}

TEST_F(PhAntigravity, CancelsWithoutDoneOrError) {
  script("sys.stdin.readline()\ntime.sleep(30)\n");
  std::thread canceller([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    agent.cancel();
  });
  run();
  canceller.join();
  EXPECT_EQ(count(PhAgentEvent::Type::Error), 0);
  EXPECT_EQ(count(PhAgentEvent::Type::Done), 0);
}

TEST_F(PhAntigravity, ReportsSoftDenialInsteadOfEmptySuccess) {
  script(R"PY(
json.loads(sys.stdin.readline())
print(json.dumps(dict(event='result',result=dict(status='SUCCESS',response='',denied_actions=[dict(action='mcp',display_name='CallMcpTool')]))))
)PY");
  run();
  ASSERT_EQ(count(PhAgentEvent::Type::Error), 1);
  EXPECT_EQ(count(PhAgentEvent::Type::Done), 0);
  EXPECT_NE(events[0].text.find("CallMcpTool"), std::string::npos);

  // One that said what it could not do has answered.
  script(R"PY(
json.loads(sys.stdin.readline())
print(json.dumps(dict(event='result',result=dict(status='SUCCESS',response='I may not run that.',denied_actions=[dict(action='command')]))))
)PY");
  run();
  EXPECT_EQ(count(PhAgentEvent::Type::Error), 0);
  EXPECT_EQ(count(PhAgentEvent::Type::Done), 1);
}

TEST_F(PhAntigravity, ForgetsAConversationTheCliNoLongerHas) {
  script(R"PY(
json.loads(sys.stdin.readline())
print(json.dumps(dict(event='result',result=dict(status='ERROR',conversation_id='gone',error='conversation "gone" not found'))))
sys.exit(1)
)PY");
  agent.restoreState(Json::object({{"sessionId", "gone"}}));
  run();
  ASSERT_EQ(count(PhAgentEvent::Type::Error), 1);
  EXPECT_NE(events[0].text.find("starts a new one"), std::string::npos);
  EXPECT_TRUE(agent.saveState().isNull());
}

TEST_F(PhAntigravity,
       AuthenticatesMcpAndRoutesApprovalsWithoutGlobalConfigChanges) {
  setupMcp();
  script(R"PY(
import pathlib,urllib.request
args=sys.argv[1:]
root=pathlib.Path(args[args.index('--add-dir')+1])
assert (root.stat().st_mode & 0o077)==0
plugin=root/'.agents/plugins/phantom'
assert json.loads((plugin/'plugin.json').read_text())['name']=='phantom'
mcp=json.loads((plugin/'mcp_config.json').read_text())['mcpServers']['phantom']
assert mcp['headers']['Authorization']=='Bearer fixture-token'
assert '--dangerously-skip-permissions' not in args
assert '--no-server' in args
assert json.loads(args[args.index('--settings')+1])=={'permissions':{'allow':['mcp(phantom_phantom/*)']}}
assert 'fixture-token' not in ' '.join(args)
json.loads(sys.stdin.readline())
headers=dict(mcp['headers'], **{'Content-Type':'application/json'})
def rpc(method, params, n):
 data=json.dumps(dict(jsonrpc='2.0',id=n,method=method,params=params)).encode()
 with urllib.request.urlopen(urllib.request.Request(mcp['serverUrl'],data=data,headers=headers)) as response:
  result=json.load(response)
 assert 'error' not in result,result
 return result['result']
rpc('initialize',dict(protocolVersion='2025-06-18',capabilities={},clientInfo=dict(name='fixture',version='1')),0)
assert len(rpc('tools/list',{},1)['tools'])==2
for index,tool in enumerate(['read_probe','write_probe','write_probe']):
 info=dict(name='call_mcp_tool',parameters=dict(ServerName='phantom_phantom',ToolName=tool,Arguments=dict(value=index)))
 step=dict(step_type='tool',step_index=index,tool_info=info,state='ACTIVE')
 print(json.dumps(dict(event='step_update',step_update=step)),flush=True)
 result=rpc('tools/call',dict(name=tool,arguments=dict(value=index)),index+2)
 assert result['isError']==(index==1)
 step['state']='DONE'
 print(json.dumps(dict(event='step_update',step_update=step)),flush=True)
print(json.dumps(dict(event='result',result=dict(status='SUCCESS',conversation_id='session-fixture',response='Done'))))
)PY");
  run();
  checkMcp();
  const auto context = agent.saveState()["contextId"].asString();
  const auto path = fs::temp_directory_path() / ("phantom-agy-" + context);
  ASSERT_TRUE(fs::exists(path));
  agent.reset();
  EXPECT_FALSE(fs::exists(path));
}

#if defined(__linux__)
// bwrap overlays only the CLI profile; requests use a local model fixture.
TEST_F(PhAntigravity, DISABLED_InstalledCliUsesAuthenticatedMcpAndResumes) {
  setupMcp();
  PhHttpServer model;
  std::atomic<int> requests = 0;
  model.post("/v1beta/models/.*", [&](const PhHttpServer::Request &request,
                                      PhHttpServer::Reply &reply) {
    const bool title = request.path.find("flash-lite") != std::string::npos;
    const int step = title ? -1 : requests++;
    Json parts = Json::array();
    if (step >= 0 && step < 3) {
      parts.push(Json::object(
          {{"functionCall",
            Json::object(
                {{"name", "call_mcp_tool"},
                 {"args",
                  Json::object(
                      {{"ServerName", "phantom_phantom"},
                       {"ToolName", step == 0 ? "read_probe" : "write_probe"},
                       {"Arguments", Json::object({{"value", step}})}})}})}}));
    } else {
      parts.push(Json::object({{"text", "Fixture complete"}}));
    }
    if (step == 2)
      EXPECT_NE(request.body.find("rejected"), std::string::npos);
    const Json response = Json::object(
        {{"candidates",
          Json::array({Json::object(
              {{"content", Json::object({{"role", "model"}, {"parts", parts}})},
               {"finishReason", "STOP"},
               {"index", 0}})})},
         {"usageMetadata", Json::object({{"promptTokenCount", 100},
                                         {"candidatesTokenCount", 10},
                                         {"totalTokenCount", 110}})}});
    reply.set(200, "data: " + response.toJson() + "\n\n", "text/event-stream");
  });
  ASSERT_TRUE(model.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  const auto profile = directory / "profile";
  fs::create_directories(profile / "antigravity-cli");
  std::ofstream(profile / "antigravity-cli/settings.json")
      << Json::object({{"modelProvider", "gemini"}}).toJson();
  script(R"PY(
import os,pathlib
root=pathlib.Path(__file__).parent
profile=root/'profile'
os.environ['GEMINI_API_KEY']='fixture-only'
os.environ['GOOGLE_GEMINI_BASE_URL']='http://127.0.0.1:)PY" +
         std::to_string(model.port()) + R"PY('
args=['bwrap','--bind','/','/','--bind',str(profile),str(pathlib.Path.home()/'.gemini'),
      'agy',*sys.argv[1:],'--print-timeout','20s']
os.execvp(args[0],args)
)PY");
  agent.setModel("gemini-4-hydrogen-medium");
  run();
  checkMcp();
  EXPECT_EQ(requests.load(), 4);
  const auto state = agent.saveState();
  agent.reset();
  agent.restoreState(state);
  run("Continue the conversation");
  EXPECT_EQ(count(PhAgentEvent::Type::Done), 1);
  EXPECT_EQ(count(PhAgentEvent::Type::Error), 0);
  EXPECT_EQ(agent.saveState()["sessionId"], state["sessionId"]);
  EXPECT_EQ(requests.load(), 5);
  for (const auto &event : events)
    if (event.type == PhAgentEvent::Type::Usage)
      EXPECT_EQ(event.outputTokens, 10);
  model.stop();
}
#endif

// Exercises the installed CLI's real input and error protocol without a model
// call.
TEST_F(PhAntigravity, DISABLED_InstalledCliRejectsUnknownModel) {
  agent.setProgram("agy");
  agent.setModel("phantom-invalid-test-model");
  run();
  ASSERT_EQ(count(PhAgentEvent::Type::Error), 1);
  EXPECT_NE(events[0].text.find("invalid model selection"), std::string::npos);
  EXPECT_EQ(count(PhAgentEvent::Type::Done), 0);
}
TEST(PhAntigravityAgent, ParsesAntigravityStreamJsonTurn) {
  PhAntigravityAgent agent;
  agent.setProgram(writeFakeAntigravity());

  std::string text;
  bool done = false;
  agent.runTurn("hi", [&](const PhAgentEvent &e) {
    if (e.type == PhAgentEvent::Type::AssistantText)
      text += e.text;
    else if (e.type == PhAgentEvent::Type::Done)
      done = true;
  });

  EXPECT_EQ(text, "antigravity reply");
  EXPECT_TRUE(done);
}

#endif
