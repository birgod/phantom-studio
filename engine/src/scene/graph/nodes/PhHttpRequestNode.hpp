#pragma once

#include "PhApi.hpp"
#include "PhAsyncGraphNode.hpp"
#include <memory>
#include <string>

// Performs an HTTP(S) request when its "trigger" input changes, asynchronously
// (the blocking request runs off the graph thread). Inputs: "trigger" (fires on
// change), "body" (POST payload). Outputs: "status" (int), "response" (body).
class PH_API PhHttpRequestNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  enum class Method { Get, Post };

  PhHttpRequestNode();
  ~PhHttpRequestNode() override;

  const std::string &url() const;
  void setUrl(const std::string &url);
  Method method() const;
  void setMethod(Method method);
  const std::string &contentType() const;
  void setContentType(const std::string &contentType);

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
