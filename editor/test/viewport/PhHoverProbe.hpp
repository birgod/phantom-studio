#pragma once

#include <core/PhObject.hpp>
#include <scene/PhSceneObjectDirectory.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <QCoreApplication>
#include <QHoverEvent>
#include <QQuickItem>
#include <algorithm>
#include <functional>
#include <future>
#include <string>

// Whether a scene that stands still is drawn again for a pointer that moves
// over a view of it.
//
// A name given behind the scene's back is published with the next step that
// takes the scene to have changed, which is one that draws it.
class PhHoverProbe {
public:
  // `marked`: something of the scene to give names to.
  PhHoverProbe(PhSceneRuntime &runtime, QQuickItem &view, PhObject &marked)
      : _runtime(runtime), _view(view), _marked(marked) {
    settle();
  }

  // To the scene, back to the view, and the same for what the view then asks.
  void settle() {
    for (int i = 0; i < 4; ++i) {
      std::promise<void> there;
      _runtime.postLook([&there](PhScene &) {
        there.set_value();
        return false;
      });
      if (!_runtime.isThreaded())
        _runtime.update();
      there.get_future().wait();
      QCoreApplication::processEvents();
    }
  }

  bool isDrawnFor(const QPointF &at) {
    const std::string name = "Move " + std::to_string(++_moves);
    _runtime.postLook([this, name](PhScene &) {
      _marked.setName(name);
      return false;
    });
    settle();
    if (beforeMove)
      _runtime.postLook([this](PhScene &) {
        beforeMove();
        return false;
      });
    QHoverEvent move(QEvent::HoverMove, at, at, at);
    QCoreApplication::sendEvent(&_view, &move);
    settle();
    const auto directory = _runtime.latestObjectDirectory();
    return std::ranges::any_of(directory->objects, [&](const auto &object) {
      return object.name == name;
    });
  }

  // Done on the scene's thread right before the scene is told of the move.
  std::function<void()> beforeMove;

private:
  PhSceneRuntime &_runtime;
  QQuickItem &_view;
  PhObject &_marked;
  int _moves = 0;
};
