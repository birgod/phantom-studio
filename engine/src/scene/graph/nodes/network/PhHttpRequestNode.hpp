#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhRequestGraphNode.hpp"

#include <map>
#include <memory>
#include <string>

class PhOAuth2Resource;

// Performs an HTTP(S) request when executed. The blocking request runs off the
// graph thread. `url`, `headers` and `body` may have holes ({{order.id}}),
// each an input of its name; a value is written as the place needs it --
// percent-encoded in the URL, a JSON value in a JSON body. Inputs: "trigger"
// (exec); "body" and "url", each in place of its property while it has any;
// "headers" (an object of more headers). Outputs: "status" (0 with no
// answer), "response" (the body as text), "json" (the body's value, when it
// is JSON), "done" and "failed" (exec).
class PH_API PhHttpRequestNode : public PhRequestGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  enum class Method { Get, Post, Put, Patch, Delete };

  PhHttpRequestNode();
  ~PhHttpRequestNode() override;

  const std::string &url() const;
  void setUrl(const std::string &url);
  const std::string &body() const;
  void setBody(const std::string &body);
  const std::map<std::string, std::string> &headers() const;
  void setHeaders(const std::map<std::string, std::string> &headers);
  Method method() const;
  void setMethod(Method method);
  const std::string &contentType() const;
  void setContentType(const std::string &contentType);
  PhRef<PhOAuth2Resource> oauth() const;
  void setOAuth(PhRef<PhOAuth2Resource> oauth);
  // Seconds without a byte of the answer before it counts as none.
  int timeout() const;
  void setTimeout(int seconds);

  std::string failureMessage() const override;

protected:
  bool prepareJob() override;
  PhRequestOutcome runRequest() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;

private:
  void syncTexts();
};
