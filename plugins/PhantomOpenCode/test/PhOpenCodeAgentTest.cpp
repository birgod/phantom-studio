#include "PhOpenCodeAgent.hpp"

#include "ai/PhMcpServer.hpp"
#include "ai/PhToolCatalog.hpp"
#include "math/PhRandom.hpp"
#include "network/PhHttpServer.hpp"
#include "reflection/PhReflection.hpp"
#include "PhOpenCodeModelNode.hpp"
#include "PhOpenCodeProvider.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#include <gtest/gtest.h>

namespace {
using Json = PhArchive;
namespace fs = std::filesystem;

#ifndef PH_TEST_PYTHON
#define PH_TEST_PYTHON "python3"
#endif

// The Agent Client Protocol as OpenCode 2.6 speaks it, without a model: each
// request goes to `on_<method>`, which a test's script may replace, and every
// message is written down.
constexpr const char *kServer = "#!/usr/bin/env " PH_TEST_PYTHON "\n"
                                R"PY(
import json, os, pathlib, sys, time, urllib.request
here = pathlib.Path(__file__).parent
config = json.loads(os.environ['OPENCODE_CONFIG_CONTENT'])
agent = config['agents']['phantom']
state = dict(servers=[])
def note(**what):
    with open(here / 'log', 'a') as log: log.write(json.dumps(what) + '\n')
def send(**message): print(json.dumps(dict(jsonrpc='2.0', **message)), flush=True)
def update(what_kind, **what):
    send(method='session/update', params=dict(sessionId='ses_1', update=dict(sessionUpdate=what_kind, **what)))
def say(text): update('agent_message_chunk', messageId='m', content=dict(type='text', text=text))
def ask(call):
    send(id=0, method='session/request_permission', params=dict(sessionId='ses_1', toolCall=call, options=[
        dict(optionId='once', kind='allow_once', name='Allow once'),
        dict(optionId='always', kind='allow_always', name='Always allow'),
        dict(optionId='reject', kind='reject_once', name='Reject')]))
    return json.loads(sys.stdin.readline())['result']['outcome']['optionId']
def tool(id, name, args, permission=False):
    update('tool_call', toolCallId=id, name=name, title=name, kind='other', status='pending', rawInput={})
    if permission and ask(dict(toolCallId=id, name=name, title=name, rawInput=args)) != 'once':
        update('tool_call_update', toolCallId=id, status='failed', content=[dict(type='content', content=dict(type='text', text='The user declined this tool call'))])
        return False
    update('tool_call_update', toolCallId=id, status='in_progress', rawInput=args)
    return True
def finish(id, text, status='completed'):
    update('tool_call_update', toolCallId=id, status=status, content=[dict(type='content', content=dict(type='text', text=text))])
def rpc(method, params, n):
    server = state['servers'][0]
    headers = {h['name']: h['value'] for h in server['headers']}
    headers['Content-Type'] = 'application/json'
    data = json.dumps(dict(jsonrpc='2.0', id=n, method=method, params=params)).encode()
    with urllib.request.urlopen(urllib.request.Request(server['url'], data=data, headers=headers), timeout=10) as answer:
        value = json.load(answer)
    assert 'error' not in value, value
    return value['result']
def options(): return dict(configOptions=[dict(id='model', currentValue='a/b'), dict(id='mode', currentValue=config['default_agent'])])
def on_initialize(p): return dict(protocolVersion=1)
def on_session_new(p):
    state['servers'] = p['mcpServers']
    return dict(sessionId='ses_1', **options())
def on_session_resume(p):
    state['servers'] = p['mcpServers']
    return options()
def on_session_set_config_option(p): return options()
def on_session_delete(p): return {}
def on_session_prompt(p):
    say('ok')
    return dict(stopReason='end_turn')
#SCRIPT
note(start=sys.argv[1:], pid=os.getpid(), config=config)
for line in sys.stdin:
    message = json.loads(line)
    note(method=message['method'], params=message['params'])
    try:
        result = globals()['on_' + message['method'].replace('/', '_')](message['params'])
        send(id=message['id'], result=result)
    except LookupError as error:
        send(id=message['id'], error=dict(code=error.args[0], message=error.args[1]))
)PY";

