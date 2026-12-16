#include "ai/PhMcpClient.hpp"

#include "network/PhHttpClient.hpp"
#include "network/PhJsonRpcPeer.hpp"
#include "network/PhRpcTransport.hpp"
#include "os/PhProcess.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>

namespace {
using Json = PhArchive;

constexpr const char *kProtocolVersion = "2025-06-18";

// The stop of the call being sent on this thread: an HTTP request is the
// call, and has to end when it is stopped.
thread_local std::stop_token tCallStop;

// A program's stdin and stdout, one message a line.
class ProcessTransport : public PhRpcTransport {
private:
  PhProcess _process;
  std::atomic<bool> _closed{false};

public:
  bool start(const PhMcpEndpoint &endpoint, std::string &error) {
    // Its own group: a server started through npx or uvx is a grandchild,
    // and would outlive a client that ended only the launcher.
    _process.setProcessGroup(true);
    if (!_process.start(endpoint.command, endpoint.arguments,
                        endpoint.environment, {}, endpoint.workingDirectory)) {
      error = "could not start " + endpoint.command;
      return false;
    }
    return true;
  }
  bool running() const { return !_closed && _process.isRunning(); }

  bool send(const std::string &message) override {
    return !_closed && _process.writeLine(message);
  }
  bool receive(std::string &message) override {
    std::string line;
    while (!_closed && _process.readLine(line)) {
      // A server that prints what it is doing on stdout is not speaking.
      const size_t start = line.find_first_not_of(" \t\r");
      if (start != std::string::npos && line[start] == '{') {
        message = line.substr(start);
        return true;
      }
    }
    return false;
  }
  void close() override {
    if (_closed.exchange(true))
      return;
    _process.closeStdin();
    _process.terminate();
  }
};

// Streamable HTTP: each message is a POST, and what answers it -- JSON, or a
// stream of events -- is what is received next.
class HttpTransport : public PhRpcTransport {
private:
  PhMcpEndpoint _endpoint;
  std::string _base;
  std::string _path;
  std::mutex _mutex;
  std::condition_variable _arrived;
  std::deque<std::string> _inbox;
  bool _closed = false;
  std::string _session;
  std::string _protocol;

  void deliver(std::string message) {
    {
      std::lock_guard lock(_mutex);
      _inbox.push_back(std::move(message));
    }
    _arrived.notify_all();
  }

  void deliverEvents(const std::string &body) {
    std::string data;
    size_t start = 0;
    auto flush = [&] {
      if (!data.empty())
        deliver(std::move(data));
      data.clear();
    };
    while (start <= body.size()) {
      size_t end = body.find('\n', start);
      if (end == std::string::npos)
        end = body.size();
      std::string line = body.substr(start, end - start);
      if (!line.empty() && line.back() == '\r')
        line.pop_back();
      if (line.empty())
        flush();
      else if (line.starts_with("data:"))
        data += (data.empty() ? "" : "\n") +
                line.substr(line.size() > 5 && line[5] == ' ' ? 6 : 5);
      start = end + 1;
    }
    flush();
  }

public:
  explicit HttpTransport(PhMcpEndpoint endpoint)
      : _endpoint(std::move(endpoint)) {
    std::tie(_base, _path) = phSplitUrl(_endpoint.url);
    if (_path.empty())
      _path = "/";
  }

  void setProtocol(std::string version) {
    std::lock_guard lock(_mutex);
    _protocol = std::move(version);
  }

