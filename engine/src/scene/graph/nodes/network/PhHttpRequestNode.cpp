#include "scene/graph/nodes/network/PhHttpRequestNode.hpp"

#include "network/PhHttpClient.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/network/PhOAuth2Resource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphValue.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <utility>

namespace {

bool worthAskingAgain(int status) {
  return status == 0 || status == 408 || status == 425 || status == 429 ||
         status >= 500;
}

} // namespace

struct PhHttpRequestNode::Impl {
  // Authoring properties (graph thread).
  std::string url = "http://127.0.0.1:8080/";
  Method method = Method::Get;
  std::string contentType = "application/json";
  std::string body;
  std::map<std::string, std::string> headers;
  int timeout = 30;
  PhRef<PhOAuth2Resource> oauth;

  // Snapshot taken in prepareJob(), consumed by runJob() on the worker.
  std::string jobUrl;
  Method jobMethod = Method::Get;
  std::string jobBody;
  std::string jobContentType;
  PhHttpClient::Headers jobHeaders;
  int jobTimeout = 30;
  std::shared_ptr<PhOAuth2Resource> jobOAuth;

  // Result written by runJob(), moved to published fields in publishResult().
  int resultStatus = 0;
  std::string resultBody;
  PhVariant resultJson;

  // Published outputs (graph thread), emitted every tick.
  int status = 0;
  std::string response;
  PhVariant json;
  uint64_t donePulse = 0;
  uint64_t failedPulse = 0;
};

PhHttpRequestNode::PhHttpRequestNode() : _impl(std::make_unique<Impl>()) {
  setName("HTTP Request");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("body", "string");
  addInput("url", "string");
  addInput("headers", "json");
  addOutput("status", "number");
  addOutput("response", "string");
  addOutput("json", "json");
  addExecOutput("done");
  addExecOutput("failed");
}

PhHttpRequestNode::~PhHttpRequestNode() { onStop(); }

void PhHttpRequestNode::syncTexts() {
  std::vector<std::string_view> texts = {_impl->url, _impl->body};
  for (const auto &[name, value] : _impl->headers)
    texts.push_back(value);
  syncHoles(texts);
}

const std::string &PhHttpRequestNode::url() const { return _impl->url; }
void PhHttpRequestNode::setUrl(const std::string &url) {
  if (_impl->url == url) {
    return;
  }
  _impl->url = url;
  syncTexts();
  notifyPropertyChanged("url");
}

const std::string &PhHttpRequestNode::body() const { return _impl->body; }
void PhHttpRequestNode::setBody(const std::string &body) {
  if (_impl->body == body)
    return;
  _impl->body = body;
  syncTexts();
  notifyPropertyChanged("body");
}

const std::map<std::string, std::string> &PhHttpRequestNode::headers() const {
  return _impl->headers;
}
void PhHttpRequestNode::setHeaders(
    const std::map<std::string, std::string> &headers) {
  if (_impl->headers == headers)
    return;
  _impl->headers = headers;
  syncTexts();
  notifyPropertyChanged("headers");
}

int PhHttpRequestNode::timeout() const { return _impl->timeout; }
void PhHttpRequestNode::setTimeout(int seconds) {
  seconds = std::clamp(seconds, 1, 3600);
  if (_impl->timeout == seconds)
    return;
  _impl->timeout = seconds;
  notifyPropertyChanged("timeout");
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
  _impl->json = PhVariant();
}

bool PhHttpRequestNode::prepareJob() {
  if (!detectTrigger(findInput("trigger")->value()))
    return false;

  _impl->jobUrl = textOr("url", _impl->url, PhTextEncoding::Url);
  _impl->jobMethod = _impl->method;
  _impl->jobContentType = _impl->contentType;
  const std::string &type = _impl->contentType;
  _impl->jobBody = textOr(
      "body", _impl->body,
      type.find("json") != std::string::npos         ? PhTextEncoding::Json
      : type.find("urlencoded") != std::string::npos ? PhTextEncoding::Url
                                                     : PhTextEncoding::None);
  _impl->jobHeaders.clear();
  for (const auto &[name, value] : _impl->headers)
    _impl->jobHeaders.emplace_back(name, filled(value));
  const auto more = phValueAt(findInput("headers")->value(), "");
  if (more) {
    const PhArchive object = phValueToArchive(
        more->isString()
            ? phValueFromJson(more->toString()).value_or(PhVariant())
            : *more);
    if (object.isObject())
      for (const auto &[name, value] : object.members())
        _impl->jobHeaders.emplace_back(name, phValueText(value.toVariant()));
  }
  _impl->jobTimeout = _impl->timeout;
  _impl->jobOAuth = _impl->oauth.shared();
  return true;
}

