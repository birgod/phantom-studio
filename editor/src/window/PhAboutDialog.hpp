#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>

class QWidget;

// Backs AboutDialog.qml: the build stamp, plus the one action the form needs.
// Exposed as `about`.
class PhAboutModel : public QObject {
  Q_OBJECT
  Q_PROPERTY(QString name READ name CONSTANT)
  Q_PROPERTY(QString version READ version CONSTANT)
  Q_PROPERTY(QString commit READ commit CONSTANT)
  // "0.0.1#a1b2c3d"
  Q_PROPERTY(QString buildStamp READ buildStamp CONSTANT)
  Q_PROPERTY(QString copyright READ copyright CONSTANT)
  // [{plugin, name, spdx, hasText}] -- every [[license]] the loaded plugins
  // declare, theirs and their bundled libraries'. Collected here rather than
  // maintained by hand, so a plugin that ships a licence is credited by
  // declaring it and nothing else.
  Q_PROPERTY(QVariantList licenses READ licenses CONSTANT)

public:
  using QObject::QObject;

  QString name() const;
  QString version() const;
  QString commit() const;
  QString buildStamp() const;
  QString copyright() const;
  QVariantList licenses() const;

  // The declared licence file's text, read from the plugin's bundle. Empty
  // when the entry names no file or the file is unreadable.
  Q_INVOKABLE QString licenseText(int index) const;

  Q_INVOKABLE void close();

signals:
  void closeRequested();
};

// Opens the About window: a small native modal QDialog hosting AboutDialog.qml,
// in the editor's "Qt Native + QML" shape.
void phShowAboutDialog(QWidget *parent);
