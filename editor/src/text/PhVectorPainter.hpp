#pragma once

#include "common/PhEditorApi.hpp"

class PhVectorDocument;
class QPainter;

// Draws it with Qt, in its own units from the painter's origin down: for a
// small picture of something, where no GPU is asked. ⚠️ Without its masks, its
// clips and its blurs, and with each shape of a faded group faded alone.
PH_EDITOR_API void phPaint(QPainter &painter, const PhVectorDocument &document);