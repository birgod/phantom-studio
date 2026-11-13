#pragma once

#include <QObject>
#include <QPointer>
#include <QWidget>
#include <vector>

// Stops a top-level window composing while the platform says nobody can see
// it, and repaints it whole when it is seen again.
//
// Qt composes a widget window whenever one of its widgets updates, seen or
// not: a QQuickWidget panel asks for a repaint after every frame it renders.
// On Wayland a covered window gets no frame callbacks, Qt marks it unexposed,
// and the RHI backing store keeps composing into it. Each composition queues
// uniform updates for the Vulkan frame slot that is not running, and they are
// only applied (and freed) once frames are presented again: an editor left
// behind other windows for three hours held 16 GB of them, all swapped out,
// and hung while they were applied when it was raised.
class PhUnexposedWindowPause : public QObject {
public:
  PhUnexposedWindowPause();
  ~PhUnexposedWindowPause() override;

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  // The windows paused here, so only what was paused here is resumed.
  std::vector<QPointer<QWidget>> _paused;
};
