#pragma once

#include "core/PhColor.hpp"
#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "font/PhTextLayout.hpp" // PhTextAlign
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhMaterialProvider2d.hpp"
#include "scene/composite/components/PhShapeProvider2d.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

class PhDrawing;
class PhFontResource;

// A layer to draw on while the scene runs: from a script, a call for each line,
// shape or text, or from a graph, a drawing at a time (Show Drawing). What is
// drawn stays until it is cleared, or until the scene stops: none of it is
// saved. Drawn by the PhRendererLayerComponent beside it, with its tint and
// blend.
//
// Places are from the top-left, y down, in pixels of the layer or in a size of
// its own (`drawingSize`); angles are in degrees clockwise, 0 to the right.
class PH_API PhDrawingLayerComponent : public PhLayerComponent,
                                       public PhShapeProvider2d,
                                       public PhMaterialProvider2d {
public:
  PhDrawingLayerComponent();
  ~PhDrawingLayerComponent() override;

  PhDrawingLayerComponent(const PhDrawingLayerComponent &) = delete;
  PhDrawingLayerComponent &operator=(const PhDrawingLayerComponent &) = delete;

  // 0 is the layer's own, in pixels.
  PhVector2f drawingSize() const;
  void setDrawingSize(const PhVector2f &size);
  bool clip() const;
  void setClip(bool clip);
  PhRef<PhFontResource> font() const;
  void setFont(PhRef<PhFontResource> font);
  bool takesPointer() const override;
  void setTakesPointer(bool takes);

  PhDiagnostic status() const;

  // --- Drawing, on the scene's thread ---------------------------------------

  void clear();
  // What is drawn from here on is about `at`, turned and `scale` times as
  // large, until the next one or clear().
  void place(const PhVector2f &at, float turn, float scale);
  void line(const PhVector2f &from, const PhVector2f &to, const PhColor &color,
            float width);
  void lines(const std::vector<PhVector2f> &points, const PhColor &color,
             float width, bool closed);
  // From its top-left corner; filled with a line width of 0.
  void rect(const PhVector2f &corner, const PhVector2f &size,
            const PhColor &color, float lineWidth, float radius);
  void circle(const PhVector2f &center, float radius, const PhColor &color,
              float lineWidth);
  void ellipse(const PhVector2f &center, const PhVector2f &size,
               const PhColor &color, float lineWidth, float turn);
  // Without a line width a slice, up to the center.
  void arc(const PhVector2f &center, float radius, float from, float to,
           const PhColor &color, float lineWidth);
  void polygon(const std::vector<PhVector2f> &points, const PhColor &color);
  // The two as a script calls them, whose lists hold anything: what is no place
  // breaks the line, and is left out of a polygon.
  void linesOfList(const std::vector<PhVariant> &points, const PhColor &color,
                   float width, bool closed, bool smooth, float dash, float gap,
                   float dashOffset, float start, float end);
  void polygonOfList(const std::vector<PhVariant> &points,
                     const PhColor &color);
  // `at` is half way up the text, and where it is aligned to.
  void text(const std::string &text, const PhVector2f &at, float height,
            const PhColor &color, PhTextAlign align);

  // Instead of all there is, or over it. The one shown last, again, is nothing
  // new, though all was cleared since: whoever shows it can do so every frame.
  void show(std::shared_ptr<const PhDrawing> drawing, bool keep);
  size_t count() const; // of all that is drawn

  const PhShape2d *shape() const override;
  PhMaterial2d *material() const override;

  void onUpdateContent() override;
  void onStart() override;
  void onStop() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
