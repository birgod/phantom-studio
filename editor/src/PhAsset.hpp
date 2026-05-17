#pragma once

#include <QString>

/**
 * @brief In-memory representation of a .asset file
 *
 * A .asset file is a self-contained TOML descriptor for one imported file.
 * It stores enough information to locate the actual data (source) and
 * recreate the asset without any external registry.
 *
 * Reference mode: source points to the original file (absolute path).
 * Copy mode:      file is copied to data/{uuid}.{ext}, source is that path.
 */
struct PhAsset {
  QString uuid;
  QString typeName;     // "model", "texture", "scene", etc.
  QString mode;         // "reference" | "copy"
  QString source;       // absolute path to actual data file
  QString originalName; // original filename, kept for display

  bool isValid() const { return !uuid.isEmpty() && !source.isEmpty(); }

  static PhAsset load(const QString &assetPath);
  bool save(const QString &assetPath) const;

  static QString generateUuid();
};