  bool send(const std::string &message) override {
    PhHttpClient::Headers headers = _endpoint.headers;
    headers.emplace_back("Accept", "application/json, text/event-stream");
    {
      std::lock_guard lock(_mutex);
      if (_closed)
        return false;
      if (!_session.empty())
        headers.emplace_back("Mcp-Session-Id", _session);
      if (!_protocol.empty())
        headers.emplace_back("MCP-Protocol-Version", _protocol);
    }
    PhHttpClient client(_base);
    client.setConnectionTimeout(10);
    client.setReadTimeout(std::max(1, static_cast<int>(_endpoint.timeout)));
    client.setStopToken(tCallStop);
    const auto response =
        client.post(_path, message, "application/json", headers);
    if (std::string session = response.header("mcp-session-id");
        !session.empty()) {
      std::lock_guard lock(_mutex);
      _session = std::move(session);
    }
    if (!response.ok()) {
      // A request that will never be answered is answered with why, at
      // once, not left to time out.
      const Json sent = Json::fromJson(message);
      if (sent.has("id") && sent.has("method")) {
        std::string why =
            response.status == 0
                ? "no answer from " + _endpoint.url +
                      (response.error.empty() ? ""
                                              : " (" + response.error + ")")
                : "HTTP " + std::to_string(response.status) +
                      (response.body.empty()
                           ? ""
                           : ": " + response.body.substr(0, 300));
        deliver(Json::object({{"jsonrpc", "2.0"},
                              {"id", sent["id"]},
                              {"error", Json::object({{"code", -32000},
                                                      {"message", why}})}})
                    .toJson());
      }
      return true;
    }
    if (response.body.empty())
      return true; // 202: a notification or a response, taken
    if (response.header("content-type").find("text/event-stream") !=
        std::string::npos)
      deliverEvents(response.body);
    else
      deliver(response.body);
    return true;
  }

  bool receive(std::string &message) override {
    std::unique_lock lock(_mutex);
    _arrived.wait(lock, [&] { return _closed || !_inbox.empty(); });
    if (_inbox.empty())
      return false;
    message = std::move(_inbox.front());
    _inbox.pop_front();
    return true;
  }

  void close() override {
    {
      std::lock_guard lock(_mutex);
      _closed = true;
    }
    _arrived.notify_all();
  }
};

PhMcpTool toolFrom(const Json &listed) {
  PhMcpTool tool;
  tool.name = listed.value("name", "");
  tool.title = listed.value("title", listed["annotations"].value("title", ""));
  tool.description = listed.value("description", "");
  tool.inputSchema = listed["inputSchema"].isObject()
                         ? listed["inputSchema"]
                         : Json::object({{"type", "object"}});
  tool.readOnly = listed["annotations"].value("readOnlyHint", false);
  return tool;
}
} // namespace

struct PhMcpClient::Impl {
  PhMcpEndpoint endpoint;
  mutable std::mutex mutex;
  std::unique_ptr<PhJsonRpcPeer> peer;
  ProcessTransport *process = nullptr; // owned by the peer
  std::string serverName;
  std::vector<PhMcpTool> tools;
  // Set from the peer's reader thread when the server says they changed.
  std::shared_ptr<std::atomic<bool>> toolsStale =
      std::make_shared<std::atomic<bool>>(true);

  int timeoutMs() const {
    return std::max(1000, static_cast<int>(endpoint.timeout * 1000));
  }

  bool open() const { return peer && (!process || process->running()); }

  void shut() {
    if (peer)
      peer->stop();
    peer.reset();
    process = nullptr;
    toolsStale->store(true);
  }
};

PhMcpClient::PhMcpClient(PhMcpEndpoint endpoint)
    : _impl(std::make_unique<Impl>()) {
  _impl->endpoint = std::move(endpoint);
}

PhMcpClient::~PhMcpClient() { close(); }

const PhMcpEndpoint &PhMcpClient::endpoint() const { return _impl->endpoint; }

