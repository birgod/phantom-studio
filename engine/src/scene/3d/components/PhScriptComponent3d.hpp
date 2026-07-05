#pragma once

#include "PhApi.hpp"
#include "PhComponent3d.hpp"
#include "PhRef.hpp"
#include "PhVariant.hpp"
#include <memory>
#include <string>

class PhScriptResource;

class PH_API PhScriptComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
  bool executeWithDelta(double deltaTime);

public:
  PhScriptComponent3d();
  ~PhScriptComponent3d() override;

  PhScriptComponent3d(const PhScriptComponent3d &) = delete;
  PhScriptComponent3d &operator=(const PhScriptComponent3d &) = delete;
  PhScriptComponent3d(PhScriptComponent3d &&) = delete;
  PhScriptComponent3d &operator=(PhScriptComponent3d &&) = delete;

  const std::string &language() const;
  void setLanguage(const std::string &language);
  const std::string &script() const;
  void setScript(const std::string &script);
  PhSharedRef<PhScriptResource> scriptResource() const;
  void setScriptResource(PhSharedRef<PhScriptResource> resource);

  bool runOnStart() const;
  void setRunOnStart(bool run);
  bool runOnUpdate() const;
  void setRunOnUpdate(bool run);

  bool lastSuccess() const;
  const PhVariant &lastValue() const;
  const std::string &lastOutput() const;
  const std::string &lastError() const;
  const std::string &lastDiagnostic() const;

  bool execute();

protected:
  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onUpdate(double deltaTime) override;
};
