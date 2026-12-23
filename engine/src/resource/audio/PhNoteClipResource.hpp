#pragma once

#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>

struct PhNoteClip;

/**
 * @brief A piece of music as an asset: the notes of a MIDI file, or its own
 *
 * Played by a Note Clip Player in a signal graph, in time with the musical
 * clock.
 *
 * What is written in the Piano Roll is kept in the asset, as text, and the file
 * stays as it was. From then on it is the asset's notes that are played; taken
 * away, those of the file are again.
 */
class PH_API PhNoteClipResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  void readNotes();

public:
  PhNoteClipResource();
  ~PhNoteClipResource() override;

  void setSourcePath(const std::string &path);
  const std::string &sourcePath() const;
  bool loadSource(const std::string &path) override;

  // Its own notes, as phWriteNoteText has them; empty while it is the file's
  // that count.
  const std::string &notes() const;
  void setNotes(const std::string &text);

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