class PhOpenCode : public ::testing::Test {
protected:
  fs::path directory =
      fs::temp_directory_path() / ("ph-opencode-" + PhRandom::randId());
  PhMcpServer server;
  PhOpenCodeAgent agent;
  std::vector<PhAgentEvent> events;
  int reads = 0, writes = 0;

  void SetUp() override {
    fs::create_directories(directory);
    agent.setWorkingDirectory(directory.string());
    server.setAuthToken("fixture-token-\"-\\");
    const Json schema = Json::object(
        {{"type", "object"},
         {"properties",
          Json::object({{"value", Json::object({{"type", "integer"}})}})}});
    server.catalog().add({"read_probe", "Read fixture", schema,
                          [&](const Json &) {
                            ++reads;
                            return Json::object({{"value", 0}});
                          },
                          true});
    server.catalog().add(
        {"write_probe", "Write fixture", schema, [&](const Json &) {
           ++writes;
           return Json::object({{"value", 2}});
         }});
    agent.setMcpServer(&server);
  }
  void TearDown() override {
    agent.reset();
    server.stop();
    fs::remove_all(directory);
  }
  void script(const std::string &code = {}) {
    std::string text = kServer;
    const std::string mark = "#SCRIPT\n";
    text.replace(text.find(mark), mark.size(), code + "\n");
    const auto path = directory / "opencode";
    std::ofstream(path) << text;
    fs::permissions(path, fs::perms::owner_all);
    agent.setProgram(path.string());
  }
  void run(const PhAgentTurn &turn = {"hello", {}}) {
    events.clear();
    agent.runTurn(turn, [&](const PhAgentEvent &e) { events.push_back(e); });
  }
  std::vector<PhAgentEvent> of(PhAgentEvent::Type type) const {
    std::vector<PhAgentEvent> out;
    std::copy_if(events.begin(), events.end(), std::back_inserter(out),
                 [&](const auto &e) { return e.type == type; });
    return out;
  }
  // What the CLI was started with and sent; `method` alone when given.
  std::vector<Json> log(const std::string &method = {}) const {
    std::vector<Json> out;
    std::ifstream file(directory / "log");
    for (std::string line; std::getline(file, line);)
      if (Json j = Json::fromJson(line);
          method.empty() || j.value("method", std::string()) == method)
        out.push_back(std::move(j));
    return out;
  }
  std::vector<Json> starts() const {
    auto all = log();
    std::erase_if(all, [](const Json &j) { return !j.has("start"); });
    return all;
  }
  std::string effect(const Json &config, const std::string &action) const {
    std::string found;
    for (const auto &rule :
         config["agents"]["phantom"]["permissions"].elements()) {
      const auto pattern = rule.value("action", std::string());
      if (pattern == action || pattern == "*" ||
          (pattern.ends_with("*") &&
           action.starts_with(pattern.substr(0, pattern.size() - 1))))
        found = rule.value("effect", std::string());
    }
    return found;
  }
};
} // namespace