PhRequestOutcome PhHttpRequestNode::runRequest() {
  _impl->resultJson = PhVariant();
  const auto [base, path] = phSplitUrl(_impl->jobUrl);
  PhHttpClient client(base);
  client.setConnectionTimeout(5);
  client.setReadTimeout(_impl->jobTimeout);
  client.setStopToken(stopToken());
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
      return PhRequestOutcome::Failed;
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
  _impl->resultBody = result.status == 0 ? result.error : result.body;
  if (const size_t start = result.body.find_first_not_of(" \t\r\n");
      start != std::string::npos &&
      (result.body[start] == '{' || result.body[start] == '[' ||
       result.header("Content-Type").find("json") != std::string::npos))
    _impl->resultJson = phValueFromJson(result.body).value_or(PhVariant());
  if (result.ok())
    return PhRequestOutcome::Done;
  if (!worthAskingAgain(result.status))
    return PhRequestOutcome::Failed;
  askAgainAfter(std::strtof(result.header("Retry-After").c_str(), nullptr));
  return PhRequestOutcome::TryAgain;
}

std::string PhHttpRequestNode::failureMessage() const {
  // The start of what the server said: an error page is long.
  constexpr size_t kShown = 300;
  std::string said = _impl->response.substr(0, kShown);
  return _impl->status == 0 ? "no answer (" + said + ")"
                            : "HTTP " + std::to_string(_impl->status) +
                                  (said.empty() ? "" : ": " + said);
}

void PhHttpRequestNode::publishResult() {
  _impl->status = _impl->resultStatus;
  _impl->response = std::move(_impl->resultBody);
  _impl->json = std::move(_impl->resultJson);
  if (_impl->status < 200 || _impl->status >= 300)
    ++_impl->failedPulse;
  else
    ++_impl->donePulse;
}

void PhHttpRequestNode::onProcessTick() {
  findOutput("status")->setValue(PhVariant(_impl->status));
  findOutput("response")->setValue(PhVariant(_impl->response));
  findOutput("json")->setValue(_impl->json);
  if (_impl->donePulse > 0)
    findOutput("done")->setValue(_impl->donePulse);
  if (_impl->failedPulse > 0)
    findOutput("failed")->setValue(_impl->failedPulse);
}

PH_REGISTRATION {
  PhType<PhHttpRequestNode>("HttpRequestNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhRequestGraphNode>()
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
      .meta(PhMeta::TextTemplate, true)
      .meta(PhMeta::Description,
            "Where to send it. {{name}} is a value from an input of that "
            "name, percent-encoded (as it is when the URL starts with it).")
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
      .property(
          "headers", [](const PhHttpRequestNode &n) { return n.headers(); },
          [](PhHttpRequestNode &n,
             const std::map<std::string, std::string> &v) { n.setHeaders(v); })
      .meta(PhMeta::TextTemplate, true)
      .meta(PhMeta::Description,
            "Headers to send; a value may have {{name}} in it. Saved with the "
            "project: a secret goes in an OAuth2 asset, not here.")
      .property(
          "body", [](const PhHttpRequestNode &n) { return n.body(); },
          [](PhHttpRequestNode &n, const std::string &v) { n.setBody(v); })
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::TextTemplate, true)
      .meta(PhMeta::Description,
            "What POST, PUT and PATCH send, unless the body input has any. In "
            "a JSON body {{order}} is a JSON value, and inside quotes its "
            "text: {\"order\": {{order}}, \"note\": \"for {{order.name}}\"}.")
      .property("timeout", &PhHttpRequestNode::timeout,
                &PhHttpRequestNode::setTimeout)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 3600)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long it waits for an answer before it counts as none.")
      .property("oauth", &PhHttpRequestNode::oauth,
                &PhHttpRequestNode::setOAuth)
      .meta(PhMeta::Description,
            "An OAuth2 asset whose token goes with the request "
            "(Authorization: Bearer). A 401 asks it for a new one once; with "
            "no token to give, the request is not sent and response says "
            "why.");
}
