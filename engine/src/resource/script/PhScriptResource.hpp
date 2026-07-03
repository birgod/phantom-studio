#pragma once

#include "PhApi.hpp"
#include "PhResource.hpp"
#include "PhScriptTypes.hpp"
#include <cstdint>
#include <string>

class PH_API PhScriptResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScriptResource();
  ~PhScriptResource() override;

  PhScriptResource(const PhScriptResource &) = delete;
  PhScriptResource &operator=(const PhScriptResource &) = delete;
  PhScriptResource(PhScriptResource &&) = delete;
  PhScriptResource &operator=(PhScriptResource &&) = delete;

  const std::string &language() const;
  void setLanguage(const std::string &language);

  const std::string &sourcePath() const;
  void setSourcePath(const std::string &path);

  const std::string &code() const;
  void setCode(const std::string &code);
  bool empty() const;

  bool loadSource(const std::string &path) override;
  bool saveSource(const std::string &path = std::string());
  PhScriptResult run() const;
  PhScriptResult runWithContext(const PhScriptContext &context) const;
  PhScriptCompletionResult complete(int64_t cursor = -1) const;

  static std::string inferLanguageForPath(const std::string &path);

protected:
  void onLoad() override;
  void onReload() override;
};
