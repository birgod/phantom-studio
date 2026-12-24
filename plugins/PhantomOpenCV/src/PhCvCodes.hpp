#pragma once

#include "PhCvMarkers.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhImage;

// A text a camera can read: a QR code, or the barcode on goods.
struct PhCvCode {
  std::string text;
  std::string kind; // "QR", "EAN_13", "EAN_8", "UPC_A", "UPC_E"
  PhCvQuad quad;
};

struct PhCvCodeOptions {
  bool qrCodes = true;
  bool barcodes = true;
  // Looks for QR codes in the picture this many times as large, too: for ones
  // whose squares are only 2 or 3 pixels. It takes that much squared longer.
  int enlarge = 1;
};

// The codes in a picture that can be read, the largest first. Their text is
// UTF-8; one that is not is taken for Shift_JIS, as older ones in Japan are.
std::vector<PhCvCode> phCvFindCodes(const PhImage &picture,
                                    const PhCvCodeOptions &options);

// How much of a QR code may be dirty or hidden: about 7, 15, 25 and 30 %.
enum class PhCvQrCorrection : uint8_t { Low, Medium, Quartile, High };

// A text (UTF-8) as a QR code (RGBA8), each of its squares `pixels` wide, with
// `margin` white squares round it: 4 is what readers are promised. Null for no
// text, and for one that is too long.
std::shared_ptr<PhImage> phCvQrImage(const std::string &text,
                                     PhCvQrCorrection correction, int pixels,
                                     int margin);
