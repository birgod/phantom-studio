#include "scene/graph/nodes/network/PhHttpRequestNode.hpp"

#include "network/PhHttpClient.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/network/PhOAuth2Resource.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <cstdint>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

namespace {

// {"X-Key": "v", "X-Count": 3} -> its pairs; anything else, none.
PhHttpClient::Headers headersOf(const std::string &json) {
  PhHttpClient::Headers headers;
  if (json.empty())
    return headers;
  const auto parsed = nlohmann::json::parse(json, nullptr, false);
  if (!parsed.is_object())
    return headers;
  for (const auto &[name, value] : parsed.items())
    headers.emplace_back(name, value.is_string() ? value.get<std::string>()
                                                 : value.dump());
  return headers;
}

} // namespace

struct PhHttpRequestNode::Impl {
  // Authoring properties (graph thread).
  std::string url = "http://127.0.0.1:8080/";
  Method method = Method::Get;
  std::string contentType = "application/json";
  PhRef<PhOAuth2Resource> oauth;

  // Snapshot taken in prepareJob(), consumed by runJob() on the worker.
  std::string jobUrl;
  Method jobMethod = Method::Get;
  std::string jobBody;
  std::string jobContentType;
  PhHttpClient::Headers jobHeaders;
  std::shared_ptr<PhOAuth2Resource> jobOAuth;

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
  addInput("headers", "string");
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

PhRef<PhOAuth2Resource> PhHttpRequestNode::oauth() const {
  return _impl->oauth.shared();
}
void PhHttpRequestNode::setOAuth(PhRef<PhOAuth2Resource> oauth) {
  if (_impl->oauth.shared() == oauth.shared())
    return;
  _impl->oauth = oauth.shared();
  notifyPropertyChanged("oauth");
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
  // An input nothing is wired to holds no value, which toString() writes as
  // a word.
  const auto textOn = [&](size_t i) {
    const PhVariant value = ins.size() > i ? ins[i]->value() : PhVariant();
    return value.isString() ? value.toString() : std::string();
  };
  _impl->jobBody = textOn(1);
  _impl->jobHeaders = headersOf(textOn(3));
  _impl->jobOAuth = _impl->oauth.shared();
  return true;
}

void PhHttpRequestNode::runJob() {
  const auto [base, path] = phSplitUrl(_impl->jobUrl);
  PhHttpClient client(base);
  client.setConnectionTimeout(5);
  client.setReadTimeout(10);
  const auto &body = _impl->jobBody;
  const auto &type = _impl->jobContentType;
  const auto send = [&](const std::string &token) {
    PhHttpClient::Headers headers = _impl->jobHeaders;
    if (!token.empty())
      headers.emplace_back("Authorization", "Bearer " + token);
    PhHttpClient::Response result;
    switch (_impl->jobMethod) {
    case Method::Get:
      result = client.get(path, headers);
      break;
    case Method::Post:
      result = client.post(path, body, type, headers);
      break;
    case Method::Put:
      result = client.put(path, body, type, headers);
      break;
    case Method::Patch:
      result = client.patch(path, body, type, headers);
      break;
    case Method::Delete:
      result = client.del(path, headers);
      break;
    }
    return result;
  };

  PhHttpClient::Response result;
  if (const auto &oauth = _impl->jobOAuth) {
    const PhOAuth2Result token = oauth->accessToken();
    if (!token.ok) {
      // Not sent: what the OAuth2 asset says is the response.
      _impl->resultStatus = 0;
      _impl->resultBody = token.error;
      return;
    }
    result = send(token.token.accessToken);
    if (result.status == 401) {
      // It may have ended early or been revoked: once more with a new one.
      oauth->invalidate(token.token.accessToken);
      const PhOAuth2Result again = oauth->accessToken();
      if (again.ok && again.token.accessToken != token.token.accessToken)
        result = send(again.token.accessToken);
    }
  } else {
    result = send({});
  }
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
      .value("PUT", PhHttpRequestNode::Method::Put)
      .value("PATCH", PhHttpRequestNode::Method::Patch)
      .value("DELETE", PhHttpRequestNode::Method::Delete)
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
          })
      .property("oauth", &PhHttpRequestNode::oauth,
                &PhHttpRequestNode::setOAuth)
      .meta(PhMeta::Description,
            "An OAuth2 asset whose token goes with the request "
            "(Authorization: Bearer). A 401 asks it for a new one once; with "
            "no token to give, the request is not sent and response says "
            "why.");
}
