#pragma once

#include <graph/PhAsyncGraphNode.hpp>

#include <memory>

// QR codes and barcodes (EAN, UPC) in a picture, read. On a thread of its own,
// the newest picture each time.
//
// `texts` is a list of what they say, the largest first, `kinds` what each is
// (QR, EAN_13, ...), and `text` the first alone, empty when there is none.
// `outlines` has their four corners (x, y), from the printed top left on,
// clockwise, and `outlineCodes` the place in `texts` each is of: points and
// line of Draw Line. `appeared` pulses with the text in `code` when one comes
// into view, once until it has gone, and `disappeared` then.
class PhCvCodesNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCvCodesNode();
  ~PhCvCodesNode() override;

  bool qrCodes() const;
  void setQrCodes(bool on);
  bool barcodes() const;
  void setBarcodes(bool on);
  int enlarge() const;
  void setEnlarge(int times);
  float lostTime() const;
  void setLostTime(float seconds);

  bool needsGraphTick() const override;
  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;
};
