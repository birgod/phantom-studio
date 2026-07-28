#pragma once

#include <QObject>
#include <QString>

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

public:
  using QObject::QObject;

  QString name() const;
  QString version() const;
  QString commit() const;
  QString buildStamp() const;

  Q_INVOKABLE void close();

signals:
  void closeRequested();
};

// Opens the About window: a small native modal QDialog hosting AboutDialog.qml,
// in the editor's "Qt Native + QML" shape.
void phShowAboutDialog(QWidget *parent);
