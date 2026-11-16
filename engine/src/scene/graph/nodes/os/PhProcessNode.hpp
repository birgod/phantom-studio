#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>
#include <string>

class PH_API PhProcessNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhProcessNode();
  ~PhProcessNode() override;

  const std::string &program() const;
  void setProgram(const std::string &program);
  const std::string &arguments() const;
  void setArguments(const std::string &arguments);
  const std::string &workingDirectory() const;
  void setWorkingDirectory(const std::string &workingDirectory);
  const std::string &environment() const;
  void setEnvironment(const std::string &environment);
  double timeoutSeconds() const;
  void setTimeoutSeconds(double timeoutSeconds);
  int maxOutputBytes() const;
  void setMaxOutputBytes(int maxOutputBytes);

protected:
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
