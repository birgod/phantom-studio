#include "PhUsdLibrary.hpp"

#include <core/PhLog.hpp>

#include <string>

#include <pxr/base/arch/env.h>
#include <pxr/base/plug/plugin.h>
#include <pxr/base/plug/registry.h>
#include <pxr/base/tf/diagnosticMgr.h>
#include <pxr/usd/sdf/layer.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace {

class Log : public pxr::TfDiagnosticMgr::Delegate {
public:
  void IssueStatus(const pxr::TfStatus &status) override {
    PH_LOG_INFO("OpenUSD: {}", status.GetCommentary());
  }
  void IssueWarning(const pxr::TfWarning &warning) override {
    // Packing a stage, it looks for some files under the names it has just
    // given them, and says that they are missing. Those that are, the importer
    // names itself.
    if (!warning.GetQuiet() &&
        !warning.GetSourceFileName().ends_with("assetLocalization.cpp"))
      PH_LOG_WARN("OpenUSD: {}", warning.GetCommentary());
  }
  void IssueError(const pxr::TfError &error) override {
    if (!error.GetQuiet())
      PH_LOG_ERROR("OpenUSD: {}", error.GetCommentary());
  }
  // OpenUSD ends the process after this.
  void IssueFatalError(const pxr::TfCallContext & /*context*/,
                       const std::string &message) override {
    PH_LOG_ERROR("OpenUSD cannot go on: {}", message);
  }
};

// Never destroyed: OpenUSD's threads may be in it.
Log &usdLog() {
  static Log *log = new Log;
  return *log;
}

} // namespace

void phUsdStartLogging() {
  auto &diagnostics = pxr::TfDiagnosticMgr::GetInstance();
  diagnostics.RemoveDelegate(&usdLog());
  diagnostics.AddDelegate(&usdLog());
}

void phUsdStopLogging() {
  pxr::TfDiagnosticMgr::GetInstance().RemoveDelegate(&usdLog());
}

void phUsdKeepFilesFree() {
#ifdef _WIN32
  // ⚠️ Not by ArchSetEnv's `overwrite`: without it, what is not set yet passes
  // for set on Windows, and stays as it is.
  constexpr const char *kReads = "USDC_USE_PREAD";
  if (!pxr::ArchHasEnv(kReads))
    pxr::ArchSetEnv(kReads, "1", true);
  // A package is mapped whatever its parts are read with.
  auto rules = pxr::SdfLayer::GetDetachedLayerRules();
  pxr::SdfLayer::SetDetachedLayerRules(rules.Include({".usdz"}));
#endif
}

void phUsdPinModule() {
  static const bool pinned = [] {
#ifdef _WIN32
    HMODULE self = nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                  GET_MODULE_HANDLE_EX_FLAG_PIN,
                              reinterpret_cast<LPCWSTR>(&phUsdPinModule),
                              &self) != 0;
#else
    Dl_info info{};
    if (!dladdr(reinterpret_cast<void *>(&phUsdPinModule), &info) ||
        !info.dli_fname)
      return false;
    // The extra reference is the point: it is never closed.
    return dlopen(info.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE) !=
           nullptr;
#endif
  }();
  if (!pinned)
    PH_LOG_WARN("PhUsdPlugin: could not keep the module loaded; turning the "
                "plugin off and on again may crash");
}

bool phUsdHasSchemas() {
  return static_cast<bool>(
      pxr::PlugRegistry::GetInstance().GetPluginWithName("usdGeom"));
}
