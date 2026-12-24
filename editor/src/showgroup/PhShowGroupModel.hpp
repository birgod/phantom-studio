#pragma once

#include <network/PhShowGroup.hpp>

#include <QObject>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <vector>

class QWidget;

// What the Show Group panel shows: the machines that play this show together,
// how far their clocks are apart, and how each of them is doing.
class PhShowGroupModel : public QObject {
  Q_OBJECT
  // Whether this machine is in a group at all.
  Q_PROPERTY(bool active READ isOn NOTIFY changed)
  // In words; level: 0 all well, 1 to look into, 2 it does not work.
  Q_PROPERTY(QString status READ status NOTIFY changed)
  Q_PROPERTY(int level READ level NOTIFY changed)
  // [{name, here, role, address, clock, clockTip, rate, dropped, scenes, state,
  //   level}], this machine first.
  Q_PROPERTY(QVariantList machines READ machines NOTIFY changed)

public:
  explicit PhShowGroupModel(QObject *parent = nullptr);

  bool isOn() const { return _isOn; }
  QString status() const { return _status; }
  int level() const { return _level; }
  QVariantList machines() const { return _machines; }

  // Asks while `widget` is shown.
  void follow(QWidget *widget);
  void setActive(bool active);

  Q_INVOKABLE void refresh();
  // A row for each, as the panel takes them.
  static QVariantList rowsOf(const std::vector<PhShowMachine> &machines);

signals:
  void changed();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  QTimer _timer;
  bool _isOn = false;
  QString _status;
  int _level = 0;
  QVariantList _machines;
};
