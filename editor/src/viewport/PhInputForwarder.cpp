#include "viewport/PhInputForwarder.hpp"

#include "PhEditor.hpp"
#include "viewport/PhInputTranslator.hpp"
#include "viewport/PhSceneView.hpp"
#include <PhEngine.hpp>
#include <input/PhInputServer.hpp>

#include <QCursor>
#include <QGuiApplication>
#include <QInputMethodQueryEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QWheelEvent>

namespace {

PhInputServer *inputServer() {
  return PhEditor::engine().findSubsystem<PhInputServer>();
}

// Whether keys are going into a text field: anything that takes text input
// answers ImEnabled. Typing a name is not playing the show.
bool focusTakesText() {
  QObject *focus = QGuiApplication::focusObject();
  if (!focus)
    return false;
  QInputMethodQueryEvent query(Qt::ImEnabled);
  QCoreApplication::sendEvent(focus, &query);
  return query.value(Qt::ImEnabled).toBool();
}

// A view that has the input reports its own keys (View scope).
bool focusIsCapturingView() {
  auto *view = qobject_cast<PhSceneView *>(QGuiApplication::focusObject());
  return view && view->inputCaptured();
}

} // namespace

PhInputForwarder::PhInputForwarder(QObject *parent) : QObject(parent) {
  qApp->installEventFilter(this);
  // The pointer is sampled rather than followed by its events: a widget that
  // does not track the mouse gets no move events, and the cursor crossing
  // between windows is not an event of any one of them.
  _cursorTimer.setInterval(8);
  connect(&_cursorTimer, &QTimer::timeout, this,
          &PhInputForwarder::sampleCursor);
  _cursorTimer.start();
  connect(qApp, &QGuiApplication::applicationStateChanged, this,
          [this](Qt::ApplicationState state) {
            if (state != Qt::ApplicationActive)
              letGo();
          });
  // Keys held when focus goes into a text field are released there, unseen.
  connect(qApp, &QGuiApplication::focusObjectChanged, this, [this](QObject *) {
    if (focusTakesText())
      letGo();
  });
}

PhInputForwarder::~PhInputForwarder() {
  qApp->removeEventFilter(this);
  letGo();
}

void PhInputForwarder::letGo() {
  if (auto *server = inputServer()) {
    server->releaseKeys(PhInputScope::Application);
    server->releasePointer(PhInputScope::Application);
  }
  _hasCursor = false;
}

bool PhInputForwarder::eventFilter(QObject *watched, QEvent *event) {
  const QEvent::Type type = event->type();
  const bool input = type == QEvent::KeyPress || type == QEvent::KeyRelease ||
                     type == QEvent::MouseButtonPress ||
                     type == QEvent::MouseButtonRelease ||
                     type == QEvent::Wheel;
  if (!input)
    return QObject::eventFilter(watched, event);
  const auto *inputEvent = static_cast<const QInputEvent *>(event);
  if (event == _lastEvent && inputEvent->timestamp() == _lastTimestamp &&
      type == _lastType)
    return false;
  _lastEvent = event;
  _lastTimestamp = inputEvent->timestamp();
  _lastType = type;

  auto *server = inputServer();
  if (!server)
    return false;
  switch (type) {
  case QEvent::KeyPress:
  case QEvent::KeyRelease:
    forwardKey(static_cast<const QKeyEvent *>(event), type == QEvent::KeyPress);
    break;
  case QEvent::MouseButtonPress:
  case QEvent::MouseButtonRelease: {
    const auto *mouse = static_cast<const QMouseEvent *>(event);
    PhPointerRecord record;
    record.kind = type == QEvent::MouseButtonPress
                      ? PhPointerRecord::Kind::Press
                      : PhPointerRecord::Kind::Release;
    record.button = PhInputTranslator::toPhMouseButton(mouse->button());
    record.hasPosition = true;
    record.x = static_cast<float>(mouse->globalPosition().x());
    record.y = static_cast<float>(mouse->globalPosition().y());
    server->submitPointer(PhInputScope::Application, record);
    break;
  }
  case QEvent::Wheel: {
    const auto *wheel = static_cast<const QWheelEvent *>(event);
    PhPointerRecord record;
    record.kind = PhPointerRecord::Kind::Wheel;
    // In notches: a mouse wheel's step is 120 eighths of a degree.
    record.dx = static_cast<float>(wheel->angleDelta().x()) / 120.0f;
    record.dy = static_cast<float>(wheel->angleDelta().y()) / 120.0f;
    server->submitPointer(PhInputScope::Application, record);
    break;
  }
  default:
    break;
  }
  return false;
}

void PhInputForwarder::forwardKey(const QKeyEvent *event, bool press) {
  // Held down, X11 sends a release before each repeated press; only the
  // press says anything.
  if (!press && event->isAutoRepeat())
    return;
  const PhKey key = PhInputTranslator::toPhKey(event);
  if (key == PhKey::None)
    return;
  // A release still counts in a text field: the key went down outside it.
  if (focusIsCapturingView() || (press && focusTakesText()))
    return;
  inputServer()->submitKey(PhInputScope::Application, key,
                           !press ? PhKeyRecord::Action::Release
                           : event->isAutoRepeat()
                               ? PhKeyRecord::Action::Repeat
                               : PhKeyRecord::Action::Press);
}

void PhInputForwarder::sampleCursor() {
  if (QGuiApplication::applicationState() != Qt::ApplicationActive)
    return;
  auto *server = inputServer();
  if (!server)
    return;
  const QPoint position = QCursor::pos();
  if (_hasCursor && position == _cursor)
    return;
  PhPointerRecord record;
  record.kind = PhPointerRecord::Kind::Move;
  record.hasPosition = true;
  record.x = static_cast<float>(position.x());
  record.y = static_cast<float>(position.y());
  if (_hasCursor) {
    record.dx = static_cast<float>(position.x() - _cursor.x());
    record.dy = static_cast<float>(position.y() - _cursor.y());
  }
  _cursor = position;
  _hasCursor = true;
  server->submitPointer(PhInputScope::Application, record);
}
