#pragma once

#include <graph/run/PhGraphRunRecord.hpp>

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <future>
#include <string>
#include <vector>

class PhGraphRunServer;

// The runs of the graph a canvas shows, and what its nodes did in one of them:
// the last, until someone picks another. A OneShot Graph Scene does nothing
// itself while it is open, so this is where its values are seen. A
// Graph's model is never played: its runs, and the Graph nodes that are it
// now, have its values.
class PhGraphRunView : public QObject {
  Q_OBJECT
  // Whether the graph shown has runs of its own to look into.
  Q_PROPERTY(bool available READ available NOTIFY changed)
  // {id, state, time, duration, error, nodeName, isCalled}, the latest first;
  // of a model, first the Graph nodes that are it, {id, name, isInstance}.
  Q_PROPERTY(QVariantList runs READ runs NOTIFY runsChanged)
  // The one shown; empty when there is none.
  Q_PROPERTY(QVariantMap shown READ shown NOTIFY changed)
  Q_PROPERTY(bool followsLatest READ followsLatest NOTIFY changed)
  // By the node's id: {state, error, duration, runs, attempts, inputs, outputs
  // (texts by the pin's name), fired (the exec outputs that did)}.
  Q_PROPERTY(QVariantMap steps READ steps NOTIFY changed)
  // Inside a For Each: its items in this run, {item, state}, and which of them
  // is shown, by its place in that list.
  Q_PROPERTY(QVariantList items READ items NOTIFY changed)
  Q_PROPERTY(int itemShown READ itemShown NOTIFY changed)

public:
  // What the person has before them of a graph, for the other panels to show
  // the same values. Any thread.
  struct Looked {
    std::string runId; // empty: the last one
    std::string item;  // as PhGraphRunStep::item, "" outside a For Each
  };
  static Looked lookedAt(const std::string &graphId);
  // Moves whenever one of those does.
  static uint64_t looks();

  explicit PhGraphRunView(QObject *parent = nullptr);

  // What the canvas shows: the graph, whether it is OneShot, whether it is a
  // Graph's model, and the For Each nodes it is looking into, the
  // outermost first.
  void setView(const std::string &graphId, bool isOneShot, bool isModel,
               std::vector<std::string> inside);
  // Reads what is new; called as often as the canvas reads its values.
  void poll();
  // What the pins of `nodes`, wired by `wires` (PhGraphModel's snapshots), had
  // in the run, over `values`: both by the pin's id.
  QVariantMap valuesOver(QVariantMap values, const QVariantList &nodes,
                         const QVariantList &wires) const;

  bool available() const { return _isOneShot || _isModel; }
  QVariantList runs() const { return _runs; }
  QVariantMap shown() const { return _shown; }
  bool followsLatest() const { return _chosen.empty(); }
  ~PhGraphRunView() override;
  QVariantMap steps() const { return _steps; }
  QVariantList items() const { return _items; }
  int itemShown() const { return _itemShown; }

  Q_INVOKABLE void show(const QString &runId);
  Q_INVOKABLE void followLatest();
  Q_INVOKABLE void showItem(int place);
  Q_INVOKABLE void stop(const QString &runId);

signals:
  void changed();
  // Only when the list reads otherwise: rows made anew while a run goes on
  // would lose a click between its press and its release.
  void runsChanged();

private:
  void read();
  void pickSteps();
  void tell(const std::string &item) const;
  // Of the Graph node shown: takes what the last ask brought, and asks again
  // when it is time, or `now`.
  void readInstance(bool now = false);

  std::string _graphId;
  bool _isOneShot = false;
  bool _isModel = false;
  // The Graph node shown, rather than a run.
  bool _showsInstance = false;
  // An ask for its values, on a thread of its own: the node's thread may be
  // busy.
  std::future<PhVariant> _asked;
  std::string _askedFor;
  QElapsedTimer _sinceAsked;
  std::vector<std::string> _inside;
  // The item shown of each of those, -1 to choose: the first that failed, or
  // the first.
  std::vector<int> _itemPath;
  std::string _chosen;
  uint64_t _revision = 0;
  QElapsedTimer _sinceRead;

  std::string _shownId;
  std::vector<PhGraphRunStep> _all;
  QVariantList _runs;
  QVariantMap _shown;
  QVariantMap _steps;
  QVariantList _items;
  int _itemShown = -1;
};
