#pragma once

#include "common/PhEditorApi.hpp"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <functional>
#include <map>
#include <memory>

class PhCommandServer;
class PhCueGridResource;
class PhObject;
class PhScene;
class PhVariant;
struct PhCueLayout;
class QWidget;

// Editor bridge for the Cue Grid panel: one Cue Grid asset, the one that was
// last picked. What it holds is edited, one undo step for each edit; what
// plays is asked of whoever plays it, and is no edit.
class PH_EDITOR_API PhCueGridModel : public QObject {
  Q_OBJECT

  Q_PROPERTY(bool hasGrid READ hasGrid NOTIFY changed)
  Q_PROPERTY(QString name READ name NOTIFY changed)
  // [{name, quantize}]
  Q_PROPERTY(QVariantList tracks READ tracks NOTIFY changed)
  // [{name, tempo, after, then, cells: [{kind, name, label, target, from,
  //   keepsPlace, snapshot, duration, after, then}]}]; `kind` is "leave",
  // "play", "recall" or "stop".
  Q_PROPERTY(QVariantList rows READ rows NOTIFY changed)
  Q_PROPERTY(QString quantize READ quantize WRITE setQuantize NOTIFY changed)
  Q_PROPERTY(QStringList quantizeOptions READ quantizeOptions CONSTANT)
  Q_PROPERTY(
      bool startsMusic READ startsMusic WRITE setStartsMusic NOTIFY changed)
  // Names of the Snapshots the grid has; empty when it has none.
  Q_PROPERTY(QStringList snapshots READ snapshots NOTIFY targetsChanged)
  // What a cell can play or show in the open scenes: [{id, name, short}].
  Q_PROPERTY(QVariantList targets READ targets NOTIFY targetsChanged)

  // Whether anybody plays it now.
  Q_PROPERTY(bool isRunning READ isRunning NOTIFY stateChanged)
  // Of each track: {row, waiting, isStopping, progress, upcoming, isReady,
  // error}.
  Q_PROPERTY(QVariantList playing READ playing NOTIFY stateChanged)
  // {row, waiting, progress, upcoming}
  Q_PROPERTY(QVariantMap playingRow READ playingRow NOTIFY stateChanged)

public:
  explicit PhCueGridModel(QObject *parent = nullptr);
  ~PhCueGridModel() override;

  void setCommandServer(PhCommandServer *cs) { _cs = cs; }
  // The asset is not kept alive: one that is gone is no longer shown.
  void setGrid(const std::shared_ptr<PhCueGridResource> &grid);
  // The asset at the path when it is a Cue Grid; another kind leaves what is
  // shown.
  bool showAsset(const QString &path);
  // Looks at what plays while `widget` is shown.
  void follow(QWidget *widget);
  void setActive(bool active);

  bool hasGrid() const { return !_grid.expired(); }
  QString name() const;
  QVariantList tracks() const { return _tracks; }
  QVariantList rows() const { return _rows; }
  QString quantize() const;
  void setQuantize(const QString &quantize);
  QStringList quantizeOptions() const;
  bool startsMusic() const;
  void setStartsMusic(bool starts);
  QStringList snapshots() const { return _snapshots; }
  QVariantList targets() const { return _targets; }
  bool isRunning() const { return _isRunning; }
  QVariantList playing() const { return _playing; }
  QVariantMap playingRow() const { return _playingRow; }

  // ── What is to play ───────────────────────────────────────────────────────
  Q_INVOKABLE void launchCell(int track, int row);
  Q_INVOKABLE void launchRow(int row);
  Q_INVOKABLE void launchNext();
  Q_INVOKABLE void stopTrack(int track);
  Q_INVOKABLE void stopAll();

  // ── What there is ─────────────────────────────────────────────────────────
  // The place it got, -1 when there is no grid. Out of range is last.
  Q_INVOKABLE int addTrack(int at = -1);
  Q_INVOKABLE int addRow(int at = -1);
  Q_INVOKABLE int duplicateRow(int row);
  Q_INVOKABLE void removeTrack(int track);
  Q_INVOKABLE void removeRow(int row);
  Q_INVOKABLE void moveTrack(int from, int to);
  Q_INVOKABLE void moveRow(int from, int to);
  // By the names `tracks` and `rows` have them under.
  Q_INVOKABLE void setTrack(int track, const QString &field,
                            const QVariant &value);
  Q_INVOKABLE void setRow(int row, const QString &field, const QVariant &value);
  // An empty cell that is given something becomes one that does it.
  Q_INVOKABLE void setCell(int track, int row, const QString &field,
                           const QVariant &value);
  Q_INVOKABLE void clearCell(int track, int row);
  Q_INVOKABLE void moveCell(int fromTrack, int fromRow, int toTrack, int toRow,
                            bool copy);
  // It plays `target` of `targets`, under its name unless it has one that was
  // typed. Past the last row or track, one is added.
  Q_INVOKABLE void placeTarget(int track, int row, const QString &target);

  // The name of what a cell plays; empty when no open scene has it.
  Q_INVOKABLE QString targetName(const QString &id) const;
  Q_INVOKABLE QStringList targetIds() const;
  // Looks into the open scenes again; targetsChanged says when it is done.
  Q_INVOKABLE void refreshTargets();
  // Of a scene, on its thread.
  static QVariantList targetsOf(PhScene &scene);

signals:
  void changed();
  // It is another asset's now.
  void gridShown();
  void stateChanged();
  void targetsChanged();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  bool edit(const std::function<bool(PhCueLayout &)> &edit);
  void set(const char *property, const PhVariant &value);
  void refresh();
  void refreshState();
  void publishTargets();
  void disconnectGrid();

  PhCommandServer *_cs = nullptr;
  std::weak_ptr<PhCueGridResource> _grid;
  uint64_t _connection = 0;
  std::shared_ptr<const PhCueLayout> _shown; // null: nothing read yet
  QVariantList _tracks;
  QVariantList _rows;
  QStringList _snapshots;

  QTimer _timer;
  QTimer _targetsTimer; // a layer that was just made can be dropped, too
  uint64_t _stateRevision = 0;
  bool _isRunning = false;
  QVariantList _playing;
  QVariantMap _playingRow;

  // What each open scene has, by its id.
  std::map<std::string, QVariantList> _found;
  QVariantList _targets;
};
