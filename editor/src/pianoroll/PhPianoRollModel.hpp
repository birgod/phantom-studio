#pragma once

#include "common/PhEditorApi.hpp"
#include "pianoroll/PhNoteEdits.hpp"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <functional>
#include <memory>

class PhCommandServer;
class PhNoteClipResource;
struct PhNoteClip;

// Editor bridge for the Piano Roll: the notes of one MIDI File asset, the one
// that was last picked, and the edits of them.
//
// Every edit is one undo step, which writes the asset's own notes
// (PhNoteClipResource::notes): the file it was made of stays as it is. A drag
// is shown by the panel and handed over when it ends.
class PH_EDITOR_API PhPianoRollModel : public QObject {
  Q_OBJECT

  Q_PROPERTY(bool hasClip READ hasClip NOTIFY changed)
  Q_PROPERTY(QString name READ name NOTIFY changed)
  // {quarter, length, number, velocity, track, chance, range}, in the order of
  // time.
  Q_PROPERTY(QVariantList notes READ notes NOTIFY changed)
  // What to call each track.
  Q_PROPERTY(QStringList tracks READ tracks NOTIFY changed)
  // In quarter notes, whole bars: where it goes round.
  Q_PROPERTY(double length READ length NOTIFY changed)
  Q_PROPERTY(double tempo READ tempo NOTIFY changed)
  Q_PROPERTY(int beatsPerBar READ beatsPerBar NOTIFY changed)
  Q_PROPERTY(int beatUnit READ beatUnit NOTIFY changed)
  // Its own notes are played, not those of the file it has.
  Q_PROPERTY(bool standsInForFile READ standsInForFile NOTIFY changed)
  // The notes that are chosen, by their places in `notes`.
  Q_PROPERTY(QVariantList selection READ selection WRITE setSelection NOTIFY
                 selectionChanged)

public:
  explicit PhPianoRollModel(QObject *parent = nullptr);
  ~PhPianoRollModel() override;

  void setCommandServer(PhCommandServer *cs) { _cs = cs; }
  // The asset is not kept alive: one that is gone is no longer shown.
  void setClip(const std::shared_ptr<PhNoteClipResource> &clip);
  // The asset at the path when it is a MIDI File; another kind leaves what is
  // shown.
  bool showAsset(const QString &path);

  bool hasClip() const { return !_clip.expired(); }
  QString name() const;
  QVariantList notes() const { return _notes; }
  QStringList tracks() const;
  double length() const;
  double tempo() const;
  int beatsPerBar() const;
  int beatUnit() const;
  bool standsInForFile() const;
  QVariantList selection() const;
  void setSelection(const QVariantList &notes);

  // Those of the musical clock, and where it is in the clip as it goes round.
  Q_INVOKABLE bool isPlaying() const;
  Q_INVOKABLE double playhead() const;

  // What the scales are called, in the order of PhMusicalScale, and the keys of
  // one from C on, a bit each. That of the music is the musical clock's.
  Q_INVOKABLE QStringList scales() const;
  Q_INVOKABLE int keysOf(int scale, int root) const;
  // A plain tone, to hear how high it is.
  Q_INVOKABLE void hear(int number, double velocity) const;

  Q_INVOKABLE void addNote(int track, double quarter, double length, int number,
                           double velocity);
  // What was copied, in the track and `quarter` on. False when there is
  // nothing.
  Q_INVOKABLE bool pasteNotes(int track, double quarter);
  // All below are of the chosen notes.
  Q_INVOKABLE void moveNotes(double quarters, int semitones);
  Q_INVOKABLE void stretchNotes(double quarters);
  Q_INVOKABLE void changeVelocity(double by);
  Q_INVOKABLE void changeChance(double by);
  Q_INVOKABLE void changeVelocityRange(double by);
  Q_INVOKABLE void removeNotes();
  // As text, for another clip too, or another program's text field.
  Q_INVOKABLE void copyNotes(double step);
  Q_INVOKABLE void duplicateNotes(double step);
  Q_INVOKABLE void quantizeNotes(double step);
  Q_INVOKABLE void humanizeNotes(double quarters, double velocity);
  Q_INVOKABLE void strumNotes(double quarters);
  Q_INVOKABLE void legatoNotes();
  Q_INVOKABLE void invertNotes();
  Q_INVOKABLE void reverseNotes();

  Q_INVOKABLE void setBars(int bars);
  Q_INVOKABLE void setTempo(double tempo);
  Q_INVOKABLE void setTimeSignature(int beatsPerBar, int beatUnit);
  Q_INVOKABLE void addTrack();
  // Its own notes away, those of the file again.
  Q_INVOKABLE void useFile();
  // As a MIDI file, where the person says.
  Q_INVOKABLE void exportFile();

signals:
  void changed();
  // It is another asset's now.
  void clipShown();
  void selectionChanged();

private:
  void
  edit(const std::function<bool(PhNoteClip &, PhNoteEdits::Notes &)> &edit);
  void write(const std::string &notes);
  void refresh();
  void disconnectClip();

  PhCommandServer *_cs = nullptr;
  std::weak_ptr<PhNoteClipResource> _clip;
  uint64_t _connection = 0;
  std::shared_ptr<const PhNoteClip> _shown; // never null
  QVariantList _notes;                      // of `_shown`
  PhNoteEdits::Notes _selection;
};
