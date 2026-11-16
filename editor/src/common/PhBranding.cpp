#include "common/PhBranding.hpp"

namespace PhBranding {

QIcon appIcon() {
  QIcon icon;
  // addFile is lazy, so listing every size costs nothing until one is drawn.
  for (const int size : {16, 24, 32, 48, 64, 128, 256, 512})
    icon.addFile(QStringLiteral(":/branding/icons/icon-%1.png").arg(size),
                 QSize(size, size));
  return icon;
}

} // namespace PhBranding
