#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhRef.hpp"
#include "PhVariant.hpp"
#include <memory>
#include <string>

class PhScriptResource;

class PH_API PhScriptComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
  bool executeWithDelta(double deltaTime);

public:
  PhScriptComponent2d();
  ~PhScriptComponent2d() override;

  PhScriptComponent2d(const PhScriptComponent2d &) = delete;
  PhScriptComponent2d &operator=(const PhScriptComponent2d &) = delete;
  PhScriptComponent2d(PhScriptComponent2d &&) = delete;
  PhScriptComponent2d &operator=(PhScriptComponent2d &&) = delete;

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