#if !defined(_WIN32)
TEST_F(PhOpenCode, AsksForItsOwnToolsAndReportsTheEnginesOnce) {
  script(R"PY(
def on_session_prompt(p):
    names = sorted(t['name'] for t in rpc('tools/list', {}, 1)['tools'])
    assert names == ['read_probe', 'write_probe'], names
    say('Loo'); say('king.')
    for i, name in enumerate(['read_probe', 'write_probe', 'write_probe']):
        tool('p%d' % i, 'phantom_' + name, dict(value=i))
        result = rpc('tools/call', dict(name=name, arguments=dict(value=i)), i + 2)
        assert result['isError'] == (i == 1), result
        finish('p%d' % i, 'x')
    if tool('s1', 'shell', dict(command='ls'), permission=True): finish('s1', 'a.txt')
    assert not tool('s2', 'shell', dict(command='rm a.txt'), permission=True)
    update('usage_update', used=1200, size=200000)
    return dict(stopReason='cancelled', usage=dict(inputTokens=9, outputTokens=30, thoughtTokens=12))
)PY");
  std::vector<std::string> asked;
  agent.setApprovalCallback([&](const PhAgentToolUse &use) {
    asked.push_back(use.name + use.args.toJson());
    // The card is there to be answered on.
    EXPECT_EQ(events.back().type, PhAgentEvent::Type::ToolCall);
    EXPECT_EQ(events.back().toolId, use.id);
    return use.args.value("value", 0) == 2 ||
           use.args.value("command", std::string()) == "ls";
  });
  run();
  for (const auto &error : of(PhAgentEvent::Type::Error))
    ADD_FAILURE() << error.text;
  EXPECT_EQ(asked, (std::vector<std::string>{
                       "write_probe{\"value\":1}", "write_probe{\"value\":2}",
                       "shell{\"command\":\"ls\"}",
                       "shell{\"command\":\"rm a.txt\"}"}));
  EXPECT_EQ(reads, 1);
  EXPECT_EQ(writes, 1);
  EXPECT_EQ(of(PhAgentEvent::Type::ToolCall).size(), 5u);
  const auto results = of(PhAgentEvent::Type::ToolResult);
  ASSERT_EQ(results.size(), 5u);
  EXPECT_EQ(results[3].toolResult, "a.txt");
  EXPECT_FALSE(results[3].toolError);
  EXPECT_TRUE(results[4].toolError);
  EXPECT_EQ(of(PhAgentEvent::Type::AssistantDelta).size(), 2u);
  const auto usage = of(PhAgentEvent::Type::Usage);
  ASSERT_EQ(usage.size(), 1u);
  EXPECT_EQ(usage[0].contextTokens, 1200);
  EXPECT_EQ(usage[0].outputTokens, 42);
  // A refusal ends OpenCode's turn; the conversation goes on.
  EXPECT_EQ(of(PhAgentEvent::Type::Done).size(), 1u);
}

TEST_F(PhOpenCode, IsToldToAskWhateverTheProjectAllows) {
  script();
  agent.setSystemPrompt("Use Phantom tools.");
  run();
  ASSERT_EQ(starts().size(), 1u);
  const Json config = starts()[0]["config"];
  EXPECT_EQ(starts()[0]["start"].toJson(), "[\"acp\"]");
  EXPECT_EQ(config["default_agent"], "phantom");
  EXPECT_FALSE(config["automations"].asBool(true));
  EXPECT_FALSE(config["agents"]["phantom"].has("system"));
  EXPECT_EQ(effect(config, "shell"), "ask");
  EXPECT_EQ(effect(config, "edit"), "ask");
  EXPECT_EQ(effect(config, "subagent"), "deny");
  EXPECT_EQ(effect(config, "opencode_session_create"), "deny");
  EXPECT_EQ(effect(config, "phantom_write_probe"), "allow");
  // The token stays out of the environment its commands inherit.
  EXPECT_EQ(config.toJson().find("fixture-token"), std::string::npos);
  const std::string path = config["instructions"][0].asString();
  std::stringstream said;
  said << std::ifstream(path).rdbuf();
  EXPECT_EQ(said.str(), "Use Phantom tools.");
  agent.reset();
  EXPECT_FALSE(fs::exists(path));
}

TEST_F(PhOpenCode, SetsTheAgentWhenAnotherOneWon) {
  script("def options(): return dict(configOptions=[dict(id='mode', "
         "currentValue='build')])");
  run();
  const auto set = log("session/set_config_option");
  ASSERT_EQ(set.size(), 1u);
  EXPECT_EQ(set[0]["params"]["configId"], "mode");
  EXPECT_EQ(set[0]["params"]["value"], "phantom");
}

TEST_F(PhOpenCode, ACharacterHasOnlyTheEnginesTools) {
  script();
  agent.setReplacesBuiltInAgent(true);
  agent.setSystemPrompt("You are Mio.");
  run();
  ASSERT_EQ(starts().size(), 1u);
  const Json config = starts()[0]["config"];
  EXPECT_EQ(config["agents"]["phantom"]["system"], "You are Mio.");
  EXPECT_FALSE(config.has("instructions"));
  for (const auto *action : {"shell", "read", "webfetch", "execute"})
    EXPECT_EQ(effect(config, action), "deny") << action;
  EXPECT_EQ(effect(config, "phantom_read_probe"), "allow");
  EXPECT_NE(log("session/new")[0]["params"]["cwd"], directory.string());
}

