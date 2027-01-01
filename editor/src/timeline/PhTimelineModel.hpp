#pragma once

#include "common/PhEditorApi.hpp"
#include "common/PhSelectionModel.hpp"
#include "timeline/PhAutoKey.hpp"
#include "timeline/PhKeyEdits.hpp"
#include "timeline/PhMotionSteps.hpp"
#include "timeline/PhTimelineOwner.hpp"

#include <QElapsedTimer>
#include <QObject>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhAnimationClipResource;
class PhObject;
class PhResource;
class PhTimeline;
enum class PhTimelineTrackKind;
class PhScene;
class PhSceneRuntime;
class PhCommandServer;
class QMenu;

// Editor bridge for the Timeline panel. Given the current selection it finds a
// Timeline component on the selected node -- or else an Animation there or
// above it, or a graph's Animation node, whose clip is shown as a timeline with
// a track for each object it moves (`showsClip`, PhClipTimeline), or a Timeline
// that animates the node from elsewhere (PhTimelineOwner::findOwner) -- and
// publishes a read-only snapshot of its tracks, clips and keys for the QML
// panel. Every mutation (scrub, transport, clip and key edits) is marshalled
// onto the owning scene runtime thread; edits route through the command system
// for undo. Results flow back as a refreshed snapshot on the GUI thread.
//
// The snapshot also carries what a clip can point at: the scene's audio
// players, media players and nodes (`candidates`, keyed "audio" / "media" /
// "nodes") and the other scenes that are open ("scenes"), each {id, name,
// duration}, so a clip is placed by dropping or picking one of them rather than
// by typing an object id; and what a track can have for its target
// ("objects": nodes and their components, "animations"). What a clip of an
// Animation Clips track can play is its target's: that track has "candidates"
// of its own.
//
// An Animation track is one object's animation, as a layer is in After
// Effects: its snapshot lists the properties its clips key ("properties",
// each with its keys in timeline time and its channels' for the graph view).
// Key edits name the clip and the key's local time, as the clip stores it.
//
// There may be hundreds of tracks. What is long of the snapshot has a revision,
// which stays while it does, and where the timeline is is read by itself: as it
// plays and is scrubbed the tracks are not made again.
class PH_EDITOR_API PhTimelineModel : public QObject {
  Q_OBJECT

  Q_PROPERTY(bool hasTarget READ hasTarget NOTIFY changed)
  Q_PROPERTY(QString targetName READ targetName NOTIFY changed)
  Q_PROPERTY(QVariantList tracks READ tracks NOTIFY changed)
  Q_PROPERTY(QVariantMap candidates READ candidates NOTIFY changed)
  Q_PROPERTY(int tracksRevision READ tracksRevision NOTIFY changed)
  Q_PROPERTY(int candidatesRevision READ candidatesRevision NOTIFY changed)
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
  // What is changed on what it animates becomes keys at the playhead
  // (PhAutoKey). Of the panel, whatever it shows.
  Q_PROPERTY(bool autoKey READ autoKey WRITE setAutoKey NOTIFY changed)
  // It is in the scene at the playhead, over what the scene is, which is back
  // when that ends (PhAnimationPreview). Auto key goes with it, and off
  // when it is left.
  Q_PROPERTY(bool previewing READ previewing WRITE setPreviewing NOTIFY changed)
  // It is an animation clip: its keys edit as a timeline's do, and there is
  // nothing in it to arrange.
  Q_PROPERTY(bool showsClip READ showsClip NOTIFY changed)
  // The clips the Animation plays, {id, name}, and the one shown.
  Q_PROPERTY(QVariantList clips READ clips NOTIFY changed)
  Q_PROPERTY(QString clipId READ clipId NOTIFY changed)
  // The clip came with a model, and is made again from its file.
  Q_PROPERTY(bool readOnly READ readOnly NOTIFY changed)
  // With nothing to show: why, and whether newClip() would begin one.
  Q_PROPERTY(QString emptyText READ emptyText NOTIFY changed)
  Q_PROPERTY(bool canAnimate READ canAnimate NOTIFY changed)
  // The Timelines of the scene that could be given a track for it instead
  // (animateOn), {id, name}.
  Q_PROPERTY(QVariantList timelines READ timelines NOTIFY changed)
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
  int tracksRevision() const { return _tracksRevision; }
  int candidatesRevision() const { return _candidatesRevision; }
  // The curves of a property for the graph view, one list of {time, value} for
  // each clip that has the channel.
  Q_INVOKABLE QVariantList curvesOf(int track, const QString &path,
                                    int channel) const;
  // What can be keyed on the target of an Animation track, {path, label,
  // typeName, declaredBy} each.
  QVariantList animatableOf(int track) const;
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
  bool playing() const { return _snapshot.playing || _mover.isActive(); }
  bool recording() const { return _snapshot.recording; }
  bool autoKey() const { return _autoKey; }
  void setAutoKey(bool autoKey);
  bool previewing() const { return _snapshot.previewing; }
  void setPreviewing(bool on);
  bool showsClip() const { return _snapshot.showsClip; }
  QVariantList clips() const { return _snapshot.clips; }
  QString clipId() const { return _snapshot.clipId; }
  QString emptyText() const;
  bool canAnimate() const { return _snapshot.canAnimate; }
  QVariantList timelines() const { return _snapshot.timelines; }
  bool readOnly() const { return _snapshot.readOnly; }
  bool targetable() const { return _snapshot.targetable; }

