#pragma once

#include <core/PhDiagnostic.hpp>
#include <core/PhRef.hpp>
#include <font/PhFontChoice.hpp>
#include <graph/PhGraphNode.hpp>
#include <math/PhVector.hpp>
#include "PhLaserLines.hpp"
#include "PhLaserPlan.hpp"

#include <memory>
#include <vector>

class PhDrawing;
class PhFontResource;
class PhLaserOutputResource;
class PhSvgResource;

// Has a laser projector draw what comes in at `drawing`, and an SVG under it.
// Lines are drawn as they go, and what is filled as the line around it, or
// letters and the lines of an SVG as the line along their middle. The
// drawing is `size` large, of which the longer side is all of the picture.
class PhLaserSendNode : public PhGraphNode {
public:
  PhLaserSendNode();
  ~PhLaserSendNode() override;

  PhRef<PhLaserOutputResource> device() const;
  void setDevice(PhRef<PhLaserOutputResource> device);
  PhRef<PhSvgResource> picture() const;
  void setPicture(PhRef<PhSvgResource> picture);
  PhRef<PhFontResource> font() const;
  void setFont(PhRef<PhFontResource> font);
  PhVector2f size() const { return _size; }
  void setSize(const PhVector2f &size);
  // Of letters, and of what looks like a thick line in the SVG, the middle, and
  // not the line around it.
  bool drawsMiddle() const { return _drawsMiddle; }
  void setDrawsMiddle(bool draws);

  PhDiagnostic status() const { return _status.get(); }

  void process() override;
  void onStop() override;

private:
  PhRef<PhLaserOutputResource> _device;
  PhRef<PhSvgResource> _picture;
  PhRef<PhFontResource> _font;
  PhVector2f _size{1000.0f, 1000.0f};
  bool _drawsMiddle = false;
  PhStatus _status{this};

  // What the lines were made of.
  std::shared_ptr<const PhDrawing> _drawn;
  std::shared_ptr<const void> _pictured;
  PhFontChoice _drawnWith; // without a face for no text
  std::shared_ptr<const PhLaserLines> _lines;
  // Of the letters of the font, which stay when the text is another.
  PhLaserLetters _middles;
};

// What a laser projector draws, as a drawing: with what its zones and its
// placement leave of the picture, armed or not.
class PhLaserPreviewNode : public PhGraphNode {
public:
  PhLaserPreviewNode();
  ~PhLaserPreviewNode() override;

  PhRef<PhLaserOutputResource> device() const;
  void setDevice(PhRef<PhLaserOutputResource> device);
  PhVector2f size() const { return _size; }
  void setSize(const PhVector2f &size);
  float lineWidth() const { return _lineWidth; }
  void setLineWidth(float width);
  // The dark ways too.
  bool showsJumps() const { return _showsJumps; }
  void setShowsJumps(bool shows);
  // As mirrors draw it that are so many milliseconds behind; 0 is exactly as
  // they are told.
  float lag() const { return _lag; }
  void setLag(float milliseconds);

  void process() override;

private:
  PhRef<PhLaserOutputResource> _device;
  PhVector2f _size{1000.0f, 1000.0f};
  float _lineWidth = 2.0f;
  bool _showsJumps = false;
  float _lag = 0.0f;
  std::vector<PhLaserPoint> _shown;
  bool _stale = true;
};
