#pragma once

#include "PhApi.hpp"
#include "PhRpcTransport.hpp"
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>

// A bidirectional JSON-RPC 2.0 endpoint over a transport. Acts as both client
// (call/notify) and server (registered method/notification handlers) at once,
// with id-correlated responses. Transport-agnostic: the substrate for MCP/LSP
// style tooling on top of stdio, HTTP, or WebSocket.
class PH_API PhJsonRpcPeer {
public:
  using Json = nlohmann::json;

  // Thrown by a method handler to return a JSON-RPC error.
  struct Error {
    int code;
    std::string message;
    Json data;
  };

  using MethodHandler = std::function<Json(const Json &params)>;
  using NotificationHandler = std::function<void(const Json &params)>;

  struct CallResult {
    bool ok = false;
    Json result;
    int errorCode = 0;
    std::string errorMessage;
    Json errorData;
  };

  // Standard JSON-RPC error codes.
  static constexpr int kParseError = -32700;
  static constexpr int kInvalidRequest = -32600;
  static constexpr int kMethodNotFound = -32601;
  static constexpr int kInvalidParams = -32602;
  static constexpr int kInternalError = -32603;
  static constexpr int kTransportError = -32000;
  static constexpr int kTimeout = -32001;

  explicit PhJsonRpcPeer(std::unique_ptr<PhRpcTransport> transport);
  ~PhJsonRpcPeer();

  PhJsonRpcPeer(const PhJsonRpcPeer &) = delete;
  PhJsonRpcPeer &operator=(const PhJsonRpcPeer &) = delete;

  // Register handlers before start().
  void setMethod(const std::string &name, MethodHandler handler);
  void setNotification(const std::string &name, NotificationHandler handler);

  void start(); // begin the reader loop on a background thread
  void stop();

  CallResult call(const std::string &method, const Json &params = Json(),
                  int timeoutMs = 5000);
  void notify(const std::string &method, const Json &params = Json());

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