bool PhMcpClient::connect(std::string &error) {
  std::lock_guard lock(_impl->mutex);
  if (_impl->open())
    return true;
  _impl->shut();

  const PhMcpEndpoint &endpoint = _impl->endpoint;
  std::unique_ptr<PhRpcTransport> transport;
  HttpTransport *http = nullptr;
  if (endpoint.transport == PhMcpEndpoint::Transport::Stdio) {
    if (endpoint.command.empty()) {
      error = "no command: say which program is the server";
      return false;
    }
    auto process = std::make_unique<ProcessTransport>();
    if (!process->start(endpoint, error))
      return false;
    _impl->process = process.get();
    transport = std::move(process);
  } else {
    if (endpoint.url.empty()) {
      error = "no address: say where the server is";
      return false;
    }
    auto made = std::make_unique<HttpTransport>(endpoint);
    http = made.get();
    transport = std::move(made);
  }

  auto peer = std::make_unique<PhJsonRpcPeer>(std::move(transport));
  peer->setMethod("ping", [](const Json &) { return Json::object(); });
  peer->setNotification(
      "notifications/tools/list_changed",
      [stale = _impl->toolsStale](const Json &) { stale->store(true); });
  peer->start();
  const auto hello = peer->call(
      "initialize",
      Json::object({{"protocolVersion", kProtocolVersion},
                    {"capabilities", Json::object()},
                    {"clientInfo", Json::object({{"name", "Phantom Studio"},
                                                 {"version", "1"}})}}),
      _impl->timeoutMs());
  if (!hello.ok) {
    error = "the server did not say hello: " + hello.errorMessage;
    peer->stop();
    _impl->process = nullptr;
    return false;
  }
  if (http)
    http->setProtocol(hello.result.value("protocolVersion", kProtocolVersion));
  peer->notify("notifications/initialized");
  _impl->serverName = hello.result["serverInfo"].value("name", "");
  _impl->peer = std::move(peer);
  _impl->toolsStale->store(true);
  return true;
}

bool PhMcpClient::connected() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->open();
}

void PhMcpClient::close() {
  std::lock_guard lock(_impl->mutex);
  _impl->shut();
}

std::string PhMcpClient::serverName() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->serverName;
}

std::vector<PhMcpTool> PhMcpClient::tools(std::string &error, bool refresh) {
  if (!connect(error))
    return {};
  std::lock_guard lock(_impl->mutex);
  if (!refresh && !_impl->toolsStale->load())
    return _impl->tools;
  std::vector<PhMcpTool> tools;
  Json cursor;
  do {
    Json params = Json::object();
    if (!cursor.isNull())
      params["cursor"] = cursor;
    const auto listed =
        _impl->peer->call("tools/list", params, _impl->timeoutMs());
    if (!listed.ok) {
      error = "could not list its tools: " + listed.errorMessage;
      return {};
    }
    for (const auto &tool : listed.result["tools"].elements())
      tools.push_back(toolFrom(tool));
    cursor =
        listed.result.has("nextCursor") ? listed.result["nextCursor"] : Json();
  } while (cursor.isString() && !cursor.asString().empty());
  _impl->tools = tools;
  _impl->toolsStale->store(false);
  return tools;
}

PhArchive PhMcpClient::call(const std::string &tool, const PhArchive &arguments,
                            std::string &error, std::stop_token stop) {
  if (!connect(error))
    return {};
  PhJsonRpcPeer *peer = nullptr;
  {
    std::lock_guard lock(_impl->mutex);
    peer = _impl->peer.get();
  }
  tCallStop = stop;
  const auto answer = peer->call(
      "tools/call",
      Json::object(
          {{"name", tool},
           {"arguments", arguments.isObject() ? arguments : Json::object()}}),
      _impl->timeoutMs(), stop);
  tCallStop = {};
  if (!answer.ok) {
    error = answer.errorMessage;
    std::lock_guard lock(_impl->mutex);
    // A program that ended is started again on the next call.
    if (_impl->peer.get() == peer && !_impl->open())
      _impl->shut();
    return {};
  }
  return answer.result;
}

PhArchive phMcpResultValue(const PhArchive &result) {
  if (result.has("structuredContent") && !result["structuredContent"].isNull())
    return result["structuredContent"];
  std::vector<Json> values;
  for (const auto &block : result["content"].elements()) {
    if (block.value("type", "") != "text")
      continue;
    const std::string text = block.value("text", "");
    bool ok = false;
    Json parsed = Json::fromJson(text, &ok);
    values.push_back(ok ? std::move(parsed) : Json(text));
  }
  if (values.empty())
    return {};
  if (values.size() == 1)
    return values.front();
  Json list = Json::array();
  for (auto &value : values)
    list.push(std::move(value));
  return list;
}

std::string phMcpResultText(const PhArchive &result) {
  std::string text;
  for (const auto &block : result["content"].elements())
    if (block.value("type", "") == "text")
      text += (text.empty() ? "" : "\n") + block.value("text", "");
  return text;
}
