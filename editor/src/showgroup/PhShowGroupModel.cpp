#include "showgroup/PhShowGroupModel.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <network/PhShowGroupServer.hpp>

#include <QEvent>
#include <QVariantMap>
#include <QWidget>
#include <algorithm>
#include <cmath>
#include <utility>

namespace {

// What a frame more or less begins to show at.
constexpr double kClockToLookInto = 4.0; // ms

QString milliseconds(double ms) {
  return QStringLiteral("%1 ms").arg(ms, 0, 'f', ms < 10.0 ? 2 : 0);
}

QString ago(double seconds) {
  return seconds < 90.0
             ? PhShowGroupModel::tr("%1 s ago").arg(std::lround(seconds))
             : PhShowGroupModel::tr("%1 min ago")
                   .arg(std::lround(seconds / 60.0));
}

} // namespace

PhShowGroupModel::PhShowGroupModel(QObject *parent) : QObject(parent) {
  _timer.setInterval(500);
  connect(&_timer, &QTimer::timeout, this, &PhShowGroupModel::refresh);
}

void PhShowGroupModel::follow(QWidget *widget) {
  widget->installEventFilter(this);
  setActive(widget->isVisible());
}

bool PhShowGroupModel::eventFilter(QObject *watched, QEvent *event) {
  if (event->type() == QEvent::Show)
    setActive(true);
  else if (event->type() == QEvent::Hide)
    setActive(false);
  return QObject::eventFilter(watched, event);
}

void PhShowGroupModel::setActive(bool active) {
  if (active == _timer.isActive())
    return;
  if (!active) {
    _timer.stop();
    return;
  }
  _timer.start();
  refresh();
}

QVariantList
PhShowGroupModel::rowsOf(const std::vector<PhShowMachine> &machines) {
  QVariantList rows;
  for (const PhShowMachine &machine : machines) {
    const PhShowCondition &now = machine.condition;
    const bool leads = machine.role == PhShowRole::Leader;
    int level = 0;
    QString state = tr("Well");
    if (!machine.isPresent) {
      level = 2;
      state = tr("Gone; last heard from %1").arg(ago(machine.heardAgo));
    } else if (!machine.remark.empty()) {
      level = 1;
      state = QString::fromStdString(machine.remark);
    } else if (!leads && machine.clockMs < 0.0) {
      level = 1;
      state = tr("Its clock is not known yet");
    } else if (machine.clockMs > kClockToLookInto) {
      level = 1;
      state = tr("Its clock may be off");
    } else if (now.isLate) {
      level = 1;
      state = tr("It does not keep up");
    } else if (now.scenes == 0) {
      state = tr("Nothing plays");
    }
    const bool known = machine.isPresent && !leads && machine.clockMs >= 0.0;
    rows.append(QVariantMap{
        {"name", QString::fromStdString(machine.name)},
        {"here", machine.isHere},
        {"role", leads ? tr("Leader") : tr("Follower")},
        {"address", QString::fromStdString(machine.address)},
        {"clock", known ? QStringLiteral("± ") + milliseconds(machine.clockMs)
                        : QString()},
        {"clockTip",
         known ? tr("No further than this from the leader's clock. A question "
                    "to it and the answer take %1.")
                     .arg(milliseconds(std::max(0.0, machine.roundTripMs)))
               : QString()},
        {"rate", machine.isPresent && now.scenes > 0
                     ? tr("%1 of %2")
                           .arg(now.fps, 0, 'f', 1)
                           .arg(now.targetFps, 0, 'f', 0)
                     : QString()},
        {"dropped",
         machine.isPresent ? QString::number(now.dropped) : QString()},
        {"state", state},
        {"level", level},
    });
  }
  return rows;
}

void PhShowGroupModel::refresh() {
  bool isOn = false;
  int level = 0;
  QString status;
  QVariantList machines;
  if (const auto *show =
          PhEditor::engine().findSubsystem<PhShowGroupServer>()) {
    const PhShowGroupState state = show->state();
    isOn = state != PhShowGroupState::Off;
    status = QString::fromStdString(show->status());
    machines = rowsOf(show->machines());
    level =
        state == PhShowGroupState::Failed ? 2
        : state == PhShowGroupState::Looking || state == PhShowGroupState::Alone
            ? 1
            : 0;
    if (const auto group = show->group();
        group && level == 0 && !group->problem().empty())
      level = 1;
  }
  if (isOn == _isOn && status == _status && level == _level &&
      machines == _machines)
    return;
  _isOn = isOn;
  _status = std::move(status);
  _level = level;
  _machines = std::move(machines);
  emit changed();
}
