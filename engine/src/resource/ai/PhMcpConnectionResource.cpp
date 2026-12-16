#include "resource/ai/PhMcpConnectionResource.hpp"

#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/network/PhOAuth2Resource.hpp"
#include "settings/PhCredentialSettings.hpp"

#include <algorithm>
#include <mutex>
#include <thread>

namespace {
using Json = PhArchive;

bool sameEndpoint(const PhMcpEndpoint &a, const PhMcpEndpoint &b) {
  return a.transport == b.transport && a.command == b.command &&
         a.arguments == b.arguments && a.environment == b.environment &&
         a.workingDirectory == b.workingDirectory && a.url == b.url &&
         a.headers == b.headers && a.timeout == b.timeout;
}
} // namespace

struct PhMcpConnectionResource::Impl {
  mutable std::mutex mutex;
  PhMcpTransport transport = PhMcpTransport::Stdio;
  std::string command;
  std::vector<std::string> arguments;
  std::map<std::string, std::string> environment;
  std::map<std::string, std::string> secretEnvironment;
  std::string workingDirectory;
  std::string url;
  std::map<std::string, std::string> headers;
  std::string credential;
  PhRef<PhOAuth2Resource> oauth;
  std::vector<std::string> allowedTools;
  double timeout = 60;

  std::shared_ptr<PhMcpClient> client;
  PhDiagnostic status = PhDiagnostic::info("Not connected yet.");
  std::vector<std::string> toolNames; // as last listed
  bool listing = false;

  // The endpoint as the settings say now, secrets filled in; false with
  // `error` when one is missing.
  bool endpoint(PhMcpEndpoint &out, std::string &error) const {
    std::shared_ptr<PhOAuth2Resource> account;
    {
      std::lock_guard lock(mutex);
      out.transport = transport == PhMcpTransport::Stdio
                          ? PhMcpEndpoint::Transport::Stdio
                          : PhMcpEndpoint::Transport::Http;
      out.command = command;
      out.arguments = arguments;
      out.environment.assign(environment.begin(), environment.end());
      out.workingDirectory = workingDirectory;
      out.url = url;
      out.headers.assign(headers.begin(), headers.end());
      out.timeout = timeout;
      for (const auto &[variable, secret] : secretEnvironment) {
        auto value = phSecret(secret);
        if (!value) {
          error = "the secret " + secret + " (for " + variable +
                  ") is not set on this machine";
          return false;
        }
        out.environment.emplace_back(variable, *value);
      }
      if (!credential.empty()) {
        auto token = phSecret(credential);
        if (!token) {
          error = "the secret " + credential + " is not set on this machine";
          return false;
        }
        out.headers.emplace_back("Authorization", "Bearer " + *token);
      }
      account = oauth.shared();
    }
    if (!out.workingDirectory.empty() &&
        std::filesystem::path(out.workingDirectory).is_relative())
      out.workingDirectory =
          (PhFilePath::projectRoot() / out.workingDirectory).string();
    if (account && out.transport == PhMcpEndpoint::Transport::Http) {
      const PhOAuth2Result token = account->accessToken();
      if (!token.ok) {
        error = "no token from " + account->getName() + ": " + token.error;
        return false;
      }
      out.headers.emplace_back("Authorization",
                               "Bearer " + token.token.accessToken);
    }
    return true;
  }

  void note(PhDiagnostic diagnostic) {
    std::lock_guard lock(mutex);
    status = std::move(diagnostic);
  }

  std::shared_ptr<PhMcpClient> connect(std::string &error) {
    PhMcpEndpoint wanted;
    if (!endpoint(wanted, error)) {
      note(PhDiagnostic::error(error));
      return nullptr;
    }
    std::shared_ptr<PhMcpClient> current;
    std::shared_ptr<PhMcpClient> former;
    {
      std::lock_guard lock(mutex);
      // A new token (OAuth2's) is a new client too.
      if (!client || !sameEndpoint(client->endpoint(), wanted)) {
        former = std::move(client);
        client = std::make_shared<PhMcpClient>(std::move(wanted));
      }
      current = client;
    }
    if (former)
      former->close();
    if (!current->connect(error)) {
      note(PhDiagnostic::error(error));
      return nullptr;
    }
    return current;
  }

