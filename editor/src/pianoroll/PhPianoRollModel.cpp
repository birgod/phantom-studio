#include "pianoroll/PhPianoRollModel.hpp"

#include "PhEditor.hpp"
#include "pianoroll/PhNoteTone.hpp"
#include <PhEngine.hpp>
#include <asset/PhAsset.hpp>
#include <asset/PhAssetServer.hpp>
#include <audio/PhMusicalClock.hpp>
#include <audio/PhMusicalScale.hpp>
#include <audio/PhNoteClip.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <command/PhCommandServer.hpp>
#include <command/property/PhSetPropertyCommand.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/audio/PhNoteClipResource.hpp>

#include <QClipboard>
#include <QFile>
#include <QFileDialog>
#include <QGuiApplication>
#include <QMessageBox>
#include <QPointer>
#include <QRandomGenerator>
#include <algorithm>
#include <cmath>

namespace {

double barOf(const PhNoteClip &clip) {
  return 4.0 * clip.beatsPerBar / clip.beatUnit;
}

const PhMusicalClock *musicalClock() {
  const auto *server = PhEditor::engine().findSubsystem<PhAudioServer>();
  return server ? &server->music() : nullptr;
}

} // namespace

PhPianoRollModel::PhPianoRollModel(QObject *parent)
    : QObject(parent), _shown(std::make_shared<const PhNoteClip>()) {}

PhPianoRollModel::~PhPianoRollModel() { disconnectClip(); }

void PhPianoRollModel::disconnectClip() {
  if (const auto clip = _clip.lock())
    clip->changed().disconnect(_connection);
  _connection = 0;
}

void PhPianoRollModel::setClip(
    const std::shared_ptr<PhNoteClipResource> &clip) {
  if (clip && _clip.lock() == clip)
    return;
  disconnectClip();
  _clip = clip;
  if (clip) {
    // From whichever thread changed it.
    QPointer<PhPianoRollModel> guard(this);
    _connection = clip->changed().connect([guard](const auto &event) {
      // What is let go of while nobody plays it is as it was.
      if (guard && event.status == PhResourceStatus::Ready)
        QMetaObject::invokeMethod(
            guard,
            [guard] {
              if (guard)
                guard->refresh();
            },
            Qt::QueuedConnection);
    });
  }
  _shown = nullptr;
  refresh();
  emit clipShown();
}

bool PhPianoRollModel::showAsset(const QString &path) {
  auto &assets = PhEditor::engine().getSubsystem<PhAssetServer>();
  auto &resources = PhEditor::engine().getSubsystem<PhResourceServer>();
  const PhAsset *asset = assets.findByPath(path.toStdString());
  if (!asset || !asset->isValid())
    return false;
  if (!resources.isCreated(asset->id))
    assets.openAsset(path.toStdString());
  auto clip = std::dynamic_pointer_cast<PhNoteClipResource>(
      resources.findById(asset->id));
  if (!clip)
    return false;
  setClip(clip);
  return true;
}

void PhPianoRollModel::refresh() {
  const auto resource = _clip.lock();
  if (resource && !resource->isLoaded())
    resource->load();
  auto clip =
      resource ? resource->clip() : std::make_shared<const PhNoteClip>();
  if (clip == _shown)
    return;
  _shown = std::move(clip);
  _notes.clear();
  _notes.reserve(static_cast<qsizetype>(_shown->notes.size()));
  for (const PhNoteClip::Note &note : _shown->notes)
    _notes.push_back(QVariantMap{{"quarter", note.quarter},
                                 {"length", note.length},
                                 {"number", note.number},
                                 {"velocity", note.velocity},
                                 {"track", note.track},
                                 {"chance", note.chance},
                                 {"range", note.velocityRange}});
  // Somebody else changed them, an undo for one: which they are now is not
  // known. Those of an edit made here are said right after.
  const bool hadSelection = !_selection.empty();
  _selection.clear();
  emit changed();
  if (hadSelection)
    emit selectionChanged();
}

QString PhPianoRollModel::name() const {
  const auto clip = _clip.lock();
  return clip ? QString::fromStdString(clip->name()) : QString();
}

QStringList PhPianoRollModel::tracks() const {
  int count = std::max<int>(1, static_cast<int>(_shown->trackNames.size()));
  for (const PhNoteClip::Note &note : _shown->notes)
    count = std::max(count, note.track + 1);
  QStringList names;
  for (int i = 0; i < count; ++i) {
    const auto at = static_cast<size_t>(i);
    const QString own = at < _shown->trackNames.size()
                            ? QString::fromStdString(_shown->trackNames[at])
                            : QString();
    names.push_back(own.isEmpty()
                        ? tr("Track %1").arg(i + 1)
                        : QStringLiteral("%1 %2").arg(i + 1).arg(own));
  }
  return names;
}

