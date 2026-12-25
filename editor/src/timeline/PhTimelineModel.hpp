#pragma once

#include "common/PhEditorApi.hpp"
#include "common/PhSelectionModel.hpp"

#include <QObject>
#include <QPointF>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <functional>
#include <memory>
#include <string>

class PhObject;
class PhTimeline;
enum class PhTimelineTrackKind;
class PhScene;
class PhSceneRuntime;
class PhCommandServer;
class QMenu;

// Editor bridge for the Timeline panel. Given the current selection it finds a
// PhTimelineComponent (2D/3D) on the selected node -- or else a clip's owner,
// an Animation component or a graph's Animation node, shown as a timeline of
// one Animation track (`single`) -- and publishes a read-only snapshot of its
// tracks, clips and keys for the QML panel. Every mutation (scrub, transport,
// clip and key edits) is marshalled onto the owning scene runtime thread;
// edits route through the command system for undo. Results flow back as a
// refreshed snapshot on the GUI thread.
//
// The snapshot also carries what a clip can point at: the scene's audio
// players, media players and nodes (`candidates`, keyed "audio" / "media" /
// "nodes") and the other scenes that are open ("scenes"), each {id, name,
// duration}, so a clip is placed by dropping or picking one of them rather than
// by typing an object id; and what an
// Animation track can animate ("objects": nodes and their components).
//
// An Animation track is one object's animation, as a layer is in After
// Effects: its snapshot lists the properties its clips key ("properties",
// each with its keys in timeline time and its curves sampled for the graph
// view) and the ones its target could key ("animatable"). Key edits name the
// clip and the key's local time, as the clip stores it.
class PH_EDITOR_API PhTimelineModel : public QObject {
  Q_OBJECT

  Q_PROPERTY(bool hasTarget READ hasTarget NOTIFY changed)
  Q_PROPERTY(QString targetName READ targetName NOTIFY changed)
  Q_PROPERTY(QVariantList tracks READ tracks NOTIFY changed)
  Q_PROPERTY(QVariantMap candidates READ candidates NOTIFY changed)
  // The length the timeline plays and loops at: the set one, or else where
  // the last clip ends.
  Q_PROPERTY(double duration READ duration NOTIFY changed)
  // The set length; 0 means it follows the clips.
  Q_PROPERTY(double timelineDuration READ timelineDuration NOTIFY changed)
  Q_PROPERTY(double clipsEnd READ clipsEnd NOTIFY changed)
  // Following a timecode device, and what that is doing.
  Q_PROPERTY(bool chasing READ chasing NOTIFY changed)
  Q_PROPERTY(QString chaseStatus READ chaseStatus NOTIFY changed)
  Q_PROPERTY(bool loop READ loop NOTIFY changed)
  // The music it is arranged to: quarter notes a minute (0 for none), its time
  // signature, and where its first bar begins.
  Q_PROPERTY(double tempo READ tempo NOTIFY changed)
  Q_PROPERTY(int beatsPerBar READ beatsPerBar NOTIFY changed)
  Q_PROPERTY(int beatUnit READ beatUnit NOTIFY changed)
  Q_PROPERTY(double firstBar READ firstBar NOTIFY changed)
  Q_PROPERTY(
      double playhead READ playhead WRITE setPlayhead NOTIFY playheadChanged)
  Q_PROPERTY(bool playing READ playing NOTIFY changed)
  // It makes keys, on its `record` tracks, of what is done as it plays.
  Q_PROPERTY(bool recording READ recording NOTIFY changed)
  // The selection is a clip's owner (an Animation component, a graph's
  // Animation node), shown as one Animation track holding its clip: its
  // keys edit as a timeline's do, its arrangement does not.
  Q_PROPERTY(bool single READ single NOTIFY changed)
  // It plays a timeline or clip asset, which this panel does not edit yet.
  Q_PROPERTY(bool readOnly READ readOnly NOTIFY changed)
  // Its Animation tracks can be pointed at an object (a graph node's clip
  // animates none: it outputs its values).
  Q_PROPERTY(bool targetable READ targetable NOTIFY changed)

public:
  explicit PhTimelineModel(QObject *parent = nullptr);
  ~PhTimelineModel() override;