  void setPlayhead(double time);

  // An Animation plays here in a scene that stands still too, without it being
  // started: its clip at the playhead, moved on. A Timeline does so by itself
  // (PhTimelineHost).
  Q_INVOKABLE void play();
  Q_INVOKABLE void pause();
  Q_INVOKABLE void stop();
  Q_INVOKABLE void setRecording(bool recording);
  Q_INVOKABLE void refresh();
  // Where it is while it plays; else refreshes if it has begun to, or to
  // record, or has ended that: a scene that starts or stops, a cue and a script
  // do so without the panel.
  Q_INVOKABLE void follow();

  // Authoring (undoable). Track/clip indices are into the published snapshot.
  void addTrack(PhTimelineTrackKind kind, const QString &name,
                const QString &target = {});
  // An Animation track for each of these nodes that has none.
  Q_INVOKABLE void addTracksFor(const QStringList &objectIds);
  // The same on that Timeline, for what is selected: it is what shows them
  // then.
  Q_INVOKABLE void animateOn(const QString &timelineId);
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
  // How fast it plays the timeline or the animation clip it names.
  Q_INVOKABLE void setClipSpeed(int track, int clip, double speed);
  // The seconds it comes in and goes out over: the sound of a scene, a clip of
  // an Animation.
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

  // ── Clips ─────────────────────────────────────────────────────────────────
  // Shows another of `clips` where the playhead is; goes over to it when the
  // Animation plays.
  Q_INVOKABLE void chooseClip(const QString &id);
  // Asks where to make one, and has what is selected play it (useClip).
  Q_INVOKABLE void newClip();
  // The clip of the asset is the Animation's, or one more of them; a node
  // without an Animation is given one. One step to undo.
  void useClip(const std::shared_ptr<PhAnimationClipResource> &clip);
  // A clip that is read-only is copied into an asset, asked for, that plays in
  // its place.
  Q_INVOKABLE void editCopy();
  void replaceWithCopy(const std::shared_ptr<PhAnimationClipResource> &copy);
  // Shows a clip or timeline asset on what plays it in the open scenes, or says
  // that nothing does.
  void showAsset(const std::shared_ptr<PhResource> &asset);
  // Keys what the Animation reaches: its node, what is on it and under it.
  Q_INVOKABLE void showAddPropertyMenu();
  void keyObject(const QString &objectId, const QString &path);

