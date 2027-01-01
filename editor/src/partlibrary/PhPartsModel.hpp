#pragma once

#include "common/PhEditorApi.hpp"

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>

class QWidget;

// What the Parts panel shows: the parts of the library (PhPartLibrary), to be
// dragged into a scene.
class PH_EDITOR_API PhPartsModel : public QObject {
  Q_OBJECT
  // [{id, name, description, tags, own, is3d, picture, prefab}], those that fit
  // `search` and have `tag`.
  Q_PROPERTY(QVariantList parts READ parts NOTIFY changed)
  Q_PROPERTY(QString search READ search WRITE setSearch NOTIFY changed)
  // The tags that several parts have, the most used ones first.
  Q_PROPERTY(QStringList tags READ tags NOTIFY changed)
  // The one of those that is chosen; empty for none.
  Q_PROPERTY(QString tag READ tag WRITE setTag NOTIFY changed)
  // Whether there is any at all, whatever is searched for.
  Q_PROPERTY(bool empty READ isEmpty NOTIFY changed)

public:
  explicit PhPartsModel(QObject *parent = nullptr);

  QVariantList parts() const { return _parts; }
  QString search() const { return _search; }
  void setSearch(const QString &words);
  QStringList tags() const { return _tags; }
  QString tag() const { return _tag; }
  void setTag(const QString &tag);
  bool isEmpty() const { return _isEmpty; }

  // Reads the library when `widget` comes up.
  void follow(QWidget *widget);
  // Asks for a name first, and before one of the user's is replaced. Whether
  // there is another part now.
  bool save(const QString &prefab, const QString &name, QWidget *parent);

  Q_INVOKABLE void refresh();
  Q_INVOKABLE void showContextMenu(const QString &id);
  // Puts it among the project's assets, where a component that takes a prefab
  // finds it.
  Q_INVOKABLE void addToProject(const QString &id);

signals:
  void changed();
  // The prefab in the project.
  void added(const QString &path);

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void removeAfterAsking(const QString &id, const QString &name);

  QVariantList _parts;
  QString _search;
  QStringList _tags;
  QString _tag;
  bool _isEmpty = true;
};
