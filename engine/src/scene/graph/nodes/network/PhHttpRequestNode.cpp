#include "scene/graph/nodes/network/PhHttpRequestNode.hpp"

#include "network/PhHttpClient.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <cstdint>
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
  // Authoring properties (graph thread).
  std::string url = "http://127.0.0.1:8080/";
  Method method = Method::Get;
  std::string contentType = "application/json";

  // Snapshot taken in prepareJob(), consumed by runJob() on the worker.
  std::string jobUrl;
  Method jobMethod = Method::Get;
  std::string jobBody;
  std::string jobContentType;

  // Result written by runJob(), moved to published fields in publishResult().
  int resultStatus = 0;
  std::string resultBody;

  // Published outputs (graph thread), emitted every tick.
  int status = 0;
  std::string response;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhHttpRequestNode::PhHttpRequestNode() : _impl(std::make_unique<Impl>()) {
  setName("HTTP Request");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("body", "string");
  addInput("url", "string");
  addOutput("status", "number");
  addOutput("response", "string");
  addExecOutput("done");
  addExecOutput("failed");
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

void PhHttpRequestNode::onAsyncReset() {
  _impl->status = 0;
  _impl->response.clear();
}

bool PhHttpRequestNode::prepareJob() {
  auto ins = getInputs();
  const PhVariant triggerValue = ins.size() > 0 ? ins[0]->value() : PhVariant();
  if (!detectTrigger(triggerValue))
    return false;

  // Snapshot inputs/properties for the worker thread. A URL on the input, made
  // per request (Format Text), stands in for the property's.
  const PhVariant urlValue = ins.size() > 2 ? ins[2]->value() : PhVariant();
  const std::string url =
      urlValue.isString() ? urlValue.toString() : std::string();
  _impl->jobUrl = url.empty() ? _impl->url : url;
  _impl->jobMethod = _impl->method;
  _impl->jobContentType = _impl->contentType;
  _impl->jobBody = ins.size() > 1 ? ins[1]->value().toString() : "";
  return true;
}

void PhHttpRequestNode::runJob() {
  const auto [base, path] = splitUrl(_impl->jobUrl);
  PhHttpClient client(base);
  client.setConnectionTimeout(5);
  client.setReadTimeout(10);
  const PhHttpClient::Response result =
      _impl->jobMethod == Method::Post
          ? client.post(path, _impl->jobBody, _impl->jobContentType)
          : client.get(path);
  _impl->resultStatus = result.status;
  _impl->resultBody = result.body;
}

void PhHttpRequestNode::publishResult() {
  _impl->status = _impl->resultStatus;
  _impl->response = _impl->resultBody;
  ++_impl->donePulse;
  if (_impl->status < 200 || _impl->status >= 300)
    ++_impl->failedPulse;
}

void PhHttpRequestNode::onProcessTick() {
  auto outs = getOutputs();
  if (outs.size() > 0)
    outs[0]->setValue(PhVariant(_impl->status));
  if (outs.size() > 1)
    outs[1]->setValue(PhVariant(_impl->response));
  if (outs.size() > 2 && _impl->donePulse > 0)
    outs[2]->setValue(_impl->donePulse);
  if (outs.size() > 3 && _impl->failedPulse > 0)
    outs[3]->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhHttpRequestNode>("HttpRequestNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhAsyncGraphNode>()
      .type_meta(PhMeta::Category, "Network")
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
      .meta(PhMeta::Enum, "HttpMethod")
      .property(
          "contentType",
          [](const PhHttpRequestNode &n) { return n.contentType(); },
          [](PhHttpRequestNode &n, const std::string &v) {
            n.setContentType(v);
          });
}
