#pragma once

#include "PhApi.hpp"
#include "PhAsyncGraphNode.hpp"
#include "PhRef.hpp"
#include <memory>
#include <string>

class PhScriptResource;

class PH_API PhScriptNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScriptNode();
  ~PhScriptNode() override;

  const std::string &language() const;
  void setLanguage(const std::string &language);
  const std::string &script() const;
  void setScript(const std::string &script);
  PhSharedRef<PhScriptResource> scriptResource() const;
  void setScriptResource(PhSharedRef<PhScriptResource> resource);

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
  void onLoad() override;
  void onUnload() override;
};