  // Its history too: an undo or redo of a timeline edit (or any other) is
  // shown by reading the snapshot again.
  void setCommandServer(PhCommandServer *cs);
  void setSelection(const PhSelectionModel::Selection &selection);

  bool hasTarget() const { return _snapshot.hasTarget; }
  QString targetName() const { return _snapshot.name; }
  QVariantList tracks() const { return _snapshot.tracks; }
  QVariantMap candidates() const { return _snapshot.candidates; }
  double duration() const { return _snapshot.duration; }
  double timelineDuration() const { return _snapshot.timelineDuration; }
  double clipsEnd() const { return _snapshot.clipsEnd; }
  bool chasing() const { return _snapshot.chasing; }
  QString chaseStatus() const { return _snapshot.chaseStatus; }
  // A time on the timeline as a timecode label: at the timeline's frame rate,
  // counted from the timecode its beginning chases (00:00:00:00 when it
  // chases nothing). Drop-frame when that offset is written with a ';'.
  Q_INVOKABLE QString timecodeAt(double seconds) const;
  bool loop() const { return _snapshot.loop; }
  double tempo() const { return _snapshot.tempo; }
  int beatsPerBar() const { return _snapshot.beatsPerBar; }
  int beatUnit() const { return _snapshot.beatUnit; }
  double firstBar() const { return _snapshot.firstBar; }
  double playhead() const { return _playhead; }
  bool playing() const { return _snapshot.playing; }
  bool recording() const { return _snapshot.recording; }
  bool single() const { return _snapshot.single; }
  bool readOnly() const { return _snapshot.readOnly; }
  bool targetable() const { return _snapshot.targetable; }

  void setPlayhead(double time);

  Q_INVOKABLE void play();
  Q_INVOKABLE void pause();
  Q_INVOKABLE void stop();
  Q_INVOKABLE void setRecording(bool recording);
  Q_INVOKABLE void refresh();
  // Refreshes if it has begun or ended playing or recording: a scene that
  // starts or stops, a cue and a script do that without the panel.
  Q_INVOKABLE void follow();

  // Authoring (undoable). Track/clip indices are into the published snapshot.
  void addTrack(PhTimelineTrackKind kind, const QString &name);
  Q_INVOKABLE void setTrackMuted(int track, bool muted);
  // Whether a timeline that records does so on this (Animation) track.
  Q_INVOKABLE void setTrackRecord(int track, bool record);
  Q_INVOKABLE void renameTrack(int track, const QString &name);
  Q_INVOKABLE void deleteTrack(int track);
  Q_INVOKABLE void moveTrack(int track, int to);
  // A duration of 0 or less takes the referenced player's length (an
  // Activation clip a few seconds); a Marker stays a point.
  Q_INVOKABLE void addClip(int track, double start, double duration,
                           const QString &reference);
  Q_INVOKABLE void setClip(int track, int clip, double start, double duration,
                           const QString &reference);
  // How fast it plays the timeline it names.
  Q_INVOKABLE void setClipSpeed(int track, int clip, double speed);
  // The seconds the sound of the scene it plays comes in and goes out over.
  Q_INVOKABLE void setClipFades(int track, int clip, double fadeIn,
                                double fadeOut);
  // Selects the node of the timeline the clip plays.
  Q_INVOKABLE void openTimelineOf(int track, int clip);
  // `action` is a PhTimelineMarkerAction.
  Q_INVOKABLE void setMarkerAction(int track, int clip, int action,
                                   const QString &jumpTo);
  Q_INVOKABLE void moveClip(int track, int clip, double newStart);
  // The front edge, what it plays staying where it is.
  Q_INVOKABLE void trimClip(int track, int clip, double newStart);
  Q_INVOKABLE void setClipFrom(int track, int clip, double from);
  Q_INVOKABLE void duplicateClip(int track, int clip);
  Q_INVOKABLE void packClip(int track, int clip);
  Q_INVOKABLE void deleteClip(int track, int clip);

