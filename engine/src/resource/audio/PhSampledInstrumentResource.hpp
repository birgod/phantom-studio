#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>

struct PhSampleMap;

// An .sfz file as an asset: an instrument whose recordings are files beside it.
// All of them are read, and kept, as long as a Sampler uses it.
class PH_API PhSampledInstrumentResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSampledInstrumentResource();
  ~PhSampledInstrumentResource() override;

  void setSourcePath(const std::string &path);
  std::string sourcePath() const;
  bool loadSource(const std::string &path) override;
  bool loadsInBackground() const override { return true; }
  size_t contentBytes() const override;
  bool canReleaseContent() const override;

  // Null until it is read.
  std::shared_ptr<const PhSampleMap> map() const;

  int zoneCount() const;
  PhDiagnostic status() const;

protected:
  void onLoad() override;
  void onUnload() override;
  void onReload() override;
  void onEdited() override;
};
