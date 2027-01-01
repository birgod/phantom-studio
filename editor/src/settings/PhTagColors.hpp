#pragma once

#include "common/PhEditorApi.hpp"
#include <settings/PhSettings.hpp>

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <cstdint>
#include <map>
#include <string>

class PhTheme;

// The colours someone gave to tags of nodes. The project's: a tag means the
// same in each of its scenes, to everyone who works on it.
class PhTagSettings : public PhSettings {
public:
  // By tag, the name of a colour the theme has ("color.tag"): what is right on
  // a dark panel is not on a light one.
  std::map<std::string, std::string> colors;
};

// Those colours as the panels draw them (`editor.tagColors`). Few tags are
// meant to have one: it is for what has to be found at a glance.
class PH_EDITOR_API PhTagColors : public QObject {
  Q_OBJECT

  // By tag: "#rrggbb". A tag without a colour is not in it.
  Q_PROPERTY(QVariantMap all READ all NOTIFY changed)

public:
  // `theme` outlives it, as the engine does.
  explicit PhTagColors(const PhTheme &theme);
  ~PhTagColors() override;

  QVariantMap all() const;
  // What a tag can be given: [{name, label, color, isCurrent}], no colour
  // (an empty name) first.
  Q_INVOKABLE QVariantList choices(const QString &tag) const;
  // Saved with the project. An empty name takes the colour away.
  Q_INVOKABLE void set(const QString &tag, const QString &name);

signals:
  void changed();

private:
  const PhTheme &_theme;
  uint64_t _settingsCallback = 0;
};
