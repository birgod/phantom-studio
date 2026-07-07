#pragma once

#include "PhApi.hpp"
#include "PhAsyncGraphNode.hpp"
#include "PhRef.hpp"
#include "PhScriptTypes.hpp"
#include "PhVariant.hpp"
#include <memory>
#include <string>

class PhScriptResource;

class PH_API PhScriptNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
  void notifyResultProperties();

public:
  PhScriptNode();
  ~PhScriptNode() override;

  const std::string &language() const;
  void setLanguage(const std::string &language);
  const std::string &script() const;
  void setScript(const std::string &script);
  PhSharedRef<PhScriptResource> scriptResource() const;
  void setScriptResource(PhSharedRef<PhScriptResource> resource);
  bool lastSuccess() const;
  const PhScriptResult &lastResult() const;
  const PhVariant &lastValue() const;
  const std::string &lastOutput() const;
  const std::string &lastError() const;
  const std::string &lastDiagnostic() const;
  PhScriptResult run();
  PhScriptResult runWithContext(const PhScriptContext &context);
  PhScriptResult runString(const std::string &script,
                           const std::string &language = "");
  PhScriptResult runStringWithContext(const std::string &script,
                                      const std::string &language,
                                      const PhScriptContext &context);
  bool execute();

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
  void onLoad() override;
  void onUnload() override;
};
