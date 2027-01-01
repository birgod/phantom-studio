#pragma once

#include <core/PhStepProfile.hpp>
#include <gpu/PhGpuMeter.hpp>

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <deque>
#include <memory>
#include <string>
#include <vector>

class QWidget;
class PhSelectionModel;

// What the Performance panel shows: the last minute of one scene's steps, what
// each was spent on, the objects that take the most of it, and the steps that
// took longer than a frame.
//
// The engine measures only while the panel is seen (PhStepProfile::Watch), and
// of a scene that is paused only the frames it is taken on by.
class PhPerformanceModel : public QObject {
  Q_OBJECT
  // [{id, name}], and the row of the one shown.
  Q_PROPERTY(QVariantList scenes READ scenes NOTIFY changed)
  Q_PROPERTY(int sceneRow READ sceneRow NOTIFY changed)
  // Of the last second, or of the step that is picked: {step, frame, gpu, load,
  // rate, slow, longest, level, alone, held}, as text but for the level, the
  // count of slow ones, and whether it is of one step that was asked for or of
  // what there was before the scene was paused; and of the physics {solve,
  // speed, solveLevel}: what it takes, and how fast the scene goes where it
  // waits for that ("" where it does not). Empty without a step.
  Q_PROPERTY(QVariantMap summary READ summary NOTIFY changed)
  // The same split up: [{name, tip, color, ms, part}]. The color is a row of
  // theme.color.performance.parts, or -1 for what no part of the step is; part
  // is of a frame, 0 to 1.
  Q_PROPERTY(QVariantList parts READ parts NOTIFY changed)
  // [{id, name, type, update, content, drawing, total, longest, part,
  //   selectable}], sorted as sortKey says.
  Q_PROPERTY(QVariantList costs READ costs NOTIFY changed)
  Q_PROPERTY(QString sortKey READ sortKey WRITE setSortKey NOTIFY changed)
  // [{number, ago, step, gpu, cause}], the newest first.
  Q_PROPERTY(QVariantList slowSteps READ slowSteps NOTIFY changed)
  // The step looked at (0: the last second).
  Q_PROPERTY(qulonglong pickedStep READ pickedStep NOTIFY changed)
  Q_PROPERTY(bool paused READ paused WRITE setPaused NOTIFY changed)

public:
  // Rows of theme.color.performance.parts.
  static constexpr int kColors = 7;

  explicit PhPerformanceModel(PhSelectionModel *selection,
                              QObject *parent = nullptr);
  ~PhPerformanceModel() override;

  QVariantList scenes() const { return _scenes; }
  int sceneRow() const { return _sceneRow; }
  QVariantMap summary() const { return _summary; }
  QVariantList parts() const { return _parts; }
  QVariantList costs() const { return _costRows; }
  QString sortKey() const { return _sortKey; }
  void setSortKey(const QString &key);
  QVariantList slowSteps() const { return _slowRows; }
  qulonglong pickedStep() const { return _picked; }
  bool paused() const { return _paused; }
  void setPaused(bool paused);

  // The scene the editor is about, shown until another is chosen here.
  void setSceneId(const std::string &sceneId);
  Q_INVOKABLE void chooseScene(int row);

  // Measures while `widget` is shown.
  void follow(QWidget *widget);
  void setActive(bool active);
  bool isActive() const { return _timer.isActive(); }

  Q_INVOKABLE void refresh();
  // Looks at one step, and holds still for it; 0 goes back to the last second.
  Q_INVOKABLE void pickStep(qulonglong number);
  Q_INVOKABLE void clear();
  // Selects the object in the editor; a component's node for a component.
  Q_INVOKABLE void selectObject(const QString &id);

  // As text: a line for each step, or for each object.
  QString stepsCsv() const;
  QString costsCsv() const;
  // Asks where to, and writes it. `what`: "steps" or "objects".
  Q_INVOKABLE void exportCsv(const QString &what);

  // For the chart: the steps that are kept, the oldest first.
  const std::deque<PhStepRecord> &steps() const { return _steps; }
  const PhStepRecord *findStep(qulonglong number) const;
  // What of it goes to each color.
  static std::array<float, kColors> colored(const PhStepRecord &step);
  // "Frame 1234: 18.2 ms, drawing 12.0 ms": what the chart says of a step.
  Q_INVOKABLE QString stepText(qulonglong number) const;

signals:
  void changed();
  void exportFailed(const QString &message);

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  struct Label {
    QString name;
    std::string nodeId; // what to select; empty: nothing
    bool isGraphNode = false;
  };

  std::string shownSceneId() const;
  void readScene();
  void readLabels();
  void forgetScene();
  Label labelOf(const PhStepCost &cost) const;
  QString causeOf(const PhSlowStep &slow) const;
  void describe();

  PhSelectionModel *_selection;
  QTimer _timer;
  std::unique_ptr<PhStepProfile::Watch> _watch;
  std::unique_ptr<PhGpuMeter::Watch> _gpuWatch;

  std::string _activeSceneId;
  std::string _chosenSceneId;
  std::string _readSceneId; // whose steps these are
  bool _paused = false;
  qulonglong _picked = 0;
  QString _sortKey = QStringLiteral("total");

  std::deque<PhStepRecord> _steps;
  std::vector<PhStepCost> _costs;
  std::vector<PhSlowStep> _slow;
  QHash<QString, Label> _labels;

  QVariantList _scenes;
  int _sceneRow = -1;
  bool _scenePaused = false;
  QVariantMap _summary;
  QVariantList _parts;
  QVariantList _costRows;
  QVariantList _slowRows;
};
