#include "scene/graph/nodes/network/PhHttpServerNode.hpp"

#include "network/PhEndpoint.hpp"
#include "network/PhHttpRouter.hpp"
#include "network/PhIpAddress.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <cstdint>
#include <mutex>
#include <string>

struct PhHttpServerNode::Impl {
  int port = 8080;
  std::string path = "/";
  int status = 200;
  std::string contentType = "text/plain";
  std::string responseBody;

  PhHttpRouter::Route route = 0;
  std::string error;

  std::mutex mutex;
  std::string requestBody;
  std::string requestPath;
  std::string requestMethod;
  std::string effectiveResponse; // current reply body (set by the graph)

  void handle(const PhHttpServer::Request &req, PhHttpServer::Reply &reply) {
    std::string body;
    int replyStatus;
    std::string replyType;
    {
      std::lock_guard<std::mutex> lock(mutex);
      requestBody = req.body;
      requestPath = req.path;
      requestMethod = req.method;
      body = effectiveResponse;
      replyStatus = status;
      replyType = contentType;
    }
    reply.set(replyStatus, std::move(body), std::move(replyType));
  }
};

PhHttpServerNode::PhHttpServerNode() : _impl(std::make_unique<Impl>()) {
  setName("HTTP Server");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("response", "string");
  addOutput("request", "string");
  addOutput("path", "string");
  addOutput("method", "string");
  addOutput("error", "string");
}

PhHttpServerNode::~PhHttpServerNode() { onStop(); }

int PhHttpServerNode::port() const { return _impl->port; }
void PhHttpServerNode::setPort(int port) {
  if (_impl->port == port) {
    return;
  }
  _impl->port = port;
  notifyPropertyChanged("port");
}

const std::string &PhHttpServerNode::path() const { return _impl->path; }
void PhHttpServerNode::setPath(const std::string &path) {
  if (_impl->path == path) {
    return;
  }
  _impl->path = path;
  notifyPropertyChanged("path");
}

int PhHttpServerNode::status() const { return _impl->status; }
void PhHttpServerNode::setStatus(int status) {
  if (_impl->status == status) {
    return;
  }
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->status = status;
  notifyPropertyChanged("status");
}

const std::string &PhHttpServerNode::contentType() const {
  return _impl->contentType;
}
void PhHttpServerNode::setContentType(const std::string &contentType) {
  if (_impl->contentType == contentType) {
    return;
  }
  std::lock_guard<std::mutex> lock(_impl->mutex);
  _impl->contentType = contentType;
  notifyPropertyChanged("contentType");
}

const std::string &PhHttpServerNode::responseBody() const {
  return _impl->responseBody;
}
void PhHttpServerNode::setResponseBody(const std::string &body) {
  if (_impl->responseBody == body) {
    return;
  }
  _impl->responseBody = body;
  notifyPropertyChanged("responseBody");
}

void PhHttpServerNode::onStart() {
  onStop();
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->requestBody.clear();
    _impl->requestPath.clear();
    _impl->requestMethod.clear();
    _impl->effectiveResponse = _impl->responseBody;
  }
  _impl->error.clear();
  _impl->route = PhHttpRouter::shared().add(
      PhEndpoint(PhIpAddress::any(), static_cast<uint16_t>(_impl->port)),
      _impl->path, {"GET", "POST", "PUT", "DELETE"},
      [impl = _impl.get()](const PhHttpServer::Request &req,
                           PhHttpServer::Reply &reply) {
        impl->handle(req, reply);
      },
      _impl->error);
}

void PhHttpServerNode::onStop() {
  if (_impl->route == 0)
    return;
  PhHttpRouter::shared().remove(_impl->route);
  _impl->route = 0;
}

void PhHttpServerNode::process() {
  auto ins = getInputs();
  const std::string override =
      ins.size() > 0 ? ins[0]->value().toString() : std::string();

  std::string body;
  std::string path;
  std::string method;
  {
    std::lock_guard<std::mutex> lock(_impl->mutex);
    _impl->effectiveResponse =
        override.empty() ? _impl->responseBody : override;
    body = _impl->requestBody;
    path = _impl->requestPath;
    method = _impl->requestMethod;
  }

  auto outs = getOutputs();
  if (outs.size() > 0) {
    outs[0]->setValue(PhVariant(body));
  }
  if (outs.size() > 1) {
    outs[1]->setValue(PhVariant(path));
  }
  if (outs.size() > 2) {
    outs[2]->setValue(PhVariant(method));
  }
  if (outs.size() > 3) {
    outs[3]->setValue(PhVariant(_impl->error));
  }
}

PH_REGISTRATION {
  PhType<PhHttpServerNode>("HttpServerNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta(PhMeta::LiveOnly, true)
      .property(
          "port", [](const PhHttpServerNode &n) { return n.port(); },
          [](PhHttpServerNode &n, int v) { n.setPort(v); })
      .property(
          "path", [](const PhHttpServerNode &n) { return n.path(); },
          [](PhHttpServerNode &n, const std::string &v) { n.setPath(v); })
      .property(
          "status", [](const PhHttpServerNode &n) { return n.status(); },
          [](PhHttpServerNode &n, int v) { n.setStatus(v); })
      .property(
          "contentType",
          [](const PhHttpServerNode &n) { return n.contentType(); },
          [](PhHttpServerNode &n, const std::string &v) {
            n.setContentType(v);
          })
      .property(
          "responseBody",
          [](const PhHttpServerNode &n) { return n.responseBody(); },
          [](PhHttpServerNode &n, const std::string &v) {
            n.setResponseBody(v);
          });
}
