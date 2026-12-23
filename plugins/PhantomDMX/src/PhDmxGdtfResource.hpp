#pragma once

#include <resource/PhResource.hpp>
#include "PhDmxGdtf.hpp"

#include <memory>
#include <string>

// A light as its maker describes it: a GDTF file, from gdtf-share.com or the
// maker's page. A DMX Output takes its channels from it instead of having them
// typed. Read again when the file is another (reload), which whoever uses it
// hears by changed().
class PhDmxGdtfResource : public PhResource {
public:
  PhDmxGdtfResource();
  ~PhDmxGdtfResource() override;

  const std::string &sourcePath() const;
  void setSourcePath(const std::string &path);
  bool loadSource(const std::string &path) override;
  void sourceMoved(const std::string &newPath) override;

  std::string manufacturer() const;
  std::string fixtureName() const;
  // The modes and their channels, in words; or why there are none.
  std::string channels() const;
  std::string modeOptions() const; // one a line

  // Never null; without modes when there is nothing to read.
  std::shared_ptr<const PhGdtfFixture> fixture() const;

protected:
  void onLoad() override;
  void onReload() override;
  void onEdited() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
