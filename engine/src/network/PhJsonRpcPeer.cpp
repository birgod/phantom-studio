#include "network/PhJsonRpcPeer.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <unordered_map>

using Json = PhJsonRpcPeer::Json;

namespace {

Json makeError(const Json &id, int code, const std::string &message,
               const Json &data = Json()) {
  Json error = Json::object({{"code", code}, {"message", message}});
  if (!data.isNull()) {
    error["data"] = data;
  }
  return Json::object({{"jsonrpc", "2.0"}, {"id", id}, {"error", error}});
}

} // namespace

struct PhJsonRpcPeer::Impl {
  struct Pending {
    std::mutex mutex;
    std::condition_variable_any cv;
    bool done = false;
    CallResult result;
  };

  std::unique_ptr<PhRpcTransport> transport;
  std::jthread reader;
  std::atomic<bool> running{false};
  std::atomic<uint64_t> nextId{1};

  std::mutex handlersMutex;
  std::unordered_map<std::string, MethodHandler> methods;
  std::unordered_map<std::string, NotificationHandler> notifications;

  std::mutex pendingMutex;
  std::unordered_map<uint64_t, std::shared_ptr<Pending>> pending;

  void readLoop() {
    std::string message;
    while (transport->receive(message)) {
      std::string response = process(message);
      if (!response.empty()) {
        transport->send(response);
      }
    }
    failAllPending(kTransportError, "transport closed");
  }

  // Handle one inbound message and return the response to send back, or an
  // empty string when there is none (notifications and inbound responses).
  std::string process(const std::string &message) {
    bool ok = false;
    const Json j = Json::fromJson(message, &ok);
    if (!ok || !j.isObject()) {
      return makeError(nullptr, kParseError, "Parse error").toJson();
    }

    const bool hasMethod = j["method"].isString();
    const bool hasId = !j["id"].isNull();

    if (hasMethod) {
      const std::string method = j["method"].asString();
      const Json &params = j["params"];
      if (hasId) {
        return handleRequest(j["id"], method, params);
      }
      handleNotification(method, params);
      return {};
    }
    if (j.has("id")) {
      handleResponse(j);
    }
    return {};
  }

  std::string handleRequest(const Json &id, const std::string &method,
                            const Json &params) {
    MethodHandler handler;
    {
      std::lock_guard<std::mutex> lock(handlersMutex);
      auto it = methods.find(method);
      if (it != methods.end()) {
        handler = it->second;
      }
    }
    if (!handler) {
      return makeError(id, kMethodNotFound, "Method not found: " + method)
          .toJson();
    }
    try {
      Json result = handler(params);
      return Json::object({{"jsonrpc", "2.0"},
                           {"id", id},
                           {"result", std::move(result)}})
          .toJson();
    } catch (const Error &e) {
      return makeError(id, e.code, e.message, e.data).toJson();
    } catch (const std::exception &e) {
      return makeError(id, kInternalError, e.what()).toJson();
    }
  }

  void handleNotification(const std::string &method, const Json &params) {
    NotificationHandler handler;
    {
      std::lock_guard<std::mutex> lock(handlersMutex);
      auto it = notifications.find(method);
      if (it != notifications.end()) {
        handler = it->second;
      }
    }
    if (handler) {
      try {
        handler(params);
      } catch (...) {
        // Notifications carry no response; swallow handler errors.
      }
    }
  }

  void handleResponse(const Json &j) {
    if (!j["id"].isInt() || j["id"].asInt() < 0) {
      return;
    }
    const uint64_t id = j["id"].as<uint64_t>();
    std::shared_ptr<Pending> p;
    {
      std::lock_guard<std::mutex> lock(pendingMutex);
      auto it = pending.find(id);
      if (it == pending.end()) {
        return;
      }
      p = it->second;
      pending.erase(it);
    }
    {
      std::lock_guard<std::mutex> lock(p->mutex);
      if (j.has("error")) {
        const Json &error = j["error"];
        p->result.ok = false;
        p->result.errorCode = error.value("code", kInternalError);
        p->result.errorMessage = error.value("message", std::string());
        p->result.errorData = error["data"];
      } else {
        p->result.ok = true;
        p->result.result = j["result"];
      }
      p->done = true;
    }
    p->cv.notify_one();
  }

