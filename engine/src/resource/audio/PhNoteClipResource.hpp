#pragma once

#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>

struct PhNoteClip;

/**
 * @brief A MIDI file as an asset: the notes in it
 *
 * Played by a Note Clip Player in a signal graph, in time with the musical
 * clock.
 */
class PH_API PhNoteClipResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhNoteClipResource();
  ~PhNoteClipResource() override;

  void setSourcePath(const std::string &path);
  const std::string &sourcePath() const;
  bool loadSource(const std::string &path) override;

  // Never null; empty until it is loaded. A new one replaces it whole.
  std::shared_ptr<const PhNoteClip> clip() const;
  void setClip(std::shared_ptr<const PhNoteClip> clip);

  // Of the file: in quarter notes, what it begins with, and how much there is.
  double length() const;
  double tempo() const;
  std::string timeSignature() const;
  int noteCount() const;
  // The names of its tracks, one a line.
  std::string tracks() const;

protected:
  void onLoad() override;
  void onUnload() override;
  void onReload() override;
  void onEdited() override;
};
