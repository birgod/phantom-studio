#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>
#include <string>

class PhOAuth2Resource;

// Performs an HTTP(S) request when executed. The blocking request runs off the
// graph thread. Inputs: "trigger" (exec), "body" (what POST, PUT and PATCH
// send), "url" (when not empty, instead of the property: a URL made per
// request), "headers" (a JSON object of more headers). Outputs: "status"
// (int), "response" (body), "done" and "failed" (exec).
class PH_API PhHttpRequestNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  enum class Method { Get, Post, Put, Patch, Delete };

  PhHttpRequestNode();
  ~PhHttpRequestNode() override;

  const std::string &url() const;
  void setUrl(const std::string &url);
  Method method() const;
  void setMethod(Method method);
  const std::string &contentType() const;
  void setContentType(const std::string &contentType);
  PhRef<PhOAuth2Resource> oauth() const;
  void setOAuth(PhRef<PhOAuth2Resource> oauth);

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
