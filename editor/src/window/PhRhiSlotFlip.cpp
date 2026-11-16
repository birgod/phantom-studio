#include "window/PhRhiSlotFlip.hpp"

#include <QApplication>
#include <QQuickWidget>
#include <QQuickWindow>
#include <QSet>

#include <rhi/qrhi.h>

PhRhiSlotFlip::PhRhiSlotFlip() {
  _timer.setInterval(1000);
  connect(&_timer, &QTimer::timeout, this, &PhRhiSlotFlip::flip);
  _timer.start();
}

void PhRhiSlotFlip::flip() {
  // A window's panels share the window's QRhi.
  QSet<QRhi *> flipped;
  for (QWidget *window : QApplication::topLevelWidgets()) {
    if (!window->isVisible())
      continue;
    for (QQuickWidget *panel : window->findChildren<QQuickWidget *>()) {
      QQuickWindow *quick = panel->quickWindow();
      QRhi *rhi = quick ? quick->rhi() : nullptr;
      if (!rhi || rhi->backend() != QRhi::Vulkan || rhi->isRecordingFrame() ||
          flipped.contains(rhi))
        continue;
      flipped.insert(rhi);
      QRhiCommandBuffer *commands = nullptr;
      if (rhi->beginOffscreenFrame(&commands) == QRhi::FrameOpSuccess)
        rhi->endOffscreenFrame();
    }
  }
}
