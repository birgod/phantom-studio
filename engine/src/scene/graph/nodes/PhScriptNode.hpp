#pragma once

#include "PhApi.hpp"
#include "PhAsyncGraphNode.hpp"
#include <memory>
#include <string>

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

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