  // ── Animation tracks ──────────────────────────────────────────────────────
  Q_INVOKABLE void setTrackTarget(int track, const QString &objectId);
  // Keys the target's current value of `path` at the playhead.
  Q_INVOKABLE void addKey(int track, const QString &path);
  // Keys are {track, clip, path, local}, `local` by the clip's own time. Moved
  // by as many seconds of the timeline; and with `up`, {track, path, channel,
  // by}, the values of that channel by as much (PhKeyEdits::raise).
  Q_INVOKABLE void moveKeys(const QVariantList &keys, double by,
                            const QVariantMap &up = {});
  // To `by` times as far from `about`, a time of the timeline.
  Q_INVOKABLE void stretchKeys(const QVariantList &keys, double about,
                               double by);
  // Those of one track after another, or of one property after another when
  // they are of one track (PhKeyEdits::stagger).
  Q_INVOKABLE void staggerKeys(const QVariantList &keys, double step,
                               bool upwards);
  Q_INVOKABLE void deleteKeys(const QVariantList &keys);
  // On the clipboard, and from it to the playhead: those of one track onto
  // `track`, else each onto the track of what it animates. Those of one
  // property onto `path` when that is given and of the same type. False when
  // the clipboard has none.
  Q_INVOKABLE void copyKeys(const QVariantList &keys);
  Q_INVOKABLE bool pasteKeys(int track, const QString &path);
  Q_INVOKABLE void moveChannelKey(int track, int clip, const QString &path,
                                  int channel, double from, double to,
                                  double value);
  // The curve one channel's key leads into the next along (PhKeyEase).
  Q_INVOKABLE void setKeyHandles(int track, int clip, const QString &path,
                                 int channel, double time, QPointF leave,
                                 QPointF arrive);
  Q_INVOKABLE void removeProperty(int track, const QString &path);
  // Puts one of PhMotionPresets on each of the objects that takes it, at the
  // playhead: on `track` when that is given, else on the track for it, made
  // when there is none. What is selected then is their keys (keysPlaced).
  Q_INVOKABLE void putMotion(const QString &motion,
                             const QStringList &objectIds, int track = -1);
  // The same with one somebody saved (PhOwnMotions), by its file.
  Q_INVOKABLE void putOwnMotion(const QString &motion,
                                const QStringList &objectIds, int track = -1);
  // Of one of several layers what each is: its "name", "what" it moves, the
  // object it would be "on" of these, and all it could be on, as "choices" of
  // an "id" and a "name". Nothing of any other.
  Q_INVOKABLE QVariantList ownMotionLayers(const QString &motion,
                                           const QStringList &objectIds) const;
  // Each of them on the object of that place, "" for none.
  Q_INVOKABLE void putOwnMotionLayers(const QString &motion,
                                      const QStringList &on);
  // Saves keys of nodes, and of what is on them that moves them, as such a
  // motion: `comesTo` how that is by itself, or starting from it, where they do
  // not say that, or else as is likely for each. `withOutlines` has a text get
  // all outlines, shadows and extrusions of the one it is made of, as also
  // those under what moves do. False when they are none.
  Q_INVOKABLE bool saveMotion(const QVariantList &keys, const QString &name,
                              bool comesTo, bool withOutlines = false);
  Q_INVOKABLE bool saveMotion(const QVariantList &keys, const QString &name);
  // Takes one that has them noticed off again, where the playhead is in it.
  Q_INVOKABLE void takeOffMotion(const QString &motion,
                                 const QStringList &objectIds, int track = -1);
  // The same with one of PhTextMotions, on those with a text: "letters",
  // "words" or "lines" of it one after the other. Its keys are on the track of
  // the Text Animator that is made for it.
  Q_INVOKABLE void putTextMotion(const QString &motion, const QString &unit,
                                 const QStringList &objectIds);
  // Has the numbers in their texts count from 0 to what is written: one of
  // them, the first being 1, or with 0 each.
  Q_INVOKABLE void putCountUp(int number, const QStringList &objectIds);
  // Draws the lines of their Shapes, or of those under them, with one of
  // PhShapeMotions.
  Q_INVOKABLE void putShapeMotion(const QString &motion,
                                  const QStringList &objectIds);
  // Brings layers in behind an edge, or takes them away, with one of
  // PhWipeMotions.
  Q_INVOKABLE void putWipeMotion(const QString &motion,
                                 const QStringList &objectIds);
  // Turns their Shapes into another, which is one of PhMorphMotions::plain() or
  // the layer of that id.
  Q_INVOKABLE void putMorph(const QString &into, const QStringList &objectIds);
  // Has a band of light go over layers (PhShineMotions).
  Q_INVOKABLE void putShine(const QStringList &objectIds);
  // Has the shadows and extrusions of texts come, go or turn
  // (PhShadowMotions).
  Q_INVOKABLE void putShadowMotion(const QString &motion,
                                   const QStringList &objectIds);
  // Brings on prefabs that were made to come and go, or takes them off
  // (PhPartMotions).
  Q_INVOKABLE void putPartMotion(const QString &motion,
                                 const QStringList &objectIds);
  // Has the colours of texts and shapes flow along their gradients, or turn
  // into a scheme (PhGradientMotions).
  Q_INVOKABLE void putColorFlow(bool back, const QStringList &objectIds);
  Q_INVOKABLE void putColorChange(const QString &scheme,
                                  const QStringList &objectIds);
  // What that is offered for: several objects that are selected, without the
  // one the timeline is on; else what `track` animates; else the one selected.
  Q_INVOKABLE QStringList motionTargets(int track) const;