  void failAllPending(int code, const std::string &message) {
    std::unordered_map<uint64_t, std::shared_ptr<Pending>> snapshot;
    {
      std::lock_guard<std::mutex> lock(pendingMutex);
      snapshot.swap(pending);
    }
    for (auto &[id, p] : snapshot) {
      std::lock_guard<std::mutex> lock(p->mutex);
      p->result.ok = false;
      p->result.errorCode = code;
      p->result.errorMessage = message;
      p->done = true;
      p->cv.notify_one();
    }
  }
};

PhJsonRpcPeer::PhJsonRpcPeer() : _impl(std::make_unique<Impl>()) {}

PhJsonRpcPeer::PhJsonRpcPeer(std::unique_ptr<PhRpcTransport> transport)
    : _impl(std::make_unique<Impl>()) {
  _impl->transport = std::move(transport);
}

PhJsonRpcPeer::~PhJsonRpcPeer() { stop(); }

void PhJsonRpcPeer::setMethod(const std::string &name, MethodHandler handler) {
  std::lock_guard<std::mutex> lock(_impl->handlersMutex);
  _impl->methods[name] = std::move(handler);
}

void PhJsonRpcPeer::setNotification(const std::string &name,
                                    NotificationHandler handler) {
  std::lock_guard<std::mutex> lock(_impl->handlersMutex);
  _impl->notifications[name] = std::move(handler);
}

void PhJsonRpcPeer::start() {
  if (!_impl->transport) {
    return; // dispatch-only peer (e.g. HTTP); use handleMessage()
  }
  if (_impl->running.exchange(true)) {
    return;
  }
  _impl->reader = std::jthread([this] { _impl->readLoop(); });
}

void PhJsonRpcPeer::stop() {
  if (!_impl->running.exchange(false)) {
    return;
  }
  if (_impl->transport) {
    _impl->transport->close();
  }
  if (_impl->reader.joinable()) {
    _impl->reader.join();
  }
}

std::string PhJsonRpcPeer::handleMessage(const std::string &message) {
  return _impl->process(message);
}

void PhJsonRpcPeer::wait() {
  if (_impl->reader.joinable()) {
    _impl->reader.join();
  }
}

PhJsonRpcPeer::CallResult PhJsonRpcPeer::call(const std::string &method,
                                              const Json &params,
                                              int timeoutMs,
                                              std::stop_token stop) {
  if (!_impl->transport) {
    return {false, Json(), kTransportError, "no transport", Json()};
  }
  const uint64_t id = _impl->nextId++;
  Json request =
      Json::object({{"jsonrpc", "2.0"}, {"id", id}, {"method", method}});
  if (!params.isNull()) {
    request["params"] = params;
  }

  auto pending = std::make_shared<Impl::Pending>();
  {
    std::lock_guard<std::mutex> lock(_impl->pendingMutex);
    _impl->pending[id] = pending;
  }

  if (!_impl->transport->send(request.toJson())) {
    std::lock_guard<std::mutex> lock(_impl->pendingMutex);
    _impl->pending.erase(id);
    return {false, Json(), kTransportError, "send failed", Json()};
  }

  std::unique_lock<std::mutex> lock(pending->mutex);
  if (!pending->cv.wait_for(lock, stop, std::chrono::milliseconds(timeoutMs),
                            [&] { return pending->done; })) {
    lock.unlock();
    std::lock_guard<std::mutex> plock(_impl->pendingMutex);
    _impl->pending.erase(id);
    if (stop.stop_requested())
      return {false, Json(), kStopped, "stopped", Json()};
    return {false, Json(), kTimeout, "call timed out", Json()};
  }
  return pending->result;
}

void PhJsonRpcPeer::notify(const std::string &method, const Json &params) {
  if (!_impl->transport) {
    return;
  }
  Json request = Json::object({{"jsonrpc", "2.0"}, {"method", method}});
  if (!params.isNull()) {
    request["params"] = params;
  }
  _impl->transport->send(request.toJson());
}