  std::vector<PhMcpTool> listTools(std::string &error) {
    auto current = connect(error);
    if (!current)
      return {};
    auto tools = current->tools(error);
    if (!error.empty()) {
      note(PhDiagnostic::error(error));
      return {};
    }
    std::vector<std::string> names;
    for (const auto &tool : tools)
      names.push_back(tool.name);
    const std::string server = current->serverName();
    {
      std::lock_guard lock(mutex);
      toolNames = names;
    }
    std::erase_if(tools,
                  [&](const PhMcpTool &tool) { return !allows(tool.name); });
    note(PhDiagnostic::ok(
        (server.empty() ? std::string("Connected") : "Connected to " + server) +
        ": " + std::to_string(tools.size()) + " tools."));
    return tools;
  }

  bool allows(const std::string &tool) const {
    std::lock_guard lock(mutex);
    return allowedTools.empty() ||
           std::find(allowedTools.begin(), allowedTools.end(), tool) !=
               allowedTools.end();
  }

  // Settings changed: the next use connects as they say.
  void forget() {
    std::shared_ptr<PhMcpClient> former;
    {
      std::lock_guard lock(mutex);
      former = std::move(client);
      toolNames.clear();
      status = PhDiagnostic::info("Not connected yet.");
    }
    if (former)
      former->close();
  }
};

namespace {
// The background listing of tool names for the editor's list. Not the
// asset's member: it may outlive it by one listing, holding only the state.
std::mutex gListersMutex;
std::vector<std::jthread> &listers() {
  static std::vector<std::jthread> threads;
  return threads;
}
} // namespace

PhMcpConnectionResource::PhMcpConnectionResource()
    : _impl(std::make_shared<Impl>()) {}

PhMcpConnectionResource::~PhMcpConnectionResource() {
  std::shared_ptr<PhMcpClient> client;
  {
    std::lock_guard lock(_impl->mutex);
    client = std::move(_impl->client);
  }
  if (client)
    client->close();
}

void PhMcpConnectionResource::onUnload() {
  _impl->forget();
  PhResource::onUnload();
}

#define PH_MCP_SETTING(Type, Name, member)                                     \
  Type PhMcpConnectionResource::get##Name() const {                            \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }                                                                            \
  void PhMcpConnectionResource::set##Name(const Type &value) {                 \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->member == value)                                              \
        return;                                                                \
      _impl->member = value;                                                   \
    }                                                                          \
    _impl->forget();                                                           \
  }

PH_MCP_SETTING(std::string, Command, command)
PH_MCP_SETTING(std::vector<std::string>, Arguments, arguments)
using PhMcpStringMap = std::map<std::string, std::string>;
PH_MCP_SETTING(PhMcpStringMap, Environment, environment)
PH_MCP_SETTING(PhMcpStringMap, SecretEnvironment, secretEnvironment)
PH_MCP_SETTING(std::string, WorkingDirectory, workingDirectory)
PH_MCP_SETTING(std::string, Url, url)
PH_MCP_SETTING(PhMcpStringMap, Headers, headers)
PH_MCP_SETTING(std::string, Credential, credential)
#undef PH_MCP_SETTING

PhMcpTransport PhMcpConnectionResource::getTransport() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->transport;
}
void PhMcpConnectionResource::setTransport(PhMcpTransport transport) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->transport == transport)
      return;
    _impl->transport = transport;
  }
  _impl->forget();
}

PhRef<PhOAuth2Resource> PhMcpConnectionResource::getOAuth() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->oauth.shared();
}
void PhMcpConnectionResource::setOAuth(PhRef<PhOAuth2Resource> oauth) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->oauth.shared() == oauth.shared())
      return;
    _impl->oauth = oauth.shared();
  }
  _impl->forget();
}

std::vector<std::string> PhMcpConnectionResource::getAllowedTools() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->allowedTools;
}
void PhMcpConnectionResource::setAllowedTools(
    const std::vector<std::string> &tools) {
  std::lock_guard lock(_impl->mutex);
  _impl->allowedTools = tools;
}

double PhMcpConnectionResource::getTimeout() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->timeout;
}
void PhMcpConnectionResource::setTimeout(double seconds) {
  seconds = std::max(1.0, seconds);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->timeout == seconds)
      return;
    _impl->timeout = seconds;
  }
  _impl->forget();
}

PhDiagnostic PhMcpConnectionResource::getStatus() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->status;
}