TEST_F(PhOpenCode, OneProcessHoldsTheConversationAndANewOneResumesIt) {
  script();
  agent.setModel("a/b");
  run();
  run();
  EXPECT_EQ(starts().size(), 1u);
  EXPECT_EQ(log("session/set_config_option").size(), 1u);
  agent.setModel("a/c");
  run();
  EXPECT_EQ(starts().size(), 1u);
  EXPECT_EQ(log("session/set_config_option").size(), 2u);

  // The prompt is fixed at launch.
  agent.setSystemPrompt("Other");
  run();
  EXPECT_EQ(starts().size(), 2u);
  ASSERT_EQ(log("session/resume").size(), 1u);
  EXPECT_EQ(log("session/resume")[0]["params"]["sessionId"], "ses_1");

  const Json state = agent.saveState();
  agent.reset();
  EXPECT_TRUE(agent.saveState().isNull());
  agent.restoreState(state);
  run();
  EXPECT_EQ(log("session/resume").size(), 2u);
  EXPECT_EQ(log("session/new").size(), 1u);
  EXPECT_EQ(of(PhAgentEvent::Type::Done).size(), 1u);
}

TEST_F(PhOpenCode, CarriesPicturesAndDocumentsAndNoCommands) {
  script();
  PhAgentAttachment image, document;
  image.kind = PhAgentAttachment::Kind::Image;
  image.mimeType = "image/png";
  image.base64 = "AAAA";
  document.kind = PhAgentAttachment::Kind::Document;
  document.name = "plan.pdf";
  document.mimeType = "application/pdf";
  document.base64 = "BBBB";
  run({" /review it", {image, document}});
  const Json prompt = log("session/prompt")[0]["params"]["prompt"];
  EXPECT_EQ(prompt[0]["text"], "<message>\n /review it\n</message>");
  EXPECT_EQ(prompt[1]["data"], "AAAA");
  EXPECT_EQ(prompt[1]["mimeType"], "image/png");
  EXPECT_EQ(prompt[2]["resource"]["blob"], "BBBB");
  EXPECT_EQ(prompt[2]["resource"]["uri"], "file:///plan.pdf");
}

TEST_F(PhOpenCode, ReportsWhatWentWrongAndGoesOn) {
  script("def on_session_prompt(p): raise LookupError(-32000, 'Login needed')");
  run();
  ASSERT_EQ(events.size(), 1u);
  EXPECT_NE(events[0].text.find("Login needed"), std::string::npos);
  EXPECT_NE(events[0].text.find("opencode auth login"), std::string::npos);

  script("def on_session_resume(p): raise LookupError(-32602, 'Invalid "
         "params: session not found: ses_1')");
  run();
  ASSERT_EQ(events.size(), 1u);
  EXPECT_NE(events[0].text.find("starts a new one"), std::string::npos);
  EXPECT_TRUE(agent.saveState().isNull());
  run();
  EXPECT_EQ(of(PhAgentEvent::Type::Done).size(), 1u);

  script("print('out of memory', flush=True); sys.exit(3)");
  agent.reset();
  run();
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].text, "OpenCode exited with code 3: out of memory");

  agent.setProgram((directory / "missing").string());
  run();
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].type, PhAgentEvent::Type::Error);
}

TEST_F(PhOpenCode, SaysWhyItEndedBeforeReadingThePrompt) {
  script(R"PY(
for line in sys.stdin:
    message = json.loads(line)
    if message['method'] == 'initialize':
        send(id=message['id'], result={})
        continue
    send(id=message['id'], result=dict(sessionId='ses_1', **options()))
    print('out of memory', flush=True)
    os._exit(3)
)PY");
  // More than a pipe holds: the write fails once the program has ended.
  run({std::string(1 << 20, 'x'), {}});
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].type, PhAgentEvent::Type::Error);
  EXPECT_EQ(events[0].text, "OpenCode exited with code 3: out of memory");
}

