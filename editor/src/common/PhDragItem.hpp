#pragma once

#include "PhAssetInstancer.hpp"
#include <QString>

// Editor-side decode of the single drag MIME payload (built by PhEditor's
// makeAssetDrag / makeObjectDrag). Drop targets parse the descriptor here and
// bridge it to the engine's PhDropPayload.
struct PhDragItem {
  enum class Kind { Asset, Object };
  Kind kind = Kind::Asset;
  QString typeName;
  QString path;     // Asset: asset path (no fragment)
  QString fragment; // optional sub-asset selector, e.g. "mesh:<id>"
  QString objectId; // Object: resource/object id
  QString sceneId;  // Object: owning scene id (reorder vs cross-scene)
  QString label;

  bool isValid() const {
    return kind == Kind::Object ? !objectId.isEmpty() : !path.isEmpty();
  }

  static PhDragItem parse(const QString &json);

  PhDropPayload toPayload() const {
    PhDropPayload p;
    p.kind = kind == Kind::Object ? PhDropPayload::Kind::Object
                                  : PhDropPayload::Kind::Asset;
    p.typeName = typeName.toStdString();
    p.path = path.toStdString();
    p.fragment = fragment.toStdString();
    p.objectId = objectId.toStdString();
    return p;
  }
};