bool PhMcpConnectionResource::allows(const std::string &tool) const {
  return _impl->allows(tool);
}

std::shared_ptr<PhMcpClient>
PhMcpConnectionResource::client(std::string &error) {
  return _impl->connect(error);
}

std::vector<PhMcpTool> PhMcpConnectionResource::tools(std::string &error) {
  return _impl->listTools(error);
}

std::string PhMcpConnectionResource::getToolChoicesStr() {
  std::vector<std::string> names;
  {
    std::lock_guard lock(_impl->mutex);
    names = _impl->toolNames;
    if (names.empty() && !_impl->listing) {
      _impl->listing = true;
      // Starting a server takes seconds (npx): never on the asking thread.
      std::weak_ptr<Impl> state = _impl;
      std::lock_guard listersLock(gListersMutex);
      std::erase_if(listers(), [](std::jthread &t) { return !t.joinable(); });
      listers().emplace_back([state](std::stop_token) {
        if (auto impl = state.lock()) {
          std::string error;
          (void)impl->listTools(error);
          std::lock_guard lock(impl->mutex);
          impl->listing = false;
        }
      });
    }
  }
  std::string text;
  for (const auto &name : names)
    text += (text.empty() ? "" : ",") + name;
  return text;
}

std::string PhMcpConnectionResource::allowedToolChoices() {
  const std::string all = getToolChoicesStr();
  std::string allowed;
  for (size_t start = 0; start < all.size();) {
    const size_t end = std::min(all.find(',', start), all.size());
    if (const std::string name = all.substr(start, end - start); allows(name))
      allowed += (allowed.empty() ? "" : ",") + name;
    start = end + 1;
  }
  return allowed;
}

std::string PhMcpConnectionResource::test() {
  std::string error;
  const auto tools = this->tools(error);
  if (!error.empty())
    return Json::object({{"ok", false}, {"error", error}}).toJson();
  Json names = Json::array();
  for (const auto &tool : tools)
    names.push(tool.name);
  std::shared_ptr<PhMcpClient> client;
  {
    std::lock_guard lock(_impl->mutex);
    client = _impl->client;
  }
  return Json::object({{"ok", true},
                       {"server", client ? client->serverName() : ""},
                       {"tools", names}})
      .toJson();
}

std::string PhMcpConnectionResource::callTool(const std::string &tool,
                                              const std::string &arguments) {
  std::string error;
  if (!allows(tool))
    return Json::object({{"error", tool + " is not one of the tools allowed"}})
        .toJson();
  auto client = this->client(error);
  if (!client)
    return Json::object({{"error", error}}).toJson();
  bool ok = arguments.empty();
  const Json args = ok ? Json::object() : Json::fromJson(arguments, &ok);
  if (!ok)
    return Json::object({{"error", "the arguments are not JSON"}}).toJson();
  const Json result = client->call(tool, args, error);
  if (!error.empty())
    return Json::object({{"error", error}}).toJson();
  return result.toJson();
}

