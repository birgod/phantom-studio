#pragma once

#include <QObject>
#include <QTimer>

// Moves each window's composition onto the other Vulkan frame slot now and
// then, so what Qt queued for that slot is applied and freed.
//
// Qt 6.12's Vulkan QRhi applies a dynamic buffer's update to the other frame
// slot only when the buffer is next used in that slot, and the one slot
// counter is advanced both by the offscreen frames the QQuickWidget panels
// render in and by the window's composition. A window where one panel keeps
// redrawing (a live view, behind other windows) alternates the two, so the
// composition always lands on the same slot and its uniform updates for the
// other pile up: 1.5 MB/s, 16 GB after three hours, swapped out and applied
// all at once when the window was raised. An empty offscreen frame moves the
// composition to the other slot.
class PhRhiSlotFlip : public QObject {
public:
  PhRhiSlotFlip();

private:
  void flip();

  QTimer _timer;
};
