#pragma once

#include "common/PhEditorApi.hpp"
#include "scene/PhDropServer.hpp"
#include <scene/PhScene.hpp>

#include <QJsonObject>
#include <QString>
#include <optional>
#include <span>
#include <vector>

// Editor-side decode of the single drag MIME payload (built by PhEditor's
// makeAssetDrag / makeObjectDrag). Drop targets parse the descriptor here and
// bridge it to the engine's PhDropPayload.
//
// A descriptor is one item, or a selection's several as {"items": [...]}.
// Targets that make things take them all (parseAll); a slot that holds one
// value takes the first (parse).
struct PH_EDITOR_API PhDragItem {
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

  // `filePath` may carry a "#fragment" sub-asset selector; it is split out.
  static PhDragItem asset(const QString &filePath, const QString &typeName);

  static PhDragItem parse(const QString &json);
  static std::vector<PhDragItem> parseAll(const QString &json);
  // What a drop is to make things of. A part of the library is put into the
  // project first, and is that one's own from here on; one that cannot be is
  // left out, and the log says why. Not for what is only held over a place.
  static QString brought(const QString &descriptor);
  static QString describe(std::span<const PhDragItem> items);

  QJsonObject toJson() const;

  // The question every drop target asks of the engine: would any of the
  // dragged items make something at `target`? A set is taken when one of it
  // fits; the rest are skipped at the drop, as the targets have always done.
  static bool canDropAny(const QString &descriptor, PhDropTarget target,
                         const PhDropSlot &slot = {});
  // Where a drop into a scene of `type` goes; none for a kind nothing drops
  // into.
  static std::optional<PhDropTarget> sceneTarget(PhScene::SceneType type);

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
