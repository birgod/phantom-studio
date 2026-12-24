#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/PhResource.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

class PhCueGridStage;
class PhSnapshotsResource;

enum class PhCueCellKind : uint8_t {
  Leave,  // what the track plays goes on
  Play,   // a player, a layer of a Switcher, or both
  Recall, // a snapshot
  Stop,
};

// What comes after a cell or a row by itself, and when.
struct PH_API PhCueNext {
  // A length of the music ("4 bars"), or of time; empty is when it is over,
  // which what loops never is.
  std::string after;
  // What: next, previous, first, last, any, other (any but this one), again,
  // stop, or the name of a row. One of several by chance, each as likely as
  // the number after it: "next:3, any". Empty: nothing.
  std::string then;

  bool operator==(const PhCueNext &) const = default;
};

struct PH_API PhCueCell {
  PhCueCellKind kind = PhCueCellKind::Leave;
  // What it is called; the snapshot's name when empty.
  std::string name;
  // Play: whatever has a transport, or a layer to show, by its id.
  std::string target;
  // Where it begins, in seconds, or at a marker of a timeline.
  std::string from;
  // It begins as far along as the one before it had got.
  bool keepsPlace = false;
  // Recall: of the grid's Snapshots, and how long it takes, in seconds.
  std::string snapshot;
  double duration = 0.0;
  PhCueNext next;

  bool isEmpty() const { return kind == PhCueCellKind::Leave; }
  const std::string &label() const { return name.empty() ? snapshot : name; }
  bool operator==(const PhCueCell &) const = default;
};

struct PH_API PhCueTrack {
  std::string name;
  // The line its cells wait for; empty is the grid's, "none" is at once.
  std::string quantize;

  bool operator==(const PhCueTrack &) const = default;
};

struct PH_API PhCueRow {
  std::string name;
  // Of the music from then on; 0 leaves it.
  double tempo = 0.0;
  // Goes before those of its cells.
  PhCueNext next;
  std::vector<PhCueCell> cells; // one for each track

  bool operator==(const PhCueRow &) const = default;
};

struct PH_API PhCueLayout {
  std::vector<PhCueTrack> tracks;
  std::vector<PhCueRow> rows;

  // Null where there is none, or one that leaves the track as it is.
  const PhCueCell *cell(int track, int row) const;
  // By its name, or its number, the first being 1; -1 for none.
  int rowOf(const PhVariant &nameOrNumber) const;
  int trackOf(const PhVariant &nameOrNumber) const;

  PhVariant toValue() const;
  static PhCueLayout from(const PhVariant &value);

  bool operator==(const PhCueLayout &) const = default;
};

// What `then` may come to.
struct PH_API PhCueChoice {
  std::string what;
  double weight = 1.0;
};
PH_API std::vector<PhCueChoice> phCueChoices(std::string_view then);

// Where it is, for whoever shows it. Rows from 0, -1 for none.
struct PH_API PhCueGridState {
  struct Track {
    int row = -1;     // the cell that plays
    int waiting = -1; // the one that waits for its line
    bool isStopping = false;
    // How far it is to what comes next, or through itself; negative where
    // there is no telling.
    double progress = -1.0;
    int upcoming = -1;   // the row of what comes next by itself
    bool isReady = true; // what waits could start this instant
    uint32_t begun = 0;  // how many cells have
    int64_t begunNs = 0; // when the last did, PhHostClock
    std::string error;

    bool operator==(const Track &) const = default;
  };
  bool isRunning = false; // a node plays it
  std::vector<Track> tracks;
  int row = -1;
  int waitingRow = -1;
  double rowProgress = -1.0;
  int upcomingRow = -1;
  uint32_t rowsBegun = 0;

  bool operator==(const PhCueGridState &) const = default;
};

/**
 * @brief What a show can go to next: tracks across, rows down
 *
 * A track plays one cell at a time; starting another ends it, on one line of
 * the music. A row starts its cells together. What a cell or a row is followed
 * by is said with it, so that a show may also go on by itself.
 *
 * The asset says what there is and knows no scene. A Cue Grid node plays it
 * (PhCueGridPlayer), and whoever shows it -- the editor's panel, a control on a
 * canvas -- asks here for a cell, and sees here what plays.
 *
 * Any thread may call any of this.
 */
class PH_API PhCueGridResource
    : public PhResource,
      public std::enable_shared_from_this<PhCueGridResource> {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
  friend class PhCueGridStage;

public:
  PhCueGridResource();
  ~PhCueGridResource() override;

  // Never null; a new one replaces it whole.
  std::shared_ptr<const PhCueLayout> layout() const;
  void setLayout(PhCueLayout layout);
  // The same as a list of plain values: what is saved.
  PhVariant cues() const;
  void setCues(const PhVariant &cues);

  // The line that is waited for, "1 bar"; empty is at once.
  std::string quantize() const;
  void setQuantize(const std::string &quantize);
  std::string quantizeOptions() const;
  // Music that stands begins, from its beginning, with the first that starts.
  bool startsMusic() const;
  void setStartsMusic(bool starts);
  PhRef<PhSnapshotsResource> snapshots() const;
  void setSnapshots(PhRef<PhSnapshotsResource> snapshots);
  // What is left to chance comes out the same with the same number.
  int seed() const;
  void setSeed(int seed);

  std::string rowOptions() const; // one a line, for a dropdown

  // ── Asked of whoever plays it; nothing where nobody does ──────────────────
  void launch(int row);
  void launchCell(int track, int row);
  void launchNext(); // the row after the one that plays
  void stopTrack(int track);
  void stopAll();
  // By name, or by number from 1. False when there is none.
  bool launchRow(const PhVariant &nameOrNumber);

  std::shared_ptr<const PhCueGridState> state() const; // never null
  uint64_t stateRevision() const; // rises when it is another

  // To play it, one at a time: null while somebody does.
  std::unique_ptr<PhCueGridStage> play();
};

class PH_API PhCueGridStage {
public:
  enum class Ask : uint8_t { Row, Cell, NextRow, StopTrack, StopAll };
  struct Request {
    Ask ask = Ask::Row;
    int track = -1;
    int row = -1;
  };

  explicit PhCueGridStage(std::shared_ptr<PhCueGridResource> grid);
  ~PhCueGridStage();
  PhCueGridStage(const PhCueGridStage &) = delete;
  PhCueGridStage &operator=(const PhCueGridStage &) = delete;

  PhCueGridResource &grid() const { return *_grid; }
  // What was asked for since taken last, oldest first.
  std::vector<Request> take();
  void show(PhCueGridState state);

private:
  std::shared_ptr<PhCueGridResource> _grid;
};