  // 0 lets the length follow the clips.
  Q_INVOKABLE void setTimelineDuration(double duration);
  Q_INVOKABLE void fitDurationToClips();
  Q_INVOKABLE void setLoop(bool loop);
  // A tempo of 0 takes the bars and beats away.
  Q_INVOKABLE void setBeats(double tempo, int beatsPerBar, int beatUnit,
                            double firstBar);
  // The tempo and time signature the musical clock has now.
  Q_INVOKABLE void takeBeatsFromClock();

  // ── Animation tracks ──────────────────────────────────────────────────────
  Q_INVOKABLE void setTrackTarget(int track, const QString &objectId);
  // Keys the target's current value of `path` at the playhead.
  Q_INVOKABLE void addKey(int track, const QString &path);
  // An empty path moves / deletes the keys of every property at that time.
  Q_INVOKABLE void moveKeys(int track, int clip, const QString &path,
                            double from, double to);
  Q_INVOKABLE void deleteKeys(int track, int clip, const QString &path,
                              double time);
  Q_INVOKABLE void moveChannelKey(int track, int clip, const QString &path,
                                  int channel, double from, double to,
                                  double value);
  // The curve one channel's key leads into the next along (PhKeyEase).
  Q_INVOKABLE void setKeyHandles(int track, int clip, const QString &path,
                                 int channel, double time, QPointF leave,
                                 QPointF arrive);
  Q_INVOKABLE void removeProperty(int track, const QString &path);

  // Context menus, shown at the cursor (native, as the other panels' are).
  Q_INVOKABLE void showClipMenu(int track, int clip);
  Q_INVOKABLE void showLaneMenu(int track, double time);
  Q_INVOKABLE void showTrackMenu(int track);
  Q_INVOKABLE void showAddTrackMenu();
  Q_INVOKABLE void showPropertyMenu(int track, const QString &path);
  Q_INVOKABLE void showKeyMenu(int track, int clip, const QString &path,
                               double time);

signals:
  void changed();
  void playheadChanged();
  // A menu action that wants the panel to do something only it can: select
  // a clip it made (-1, -1 to clear), open a track's name for editing, or
  // show a track's properties (a property just added to it).
  void clipSelectionRequested(int track, int clip);
  void trackRenameRequested(int track);
  void trackExpandRequested(int track);
  // The node of a timeline a clip plays is to be selected, and so shown here.
  void nodeRequested(const QString &nodeId, const QString &sceneId);

private:
  struct Snapshot {
    QVariantList tracks;
    QVariantMap candidates;
    QString name;
    double duration = 0.0;
    double timelineDuration = 0.0;
    double clipsEnd = 0.0;
    // Where the timeline is; the playhead follows it while it plays.
    double time = 0.0;
    bool playing = false;
    bool recording = false;
    bool loop = false;
    bool hasTarget = false;
    bool single = false;
    bool readOnly = false;
    bool targetable = false;
    bool chasing = false;
    QString chaseStatus;
    // What timecodeAt() counts with.
    int frameRate = 0; // PhFrameRate
    double tempo = 0.0;
    int beatsPerBar = 4;
    int beatUnit = 4;
    double firstBar = 0.0;
    std::string timecodeOffset;
  };

  std::shared_ptr<PhSceneRuntime> runtime() const;
  // `published` is called here once the snapshot after it is shown.
  void runAndSnapshot(std::function<void(PhScene &, PhObject *)> edit,
                      std::function<void()> published = {});
  void openTrackMenu(int track);
  // Undoable copy-edit of the owner's whole "timeline" property. The edit
  // answers whether it changed anything, so a no-op leaves no undo step. (A
  // drag in the panel is shown there and posted once, when it ends.)
  void postTimelineEdit(std::function<bool(PhScene &, PhTimeline &)> edit);
  void publishSnapshot(Snapshot snapshot);

  QVariantMap trackAt(int track) const;
  QVariantList candidatesFor(int kind) const;
  // The "add a clip here" entries of a lane's menu: one per candidate, or a
  // marker, or a disabled line saying there is nothing to add.
  void addClipActions(QMenu &menu, int track, double time);

  PhCommandServer *_cs = nullptr;
  uint64_t _historyCallbackId = 0;
  std::string _sceneId;
  std::string _objectId;

  Snapshot _snapshot;
  double _playhead = 0.0;
};