PH_REGISTRATION {
  PhEnum<PhMcpTransport>("McpTransport")
      .module("Resource")
      .value("Stdio", PhMcpTransport::Stdio)
      .value("Http", PhMcpTransport::Http);

  constexpr int kStdio = static_cast<int>(PhMcpTransport::Stdio);
  constexpr int kHttp = static_cast<int>(PhMcpTransport::Http);

  PhType<PhMcpConnectionResource>("McpConnectionResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::AssetIcon, "plug")
      .type_meta("label", std::string("MCP Server"))
      .type_meta(PhMeta::Description,
                 "Another program's tools, by MCP: a program this machine "
                 "runs (npx, uvx, a binary) or an address. An MCP Tools node "
                 "gives them to an Agent, an MCP Call node calls one.")
      .property("transport", &PhMcpConnectionResource::getTransport,
                &PhMcpConnectionResource::setTransport)
      .meta(PhMeta::Description,
            "Stdio: a program this machine runs, spoken to over its stdin "
            "and stdout. Http: an address (Streamable HTTP).")
      .property("command", &PhMcpConnectionResource::getCommand,
                &PhMcpConnectionResource::setCommand)
      .meta(PhMeta::EditorVisibleWhen, "transport")
      .meta(PhMeta::EditorVisibleEquals, kStdio)
      .meta(PhMeta::Description,
            "The program that is the server: npx, uvx, docker, a path.")
      .property("arguments", &PhMcpConnectionResource::getArguments,
                &PhMcpConnectionResource::setArguments)
      .meta(PhMeta::EditorVisibleWhen, "transport")
      .meta(PhMeta::EditorVisibleEquals, kStdio)
      .meta(PhMeta::Description,
            "What it is given, one each: -y, @modelcontextprotocol/"
            "server-filesystem, /data.")
      .property("environment", &PhMcpConnectionResource::getEnvironment,
                &PhMcpConnectionResource::setEnvironment)
      .meta(PhMeta::EditorVisibleWhen, "transport")
      .meta(PhMeta::EditorVisibleEquals, kStdio)
      .meta(PhMeta::Description,
            "Variables it is started with, besides this program's own.")
      .property("secretEnvironment",
                &PhMcpConnectionResource::getSecretEnvironment,
                &PhMcpConnectionResource::setSecretEnvironment)
      .meta(PhMeta::EditorVisibleWhen, "transport")
      .meta(PhMeta::EditorVisibleEquals, kStdio)
      .meta(PhMeta::Description,
            "Variables set to a secret: GITHUB_TOKEN = the name of the "
            "secret (this machine's settings, or --secret name=...).")
      .property("workingDirectory",
                &PhMcpConnectionResource::getWorkingDirectory,
                &PhMcpConnectionResource::setWorkingDirectory)
      .meta(PhMeta::EditorVisibleWhen, "transport")
      .meta(PhMeta::EditorVisibleEquals, kStdio)
      .meta(PhMeta::Description,
            "Where it runs; a relative path is in the project. Empty: this "
            "program's own.")
      .property("url", &PhMcpConnectionResource::getUrl,
                &PhMcpConnectionResource::setUrl)
      .meta(PhMeta::EditorVisibleWhen, "transport")
      .meta(PhMeta::EditorVisibleEquals, kHttp)
      .meta(PhMeta::Description,
            "The server's address: https://example.com/mcp.")
      .property("headers", &PhMcpConnectionResource::getHeaders,
                &PhMcpConnectionResource::setHeaders)
      .meta(PhMeta::EditorVisibleWhen, "transport")
      .meta(PhMeta::EditorVisibleEquals, kHttp)
      .meta(PhMeta::Description, "What goes with every request, besides a "
                                 "token.")
      .property("credential", &PhMcpConnectionResource::getCredential,
                &PhMcpConnectionResource::setCredential)
      .meta(PhMeta::EditorVisibleWhen, "transport")
      .meta(PhMeta::EditorVisibleEquals, kHttp)
      .meta(PhMeta::Description,
            "The name of the secret sent as its bearer token "
            "(Authorization: Bearer ...).")
      .property("oauth", &PhMcpConnectionResource::getOAuth,
                &PhMcpConnectionResource::setOAuth)
      .meta(PhMeta::EditorVisibleWhen, "transport")
      .meta(PhMeta::EditorVisibleEquals, kHttp)
      .meta(PhMeta::Description,
            "An OAuth2 account whose access token is sent as the bearer "
            "token.")
      .property("allowedTools", &PhMcpConnectionResource::getAllowedTools,
                &PhMcpConnectionResource::setAllowedTools)
      .meta("options_method", "getToolChoicesStr")
      .meta(PhMeta::Description,
            "The tools that may be used, by name. Empty: all the server has, "
            "now and later.")
      .method("getToolChoicesStr", &PhMcpConnectionResource::getToolChoicesStr)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description, "The server's tools, as last listed.")
      .property("timeout", &PhMcpConnectionResource::getTimeout,
                &PhMcpConnectionResource::setTimeout)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Description,
            "Seconds a request waits for its answer before it fails.")
      .readonly_property("status", &PhMcpConnectionResource::getStatus)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "How the connection is.")
      .method("test", &PhMcpConnectionResource::test)
      .meta(PhMeta::AssetAction, "Test")
      .meta(PhMeta::Description,
            "Connects, lists the tools and says how it went (JSON: ok, "
            "server, tools, error).")
      .method("callTool", &PhMcpConnectionResource::callTool)
      .params({"tool", "arguments"})
      .meta(PhMeta::Description,
            "Calls one of its tools with arguments (a JSON object) and gives "
            "the server's answer (JSON), or {error}.");
}