TEST_F(PhOpenCode, CancelsWithoutDoneOrErrorAndResumes) {
  script(R"PY(
def on_session_prompt(p):
    say('ok')
    if 'wait' in p['prompt'][0]['text']: time.sleep(30)
    return dict(stopReason='end_turn')
)PY");
  std::atomic<bool> started = false;
  std::thread canceller([&] {
    while (!started)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    agent.cancel();
  });
  events.clear();
  agent.runTurn("wait", [&](const PhAgentEvent &event) {
    events.push_back(event);
    started = true;
  });
  canceller.join();
  EXPECT_EQ(events.size(), 1u);
  run();
  EXPECT_EQ(of(PhAgentEvent::Type::Done).size(), 1u);
  EXPECT_EQ(log("session/resume").size(), 1u);
}

// What an LLM node asks: the whole conversation in one turn, with no tools
// and nothing left behind in OpenCode's list of sessions.
TEST_F(PhOpenCode, CompletesAConversationAndForgetsIt) {
  script();
  agent.setReplacesBuiltInAgent(true);
  agent.setTools({false, {}});
  PhAiRequest request;
  request.model = "a/b";
  request.messages = {{PhAiRole::System, "Be brief."},
                      {PhAiRole::User, "One?"},
                      {PhAiRole::Assistant, "Two."},
                      {PhAiRole::User, "Three?"}};
  std::string streamed;
  const auto reply =
      agent.complete(request, [&](const std::string &t) { streamed += t; });
  ASSERT_TRUE(reply.ok) << reply.errorMessage;
  EXPECT_EQ(reply.message.content, "ok");
  EXPECT_EQ(streamed, "ok");
  EXPECT_EQ(starts()[0]["config"]["agents"]["phantom"]["system"], "Be brief.");
  EXPECT_TRUE(log("session/new")[0]["params"]["mcpServers"].empty());
  EXPECT_EQ(log("session/prompt")[0]["params"]["prompt"][0]["text"],
            "user: One?\n\nassistant: Two.\n\nuser: Three?");
  EXPECT_EQ(log("session/delete").size(), 1u);
  EXPECT_TRUE(agent.saveState().isNull());

  std::stop_source stop;
  stop.request_stop();
  request.stop = stop.get_token();
  EXPECT_FALSE(agent.complete(request).ok);
}

TEST_F(PhOpenCode, ACompletionThatFailsLeavesNoSessionEither) {
  script(R"PY(
def on_session_prompt(p): raise LookupError(-32603, 'Free usage limit reached')
)PY");
  PhAiRequest request;
  request.messages = {{PhAiRole::User, "One?"}};
  const auto reply = agent.complete(request);
  EXPECT_FALSE(reply.ok);
  EXPECT_NE(reply.errorMessage.find("Free usage limit"), std::string::npos)
      << reply.errorMessage;
  EXPECT_EQ(log("session/delete").size(), 1u);
}

