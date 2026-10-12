#pragma once

#include <QColor>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>

// Editor-wide design tokens, loaded from TOML. Single source of truth for the
// QML side (`theme.color.*` / `theme.metric.*` / `theme.font.*`), the widget
// side (QPalette + the dock stylesheet), and icon tinting.
//
// Themes resolve from, highest priority first:
//   <QStandardPaths::AppConfigLocation>/themes/<name>.toml   (user authored)
//   :/themes/<name>.toml                                     (bundled)
// The bundled dark theme is always loaded first as the default token set and
// the selected theme is merged over it, so a user theme only needs to state
// what it changes.
//
// The token groups are exposed as QVariantMaps rather than one property per
// token: adding a token is then a TOML edit, and every QML binding that reads
// `theme.color.<x>` re-evaluates on changed() because it depends on the group
// property. Unknown keys read as undefined, so keep dark.toml complete.
class PhTheme : public QObject {
  Q_OBJECT

  Q_PROPERTY(QString name READ name NOTIFY changed)
  Q_PROPERTY(QString id READ id NOTIFY changed)
  Q_PROPERTY(bool dark READ isDark NOTIFY changed)
  Q_PROPERTY(bool animations READ animations NOTIFY changed)
  Q_PROPERTY(qreal scale READ scale NOTIFY changed)
  Q_PROPERTY(QVariantMap color READ colors NOTIFY changed)
  Q_PROPERTY(QVariantMap metric READ metrics NOTIFY changed)
  Q_PROPERTY(QVariantMap font READ fonts NOTIFY changed)

public:
  explicit PhTheme(QObject *parent = nullptr);

  // Loads <id>, merged over the bundled dark defaults. Falls back to those
  // defaults if the theme cannot be found. Emits changed() unless nothing
  // moved. Returns false when <id> was not resolvable.
  bool load(const QString &id);

  QString id() const { return _id; }
  QString name() const { return _name; }
  bool isDark() const { return _dark; }
  bool animations() const { return _animations; }
  qreal scale() const { return _scale; }

  const QVariantMap &colors() const { return _colors; }
  const QVariantMap &metrics() const { return _metrics; }
  const QVariantMap &fonts() const { return _fonts; }

  // Dotted lookups for C++ call sites, e.g. color("port.exec"), metric("tab.
  // paddingH"). Missing keys return the fallback.
  QColor color(const QString &key, const QColor &fallback = QColor()) const;
  int metric(const QString &key, int fallback = 0) const;

  // Theme ids discoverable in the bundle and the user directory, sorted.
  Q_INVOKABLE QStringList available() const;
  // Directory user themes are read from (created on demand by the caller).
  static QString userThemeDir();

  // Widget-side half of the theme: a non-native style, a palette built from
  // the tokens, and the style sheet of the docking. Called once before the
  // main window exists, and again on every theme change.
  void applyToApplication() const;

  // The style sheet of the docking (panes, tabs, split handles), built from
  // the same tokens. Set on the application by applyToApplication().
  QString dockStyleSheet() const;
  // Widget tooltips (menus, dock tabs) in the look of the QML ones.
  QString toolTipStyleSheet() const;
  // What a window keeps free around its panels: half the gap between two of
  // them, since each also keeps a pixel around itself for its outline.
  int dockWindowMargin() const;
  // The corners of a floating window, which run around those of the panels in
  // it at that distance.
  int dockWindowRadius() const;

signals:
  void changed();

private:
  // Reads <id> from the user dir or the bundle into raw TOML-shaped maps.
  bool readInto(const QString &id, QVariantMap &palette, QVariantMap &colors,
                QVariantMap &metrics, QVariantMap &fonts, QVariantMap &meta);

  QString _id;
  QString _name;
  bool _dark = true;
  bool _animations = true;
  qreal _scale = 1.0;

  QVariantMap _colors;
  QVariantMap _metrics;
  QVariantMap _fonts;
};