  // Context menus, shown at the cursor (native, as the other panels' are).
  Q_INVOKABLE void showClipMenu(int track, int clip);
  Q_INVOKABLE void showLaneMenu(int track, double time);
  Q_INVOKABLE void showTrackMenu(int track);
  Q_INVOKABLE void showAddTrackMenu();
  // Which of `timelines` animateOn() is to be of.
  Q_INVOKABLE void showTimelinesMenu();
  Q_INVOKABLE void showPropertyMenu(int track, const QString &path);
  // The motions for motionTargets().
  Q_INVOKABLE void showMotionMenu(int track);
  // Of all of them, opened on the last.
  Q_INVOKABLE void showKeyMenu(const QVariantList &keys);

signals:
  void changed();
  void playheadChanged();
  // A menu action that wants the panel to do something only it can: select
  // a clip it made (-1, -1 to clear), open a track's name for editing, or
  // show a track's properties (a property just added to it).
  void clipSelectionRequested(int track, int clip);
  void trackRenameRequested(int track);
  void trackExpandRequested(int track);
  // The keys an edit moved or put in, where they are now.
  void keysPlaced(const QVariantList &keys);
  // Something the timeline shown is not on has been selected, which these of
  // its tracks animate.
  void objectSelected(const QVariantList &tracks);
  // How much later each is to begin is to be asked for.
  void staggerRequested();
  // The node of a timeline a clip plays is to be selected, and so shown here.
  void nodeRequested(const QString &nodeId, const QString &sceneId);

private:
  // What it is doing: read many times a second as it plays.
  struct State {
    std::string ownerId; // empty when nothing is shown
    // What that plays, when it is an asset.
    QString clipId;
    std::string timelineId;
    // Where the timeline is; the playhead follows it while it plays.
    double time = 0.0;
    bool playing = false;
    bool recording = false;
    bool canPreview = false;
    bool previewing = false;
    bool loop = false;
    bool chasing = false;
    QString chaseStatus;
  };
  struct Snapshot : State {
    QVariantList tracks;
    std::vector<QVariantList> animatable; // of each of them
    QVariantMap candidates;
    QString name;
    double duration = 0.0;
    double timelineDuration = 0.0;
    double clipsEnd = 0.0;
    bool hasTarget = false;
    bool showsClip = false;
    QVariantList clips;
    bool canAnimate = false;
    QVariantList timelines;
    bool readOnly = false;
    bool targetable = false;
    std::shared_ptr<const PhTimeline> timeline; // what curvesOf() looks at
    // What timecodeAt() counts with.
    int frameRate = 0; // PhFrameRate
    double tempo = 0.0;
    int beatsPerBar = 4;
    int beatUnit = 4;
    double firstBar = 0.0;
    std::string timecodeOffset;
  };