// The installed OpenCode against a local model: what it is told holds in the
// real one -- it asks although the project allows everything, sees Phantom's
// tools, and picks the conversation up.
TEST_F(PhOpenCode, DISABLED_InstalledOpenCodeAsksAndUsesPhantomTools) {
  PhHttpServer model;
  std::atomic<int> requests = 0;
  std::string lastBody;
  model.post("/v1/chat/completions", [&](const PhHttpServer::Request &request,
                                         PhHttpServer::Reply &reply) {
    const Json body = Json::fromJson(request.body);
    Json delta = Json::object({{"role", "assistant"}, {"content", "Finished"}});
    // Without tools it is the request for a title.
    if (!body["tools"].empty()) {
      lastBody = request.body;
      const int step = requests++;
      if (step < 4) {
        const std::string name = step == 0   ? "phantom_read_probe"
                                 : step == 3 ? "shell"
                                             : "phantom_write_probe";
        const Json arguments =
            step == 3 ? Json::object({{"command", "echo hi > made.txt"},
                                      {"description", "Make a file"}})
                      : Json::object({{"value", step}});
        delta = Json::object(
            {{"role", "assistant"},
             {"tool_calls",
              Json::array({Json::object(
                  {{"index", 0},
                   {"id", "call_" + std::to_string(step)},
                   {"type", "function"},
                   {"function",
                    Json::object({{"name", name},
                                  {"arguments", arguments.toJson()}})}})})}});
      }
    }
    const auto chunk = [](const Json &delta, const Json &finish) {
      return "data: " +
             Json::object(
                 {{"id", "x"},
                  {"object", "chat.completion.chunk"},
                  {"created", 1},
                  {"model", "m"},
                  {"choices",
                   Json::array({Json::object({{"index", 0},
                                              {"delta", delta},
                                              {"finish_reason", finish}})})},
                  {"usage", Json::object({{"prompt_tokens", 100},
                                          {"completion_tokens", 10},
                                          {"total_tokens", 110}})}})
                 .toJson() +
             "\n\n";
    };
    reply.set(200,
              chunk(delta, Json()) +
                  chunk(Json::object(),
                        delta.has("tool_calls") ? "tool_calls" : "stop") +
                  "data: [DONE]\n\n",
              "text/event-stream");
  });
  ASSERT_TRUE(model.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  std::ofstream(directory / "opencode.json")
      << Json::object(
             {{"permissions",
               Json::array({Json::object({{"action", "*"},
                                          {"resource", "*"},
                                          {"effect", "allow"}})})},
              {"providers",
               Json::object(
                   {{"fixture",
                     Json::object(
                         {{"name", "Fixture"},
                          {"package", "@ai-sdk/openai-compatible"},
                          {"settings",
                           Json::object(
                               {{"baseURL", "http://127.0.0.1:" +
                                                std::to_string(model.port()) +
                                                "/v1"},
                                {"apiKey", "x"}})},
                          {"models",
                           Json::object(
                               {{"m", Json::object({{"name", "M"}})}})}})}})}})
             .toJson();
  agent.setModel("fixture/m");
  agent.setSystemPrompt("PHANTOM-PROMPT");
  std::vector<std::string> asked;
  agent.setApprovalCallback([&](const PhAgentToolUse &use) {
    asked.push_back(use.name);
    return use.args.value("value", 0) != 1;
  });
  run({"/review", {}});
  for (const auto &error : of(PhAgentEvent::Type::Error))
    ADD_FAILURE() << error.text;
  EXPECT_EQ(asked,
            (std::vector<std::string>{"write_probe", "write_probe", "shell"}));
  EXPECT_EQ(reads, 1);
  EXPECT_EQ(writes, 1);
  EXPECT_TRUE(fs::exists(directory / "made.txt"));
  EXPECT_EQ(of(PhAgentEvent::Type::ToolCall).size(), 4u);
  EXPECT_EQ(of(PhAgentEvent::Type::ToolResult).size(), 4u);
  EXPECT_EQ(of(PhAgentEvent::Type::Done).size(), 1u);
  EXPECT_NE(lastBody.find("PHANTOM-PROMPT"), std::string::npos);

  const Json state = agent.saveState();
  agent.reset();
  agent.restoreState(state);
  run({"Go on", {}});
  EXPECT_EQ(of(PhAgentEvent::Type::Done).size(), 1u);
  EXPECT_NE(lastBody.find("/review"), std::string::npos);
  model.stop();
}
#endif

TEST(PhOpenCodeProvider, ReadsTheNamesOfItsModels) {
  EXPECT_EQ(PhOpenCodeProvider::modelName("opencode/big-pickle\r"),
            "opencode/big-pickle");
  EXPECT_EQ(PhOpenCodeProvider::modelName("openrouter/z-ai/glm-5"),
            "openrouter/z-ai/glm-5");
  for (const auto *line : {"", "Fetching models", "see https://opencode.ai now",
                           "/x", "x/", "plain"})
    EXPECT_EQ(PhOpenCodeProvider::modelName(line), "") << line;
}

TEST(PhOpenCodeModelNode, IsNamedByModelOnly) {
  auto *type = PhTypeRegistry::getType<PhOpenCodeModelNode>();
  ASSERT_TRUE(type);
  EXPECT_TRUE(type->findProperty("model"));
  EXPECT_FALSE(type->findProperty("temperature"));
}
