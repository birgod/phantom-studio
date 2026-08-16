#pragma once

#include <QAbstractListModel>
#include <QObject>
#include <QString>
#include <string>
#include <vector>

class PhSceneServer;
class PhSelectionModel;
class PhCommandServer;

/**
 * @brief The routing table: which screen exists, and what feeds it
 *
 * One flat list across every open output scene -- screen rows with their source
 * rows under them -- so "what is going where" is one thing to read rather than
 * a hunt through node properties. It is the list half of the output editor; the
 * picture half is the output scene's own viewport, where placement, warp and
 * edge blend are the 2D tools that already exist.
 *
 * **Nothing here is edited by dragging.** Every change goes through a native
 * menu or dialog and then a refresh. That is deliberate: a model that publishes
 * whole rows cannot support in-place dragging (the value is redrawn from the
 * model mid-gesture and snaps back), and two earlier output panels died of
 * exactly that. Dragging belongs in the viewport, where the engine draws.
 *
 * Rows are read from each runtime's published object directory -- the same
 * readonly view PhOutputServer uses -- so this never touches a scene object.
 */
class PhOutputRoutingModel : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(bool outputEnabled READ outputEnabled WRITE setOutputEnabled NOTIFY
                 outputStateChanged)
  Q_PROPERTY(bool hasOutputScene READ hasOutputScene NOTIFY routingChanged)
  Q_PROPERTY(QString summary READ summary NOTIFY routingChanged)

public:
  enum Roles {
    KindRole = Qt::UserRole + 1, // "screen" | "source"
    NameRole,
    ObjectIdRole,
    SceneIdRole,
    DetailRole,  // source description, or the screen's target
    StatusRole,  // where a screen lands on this machine, or "" for a source
    RunningRole, // the screen currently has a live target
  };

  explicit PhOutputRoutingModel(QObject *parent = nullptr);

  void setSceneServer(PhSceneServer *ss);
  void setSelectionModel(PhSelectionModel *selection);
  void setCommandServer(PhCommandServer *cs);

  int rowCount(const QModelIndex &parent = {}) const override;
  QVariant data(const QModelIndex &index, int role) const override;
  QHash<int, QByteArray> roleNames() const override;

  bool outputEnabled() const;
  void setOutputEnabled(bool enabled);
  bool hasOutputScene() const;
  QString summary() const;

  // Re-read the open output scenes. Cheap: they are small, and the rows only
  // change when someone adds a screen or picks a source.
  Q_INVOKABLE void refresh();

  // Selecting a row selects the object, so the property panel and the viewport
  // follow -- the panel reports picks to the shared hub like everything else.
  Q_INVOKABLE void selectRow(int row);

  // Add a screen to an output scene (asking which when several are open), and
  // a source to a screen. Both create a node carrying the component, which is
  // the same thing the outliner's preset menu does.
  Q_INVOKABLE void addScreen();
  Q_INVOKABLE void addSource(int row);
  Q_INVOKABLE void removeRow(int row);

  // Native menus: every menu in this editor is a QMenu at the cursor, because
  // a QtQuick popup inside a QQuickWidget lands in the wrong place.
  Q_INVOKABLE void showRowMenu(int row);
  Q_INVOKABLE void showTargetMenu(int row);
  Q_INVOKABLE void showDisplayMenu(int row);
  Q_INVOKABLE void showSourceMenu(int row);

signals:
  void routingChanged();
  void outputStateChanged();

private:
  struct Row {
    QString kind;
    QString name;
    std::string objectId;  // the node carrying the component
    std::string sceneId;   // the output scene it lives in
    QString detail;
    QString status;
    bool running = false;
  };

  // Every canvas of every open content scene, as pick-a-source choices.
  struct CanvasChoice {
    QString label;
    std::string scenePath;
    std::string canvasId;
  };
  std::vector<CanvasChoice> canvasChoices() const;

  void setProperty(const std::string &sceneId, const std::string &objectId,
                   const std::string &componentType, const std::string &name,
                   const class PhVariant &value);
  void syncOutputs();

  PhSceneServer *_ss = nullptr;
  PhSelectionModel *_selection = nullptr;
  PhCommandServer *_cs = nullptr;
  std::vector<Row> _rows;
};
