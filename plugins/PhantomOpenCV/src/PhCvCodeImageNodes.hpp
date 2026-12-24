#pragma once

#include <graph/PhGraphNode.hpp>
#include "PhCvCodes.hpp"
#include "PhCvMarkers.hpp"

#include <string>

// A marker Find Markers finds, to print or to show: the id in `marker`, or that
// of the property when none is wired.
class PhCvMakeMarkerNode : public PhGraphNode {
private:
  PhCvMarkerSet _set = PhCvMarkerSet::Aruco4x4_50;
  int _marker = 0;
  int _pixels = 32;
  int _margin = 1;

public:
  PhCvMakeMarkerNode();

  PhCvMarkerSet markerSet() const { return _set; }
  void setMarkerSet(PhCvMarkerSet set);
  int marker() const { return _marker; }
  void setMarker(int id);
  int pixels() const { return _pixels; }
  void setPixels(int pixels);
  int margin() const { return _margin; }
  void setMargin(int squares);

  void process() override;
};

// A text as a QR code, for a phone or Find Codes to read: what comes in `text`,
// or the property's when none is wired.
class PhCvMakeQrCodeNode : public PhGraphNode {
private:
  std::string _text;
  PhCvQrCorrection _correction = PhCvQrCorrection::Medium;
  int _pixels = 16;
  int _margin = 4;

public:
  PhCvMakeQrCodeNode();

  std::string text() const { return _text; }
  void setText(const std::string &text);
  PhCvQrCorrection correction() const { return _correction; }
  void setCorrection(PhCvQrCorrection correction);
  int pixels() const { return _pixels; }
  void setPixels(int pixels);
  int margin() const { return _margin; }
  void setMargin(int squares);

  void process() override;
};