double PhPianoRollModel::length() const { return _shown->wholeBars(); }
double PhPianoRollModel::tempo() const { return _shown->tempoAt(0.0); }
int PhPianoRollModel::beatsPerBar() const { return _shown->beatsPerBar; }
int PhPianoRollModel::beatUnit() const { return _shown->beatUnit; }

bool PhPianoRollModel::standsInForFile() const {
  const auto clip = _clip.lock();
  return clip && !clip->notes().empty() && !clip->sourcePath().empty();
}

QVariantList PhPianoRollModel::selection() const {
  QVariantList notes;
  for (const int note : _selection)
    notes.push_back(note);
  return notes;
}

void PhPianoRollModel::setSelection(const QVariantList &notes) {
  PhNoteEdits::Notes next;
  for (const QVariant &note : notes)
    if (const int at = note.toInt(); at >= 0 && at < _notes.size())
      next.push_back(at);
  std::ranges::sort(next);
  next.erase(std::ranges::unique(next).begin(), next.end());
  if (next == _selection)
    return;
  _selection = std::move(next);
  emit selectionChanged();
}

bool PhPianoRollModel::isPlaying() const {
  const auto *clock = musicalClock();
  return clock && clock->isPlaying();
}

double PhPianoRollModel::playhead() const {
  const auto *clock = musicalClock();
  if (!clock)
    return 0.0;
  const double at = std::max(0.0, clock->position());
  return std::fmod(at, _shown->wholeBars());
}

QStringList PhPianoRollModel::scales() const {
  return {tr("All Notes"),
          tr("Major"),
          tr("Minor"),
          tr("Harmonic Minor"),
          tr("Dorian"),
          tr("Mixolydian"),
          tr("Major Pentatonic"),
          tr("Minor Pentatonic"),
          tr("Blues"),
          tr("Whole Tone"),
          tr("Of the Music")};
}

int PhPianoRollModel::keysOf(int scale, int root) const {
  const auto *clock = musicalClock();
  const uint16_t music =
      clock ? phMusicalKeys(clock->scale(), clock->root(), 0xfff)
            : uint16_t{0xfff};
  return phMusicalKeys(static_cast<PhMusicalScale>(scale), root, music);
}

void PhPianoRollModel::hear(int number, double velocity) const {
  auto *server = PhEditor::engine().findSubsystem<PhAudioServer>();
  if (!server)
    return;
  // The device says how fast it is once it is open.
  server->outputDevice();
  server->playOneShot(std::make_shared<PhNoteTone>(
      number, velocity, server->format().sampleRate));
}

void PhPianoRollModel::edit(
    const std::function<bool(PhNoteClip &, PhNoteEdits::Notes &)> &edit) {
  if (!hasClip())
    return;
  // Of what is there now, which may be newer than what is shown.
  refresh();
  PhNoteClip next = *_shown;
  PhNoteEdits::Notes chosen = _selection;
  if (!edit(next, chosen))
    return;
  write(phWriteNoteText(next));
  if (chosen != _selection) {
    _selection = std::move(chosen);
    emit selectionChanged();
  }
}

void PhPianoRollModel::write(const std::string &notes) {
  const auto clip = _clip.lock();
  if (!clip)
    return;
  auto command = std::make_unique<PhSetPropertyCommand>(clip.get(), "notes",
                                                        PhVariant(notes));
  if (_cs)
    _cs->execute(std::move(command));
  else
    command->execute();
  refresh();
}

void PhPianoRollModel::addNote(int track, double quarter, double length,
                               int number, double velocity) {
  edit([&](PhNoteClip &clip, PhNoteEdits::Notes &chosen) {
    chosen = PhNoteEdits::add(clip, track, quarter, length, number, velocity);
    return true;
  });
}

void PhPianoRollModel::moveNotes(double quarters, int semitones) {
  edit([&](PhNoteClip &clip, PhNoteEdits::Notes &chosen) {
    return PhNoteEdits::move(clip, chosen, quarters, semitones);
  });
}

void PhPianoRollModel::stretchNotes(double quarters) {
  edit([&](PhNoteClip &clip, PhNoteEdits::Notes &chosen) {
    return PhNoteEdits::stretch(clip, chosen, quarters);
  });
}

