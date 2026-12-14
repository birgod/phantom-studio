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
  Q_PROPERTY(QString buildStamp READ buildStamp CONSTANT)
  Q_PROPERTY(QString copyright READ copyright CONSTANT)
  // [{component, name, spdx, hasText}] -- the application's licences
  // (exe://licenses/index.toml), then every [[license]] in the manifest of
  // each plugin found, which its bundle carries with the texts. Both are
  // derived at build time (tools/licenses/collect.py), so a plugin installed
  // from a .phplugin is credited by being there.
  Q_PROPERTY(QVariantList licenses READ licenses CONSTANT)

public:
  using QObject::QObject;

  QString name() const;
  QString version() const;
  QString commit() const;
  QString buildStamp() const;
  QString copyright() const;
  QVariantList licenses() const;

  // The entry's licence file's text, read from beside the application or
  // from the plugin's bundle. Empty when the entry names no file or the file
  // is unreadable.
  Q_INVOKABLE QString licenseText(int index) const;

  Q_INVOKABLE void close();

signals:
  void closeRequested();
};

// Opens the About window: a small native modal QDialog hosting AboutDialog.qml,
// in the editor's "Qt Native + QML" shape.
void phShowAboutDialog(QWidget *parent);
