#include "PhHttpRequestNode.hpp"
#include "PhGraphPort.hpp"
#include "PhHttpClient.hpp"
#include "PhReflection.hpp"
#include <chrono>
#include <cstdint>
#include <future>
#include <string>
#include <utility>

namespace {

// Split "http://host:port/path?query" into base ("http://host:port") and path.
std::pair<std::string, std::string> splitUrl(const std::string &url) {
  const size_t schemeEnd = url.find("://");
  if (schemeEnd == std::string::npos) {
    return {url, "/"};
  }
  const size_t pathStart = url.find('/', schemeEnd + 3);
  if (pathStart == std::string::npos) {
    return {url, "/"};
  }
  return {url.substr(0, pathStart), url.substr(pathStart)};
}

} // namespace

struct PhHttpRequestNode::Impl {
  std::string url = "http://127.0.0.1:8080/";
  Method method = Method::Get;
  std::string contentType = "application/json";

  std::string lastTrigger;
  bool hasTrigger = false;

  std::future<PhHttpClient::Response> pending;
  int status = 0;
  std::string response;
};

PhHttpRequestNode::PhHttpRequestNode() : _impl(std::make_unique<Impl>()) {
  setName("HTTP Request");
  addInput("trigger", "any");
  addInput("body", "string");
  addOutput("status", "number");
  addOutput("response", "string");
}

PhHttpRequestNode::~PhHttpRequestNode() = default;

const std::string &PhHttpRequestNode::url() const { return _impl->url; }
void PhHttpRequestNode::setUrl(const std::string &url) {
  if (_impl->url == url) {
    return;
  }
  _impl->url = url;
  notifyPropertyChanged("url");
}

PhHttpRequestNode::Method PhHttpRequestNode::method() const {
  return _impl->method;
}
void PhHttpRequestNode::setMethod(Method method) {
  if (_impl->method == method) {
    return;
  }
  _impl->method = method;
  notifyPropertyChanged("method");
}

const std::string &PhHttpRequestNode::contentType() const {
  return _impl->contentType;
}
void PhHttpRequestNode::setContentType(const std::string &contentType) {
  if (_impl->contentType == contentType) {
    return;
  }
  _impl->contentType = contentType;
  notifyPropertyChanged("contentType");
}

void PhHttpRequestNode::onStart() {
  _impl->hasTrigger = false;
  _impl->lastTrigger.clear();
  _impl->status = 0;
  _impl->response.clear();
  _impl->pending = {};
}

void PhHttpRequestNode::onStop() {
  if (_impl->pending.valid()) {
    _impl->pending.wait();
  }
  _impl->pending = {};
}

void PhHttpRequestNode::process() {
  // Collect a completed request.
  if (_impl->pending.valid() &&
      _impl->pending.wait_for(std::chrono::seconds(0)) ==
          std::future_status::ready) {
    const auto result = _impl->pending.get();
    _impl->status = result.status;
    _impl->response = result.body;
  }

  auto ins = getInputs();
  const PhVariant triggerValue = ins.size() > 0 ? ins[0]->value() : PhVariant();
  const std::string body = ins.size() > 1 ? ins[1]->value().toString() : "";

  // Fire on a change of the trigger input (skipping the initial empty value),
  // and only when no request is in flight.
  bool fire = false;
  if (triggerValue.isValid()) {
    const std::string trigger = triggerValue.toString();
    if (!_impl->hasTrigger || trigger != _impl->lastTrigger) {
      fire = _impl->hasTrigger || !trigger.empty();
      _impl->lastTrigger = trigger;
      _impl->hasTrigger = true;
    }
  }

  if (fire && !_impl->pending.valid()) {
    const std::string url = _impl->url;
    const Method method = _impl->method;
    const std::string contentType = _impl->contentType;
    _impl->pending =
        std::async(std::launch::async,
                   [url, method, body, contentType]() -> PhHttpClient::Response {
                     const auto [base, path] = splitUrl(url);
                     PhHttpClient client(base);
                     client.setConnectionTimeout(5);
                     client.setReadTimeout(10);
                     if (method == Method::Post) {
                       return client.post(path, body, contentType);
                     }
                     return client.get(path);
                   });
  }

  auto outs = getOutputs();
  if (outs.size() > 0) {
    outs[0]->setValue(PhVariant(_impl->status));
  }
  if (outs.size() > 1) {
    outs[1]->setValue(PhVariant(_impl->response));
  }
}

PH_REGISTRATION {
  PhType<PhHttpRequestNode>("PhHttpRequestNode")
      .constructor<>()
      .base_class<PhGraphNode>()
      .begin_enum<PhHttpRequestNode::Method>("HttpMethod")
      .value("GET", PhHttpRequestNode::Method::Get)
      .value("POST", PhHttpRequestNode::Method::Post)
      .end_enum()
      .property(
          "url", [](const PhHttpRequestNode &n) { return n.url(); },
          [](PhHttpRequestNode &n, const std::string &v) { n.setUrl(v); })
      .property(
          "method",
          [](const PhHttpRequestNode &n) {
            return static_cast<int>(n.method());
          },
          [](PhHttpRequestNode &n, int v) {
            n.setMethod(static_cast<PhHttpRequestNode::Method>(v));
          })
      .property_meta("enum", "HttpMethod")
      .property(
          "contentType",
          [](const PhHttpRequestNode &n) { return n.contentType(); },
          [](PhHttpRequestNode &n, const std::string &v) {
            n.setContentType(v);
          });
}
