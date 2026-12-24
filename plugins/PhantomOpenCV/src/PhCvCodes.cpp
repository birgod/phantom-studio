#include "PhCvCodes.hpp"

#include <core/PhCharset.hpp>
#include <core/PhImage.hpp>
#include <core/PhImageOps.hpp>
#include <core/PhLog.hpp>
#include "PhCvImage.hpp"

#include <algorithm>

#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect.hpp>
#include <opencv2/objdetect/barcode.hpp>

namespace {

// White squares OpenCV leaves round a QR code of its own.
constexpr int kOwnMargin = 2;
// The size OpenCV writes wrongly, and the squares across it.
constexpr int kBrokenVersion = 21;
constexpr int kBrokenAcross = 17 + 4 * kBrokenVersion;

std::string readable(const std::string &bytes) {
  if (phIsValidUtf8(bytes))
    return bytes;
  return phToUtf8(bytes, "Shift_JIS").value_or(phValidUtf8(bytes));
}

// Adds one unless it was found already, in the picture at another size.
void add(std::vector<PhCvCode> &codes, PhCvCode code) {
  const PhVector2f centre = code.quad.centre();
  for (const PhCvCode &other : codes)
    if (other.text == code.text && other.kind == code.kind &&
        (other.quad.centre() - centre).norm() < 0.5f * other.quad.size())
      return;
  codes.push_back(std::move(code));
}

void findQrCodes(const cv::Mat &grey, int enlarge,
                 std::vector<PhCvCode> &codes) {
  cv::Mat picture = grey;
  if (enlarge > 1)
    cv::resize(grey, picture, cv::Size(), enlarge, enlarge, cv::INTER_CUBIC);
  std::vector<std::string> texts;
  std::vector<cv::Point2f> corners;
  cv::QRCodeDetectorAruco().detectAndDecodeMulti(picture, texts, corners);
  for (size_t i = 0; i < texts.size() && corners.size() >= 4 * (i + 1); ++i) {
    if (texts[i].empty())
      continue; // seen, but not read
    PhCvCode code{readable(texts[i]), "QR", {}};
    for (size_t c = 0; c < 4; ++c) {
      const cv::Point2f &p = corners[4 * i + c];
      const float scale = static_cast<float>(enlarge);
      code.quad.corners[c] =
          PhVector2f((p.x + 0.5f) / scale - 0.5f, (p.y + 0.5f) / scale - 0.5f);
    }
    add(codes, std::move(code));
  }
}

void findBarcodes(const cv::Mat &grey, std::vector<PhCvCode> &codes) {
  std::vector<std::string> texts, kinds;
  std::vector<cv::Point2f> corners;
  cv::barcode::BarcodeDetector().detectAndDecodeWithType(grey, texts, kinds,
                                                         corners);
  for (size_t i = 0;
       i < texts.size() && i < kinds.size() && corners.size() >= 4 * (i + 1);
       ++i) {
    if (texts[i].empty())
      continue;
    PhCvCode code{texts[i], kinds[i], {}};
    // From its bottom left on.
    for (size_t c = 0; c < 4; ++c) {
      const cv::Point2f &p = corners[4 * i + (c + 1) % 4];
      code.quad.corners[c] = PhVector2f(p.x, p.y);
    }
    add(codes, std::move(code));
  }
}

} // namespace

std::vector<PhCvCode> phCvFindCodes(const PhImage &picture,
                                    const PhCvCodeOptions &options) {
  std::vector<PhCvCode> codes;
  const auto grey = PhImageOps::convert(picture, PhPixelFormat::R8);
  if (!grey)
    return codes;
  const cv::Mat mat = PhCv::toMat(*grey);
  // One that fails does not take what the others found with it.
  const auto look = [](auto &&find) {
    try {
      find();
    } catch (const cv::Exception &e) {
      PH_LOG_WARN("Could not look for codes: {}", e.err);
    }
  };
  if (options.qrCodes) {
    look([&] { findQrCodes(mat, 1, codes); });
    if (options.enlarge > 1)
      look([&] { findQrCodes(mat, options.enlarge, codes); });
  }
  if (options.barcodes)
    look([&] { findBarcodes(mat, codes); });
  std::ranges::stable_sort(codes, [](const auto &a, const auto &b) {
    return a.quad.size() > b.quad.size();
  });
  return codes;
}

std::shared_ptr<PhImage> phCvQrImage(const std::string &text,
                                     PhCvQrCorrection correction, int pixels,
                                     int margin) {
  if (text.empty() || pixels < 1 || margin < 0)
    return nullptr;
  cv::QRCodeEncoder::Params parameters;
  parameters.correction_level =
      static_cast<cv::QRCodeEncoder::CorrectionLevel>(correction);
  cv::Mat code;
  try {
    cv::QRCodeEncoder::create(parameters)->encode(text, code);
    if (code.cols - 2 * kOwnMargin == kBrokenAcross) {
      parameters.version = kBrokenVersion + 1;
      cv::QRCodeEncoder::create(parameters)->encode(text, code);
    }
  } catch (const cv::Exception &) {
    return nullptr; // too long
  }
  if (code.cols <= 2 * kOwnMargin)
    return nullptr;
  code = code(cv::Rect(kOwnMargin, kOwnMargin, code.cols - 2 * kOwnMargin,
                       code.rows - 2 * kOwnMargin));
  cv::copyMakeBorder(code, code, margin, margin, margin, margin,
                     cv::BORDER_CONSTANT | cv::BORDER_ISOLATED,
                     cv::Scalar(255));
  cv::resize(code, code, cv::Size(), pixels, pixels, cv::INTER_NEAREST);
  const auto grey = PhCv::toImage(code);
  return grey ? PhImageOps::convert(*grey, PhPixelFormat::RGBA8) : nullptr;
}