void PhPianoRollModel::changeVelocity(double by) {
  edit([&](PhNoteClip &clip, PhNoteEdits::Notes &chosen) {
    return PhNoteEdits::changeVelocity(clip, chosen, by);
  });
}

void PhPianoRollModel::changeChance(double by) {
  edit([&](PhNoteClip &clip, PhNoteEdits::Notes &chosen) {
    return PhNoteEdits::changeChance(clip, chosen, by);
  });
}

void PhPianoRollModel::changeVelocityRange(double by) {
  edit([&](PhNoteClip &clip, PhNoteEdits::Notes &chosen) {
    return PhNoteEdits::changeVelocityRange(clip, chosen, by);
  });
}

void PhPianoRollModel::removeNotes() { edit(PhNoteEdits::remove); }

void PhPianoRollModel::copyNotes(double step) {
  const PhNoteClip copied = PhNoteEdits::copy(*_shown, _selection, step);
  auto *clipboard = QGuiApplication::clipboard();
  if (clipboard && !copied.notes.empty())
    clipboard->setText(QString::fromStdString(phWriteNoteText(copied)));
}

bool PhPianoRollModel::pasteNotes(int track, double quarter) {
  const auto *clipboard = QGuiApplication::clipboard();
  if (!clipboard)
    return false;
  // A text about something else has no notes.
  const PhNoteClip from = phReadNoteText(clipboard->text().toStdString());
  if (from.notes.empty())
    return false;
  edit([&](PhNoteClip &clip, PhNoteEdits::Notes &chosen) {
    return PhNoteEdits::paste(clip, chosen, from, track, quarter);
  });
  return true;
}

void PhPianoRollModel::duplicateNotes(double step) {
  edit([&](PhNoteClip &clip, PhNoteEdits::Notes &chosen) {
    return PhNoteEdits::duplicate(clip, chosen, step);
  });
}

void PhPianoRollModel::quantizeNotes(double step) {
  edit([&](PhNoteClip &clip, PhNoteEdits::Notes &chosen) {
    return PhNoteEdits::quantize(clip, chosen, step);
  });
}

void PhPianoRollModel::humanizeNotes(double quarters, double velocity) {
  edit([&](PhNoteClip &clip, PhNoteEdits::Notes &chosen) {
    return PhNoteEdits::humanize(clip, chosen, quarters, velocity,
                                 QRandomGenerator::global()->generate());
  });
}

void PhPianoRollModel::strumNotes(double quarters) {
  edit([&](PhNoteClip &clip, PhNoteEdits::Notes &chosen) {
    return PhNoteEdits::strum(clip, chosen, quarters);
  });
}

void PhPianoRollModel::legatoNotes() { edit(PhNoteEdits::legato); }
void PhPianoRollModel::invertNotes() { edit(PhNoteEdits::invert); }
void PhPianoRollModel::reverseNotes() { edit(PhNoteEdits::reverse); }

void PhPianoRollModel::setBars(int bars) {
  edit([&](PhNoteClip &clip, PhNoteEdits::Notes &) {
    return PhNoteEdits::setLength(clip,
                                  std::clamp(bars, 1, 9999) * barOf(clip));
  });
}

void PhPianoRollModel::setTempo(double tempo) {
  edit([&](PhNoteClip &clip, PhNoteEdits::Notes &) {
    return PhNoteEdits::setTempo(clip, tempo);
  });
}

void PhPianoRollModel::setTimeSignature(int beatsPerBar, int beatUnit) {
  edit([&](PhNoteClip &clip, PhNoteEdits::Notes &) {
    return PhNoteEdits::setTimeSignature(clip, beatsPerBar, beatUnit);
  });
}

void PhPianoRollModel::addTrack() {
  edit([](PhNoteClip &clip, PhNoteEdits::Notes &) {
    PhNoteEdits::addTrack(clip);
    return true;
  });
}

void PhPianoRollModel::useFile() {
  if (standsInForFile())
    write({});
}

void PhPianoRollModel::exportFile() {
  if (!hasClip())
    return;
  const QString path = QFileDialog::getSaveFileName(
      nullptr, tr("Export MIDI File"), name() + QStringLiteral(".mid"),
      tr("MIDI File (*.mid)"));
  if (path.isEmpty())
    return;
  const auto bytes = phWriteMidiFile(*_shown);
  const auto size = static_cast<qint64>(bytes.size());
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly) ||
      file.write(reinterpret_cast<const char *>(bytes.data()), size) != size)
    QMessageBox::warning(
        nullptr, tr("Export MIDI File"),
        tr("%1 could not be written: %2").arg(path, file.errorString()));
}
