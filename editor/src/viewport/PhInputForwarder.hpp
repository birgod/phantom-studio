#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QPoint>
#include <QTimer>

class QKeyEvent;

// Hands the engine what is typed and clicked at the application (Application
// scope): every key and button that reaches any of its windows, except keys
// going into a text field, and where the pointer is while the application is
// in front. A view that has taken the input over reports its own (View
// scope, PhSceneView::inputCaptured), so a key there is not sent twice.
//
// It only watches: nothing is consumed, and the editor's own shortcuts work
// as before.
class PhInputForwarder : public QObject {
  Q_OBJECT

public:
  explicit PhInputForwarder(QObject *parent = nullptr);
  ~PhInputForwarder() override;

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void forwardKey(const QKeyEvent *event, bool press);
  void sampleCursor();
  void letGo();

  // An event that is not taken is offered to the receiver's parents, and the
  // filter sees each offer: only the first is the event.
  const QEvent *_lastEvent = nullptr;
  ulong _lastTimestamp = 0;
  int _lastType = 0;

  QTimer _cursorTimer;
  QPoint _cursor;
  bool _hasCursor = false;
};