  std::shared_ptr<PhSceneRuntime> runtime() const;
  static State stateOf(PhObject *owner);
  // `published` is called here once the snapshot after it is shown.
  void runAndSnapshot(std::function<void(PhScene &, PhObject *)> edit,
                      std::function<void()> published = {});
  // For what leaves the tracks as they are: only what it is doing is read.
  void runAndFollow(std::function<void(PhScene &, PhObject *)> edit);
  void openTrackMenu(int track);
  void tellSelected();
  // Undoable copy-edit of the owner's whole "timeline" property. The edit
  // answers whether it changed anything, so a no-op leaves no undo step. (A
  // drag in the panel is shown there and posted once, when it ends.)
  enum class After {
    Show, // what the timeline has at the playhead now
    Keep, // what is there, also what was set by hand and is on no key yet
  };
  void postTimelineEdit(std::function<bool(PhScene &, PhTimeline &)> edit,
                        After after = After::Show,
                        std::function<void()> published = {});
  // What that is made of: all that `edits` sets is one step to undo.
  void
  postEdits(std::function<std::vector<PhScenePropertyEdit>(PhScene &)> edits,
            After after, std::function<void()> published = {});
  void tellPlaced(const PhKeyEdits::Keys &placed);
  // One that answers which keys it left where (keysPlaced).
  void postKeysEdit(
      std::function<bool(PhScene &, PhTimeline &, PhKeyEdits::Keys &placed)>
          edit);
  // Puts the scene where the playhead is, by what was edited.
  void showEdited(std::function<void()> published = {});
  void publishSnapshot(Snapshot snapshot);
  void publishState(const State &state);
  void tellPublished();
  // Has the keys made where the playhead is, of what is shown now.
  void aimAutoKey();
  void moveOn();
  void standStill();
  void addKeyables(QMenu &menu, const QVariantMap &entry);
  void addPropertyActions(QMenu &menu, const QVariantList &properties,
                          const QStringList &keyed,
                          const std::function<void(const QString &)> &add);

  QVariantMap trackAt(int track) const;
  QVariantList candidatesFor(int kind) const;
  // The "add a clip here" entries of a lane's menu: one per candidate, or a
  // marker, or a disabled line saying there is nothing to add.
  void addClipActions(QMenu &menu, int track, double time);
  void addPasteAction(QMenu &menu, int track, const QString &path);

  void askToSaveMotion(const QVariantList &keys);
  // Puts one of several layers where it is told to: always when `isAsked`, or
  // else where there is nothing for some of them.
  void askForLayers(const QString &motion, const QString &name,
                    const QStringList &objectIds, bool isAsked);
  bool saveKeys(const QVariantList &keys, const QString &name,
                std::optional<bool> comesTo, bool withOutlines);
  // Those somebody saved.
  void addOwnMotionActions(QMenu &menu, const QStringList &objectIds,
                           int track);
  // The motions any of the objects takes.
  void addMotionActions(QMenu &menu, const QStringList &objectIds, int track);
  // And those of the texts among them.
  void addTextMotionActions(QMenu &menu, const QStringList &objectIds);
  void addMorphActions(QMenu &menu, const QStringList &objectIds);
  void addCountUpActions(QMenu &menu, const QStringList &objectIds);
  void addShapeMotionActions(QMenu &menu, const QStringList &objectIds);
  void addColorMotionActions(QMenu &menu, const QStringList &objectIds);
  void addShadowMotionActions(QMenu &menu, const QStringList &objectIds);
  // Puts what `make` makes of the objects, at the time of the playhead, as the
  // step of that name.
  void putPlaced(const QStringList &objectIds,
                 std::function<PhMotionSteps::Placed(
                     PhScene &, PhObject *owner,
                     const std::vector<std::string> &, double, std::string)>
                     make);
  // Of a component that of its node, which is what moves; else its own.
  QString nodeIdOf(const QString &objectId) const;

  PhCommandServer *_cs = nullptr;
  uint64_t _historyCallbackId = 0;
  std::string _sceneId;
  PhTimelineOwner::Selected _selected;
  std::vector<std::string> _picked; // all that is selected, in its order

  // Said in place of a timeline until something else is selected.
  QString _notice;

  Snapshot _snapshot;
  int _tracksRevision = 0;
  int _candidatesRevision = 0;
  double _playhead = 0.0;

  bool _autoKey = false;
  // The command server's too.
  std::shared_ptr<PhAutoKey> _autoKeys;
  std::optional<PhAutoKey::Aim> _aim; // as it was told last

  // Runs while a clip plays in a scene that stands still.
  QTimer _mover;
  QElapsedTimer _sinceMove; // since it last moved on
  // The id of what this panel has in the scene's preview, to be ended when it
  // is left. On the scene's thread alone, so another for each scene.
  std::shared_ptr<std::string> _shownId = std::make_shared<std::string>();
  // The scene has yet to show the last move: a slow one drops moves rather
  // than fall behind.
  std::shared_ptr<std::atomic<bool>> _movePending =
      std::make_shared<std::atomic<bool>>(false);
};
