#pragma once

#include <core/PhDiagnostic.hpp>
#include <resource/PhResource.hpp>

#include <memory>
#include <string>

class PhSoundFont;

/**
 * @brief A SoundFont as an asset: a set of recorded instruments
 *
 * Played by a SoundFont Player in a signal graph.
 */
class PhSoundFontResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSoundFontResource();
  ~PhSoundFontResource() override;

  void setSourcePath(const std::string &path);
  std::string sourcePath() const;
  bool loadSource(const std::string &path) override;
  bool loadsInBackground() const override { return true; }
  size_t contentBytes() const override;
  bool canReleaseContent() const override;

  // Null until it is read.
  std::shared_ptr<const PhSoundFont> font() const;

  int soundCount() const;
  // One a line: bank, program and name.
  std::string sounds() const;
  PhDiagnostic status() const;

protected:
  void onLoad() override;
  void onUnload() override;
  void onReload() override;
  void onEdited() override;
};
