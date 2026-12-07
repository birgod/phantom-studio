#include "theme/PhTheme.hpp"

#include <serialization/PhArchive.hpp>

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QMetaType>
#include <QPalette>
#include <QStandardPaths>
#include <QStyleFactory>
#include <QtGlobal>
#include <string>

namespace {

constexpr const char *kDefaultTheme = "dark";
constexpr const char *kBundleDir = ":/themes";

QVariant toVariant(const PhArchive &node) {
  switch (node.type()) {
  case PhArchive::Type::Object: {
    QVariantMap map;
    for (const auto &[key, value] : node.members())
      map.insert(QString::fromStdString(key), toVariant(value));
    return map;
  }
  case PhArchive::Type::Array: {
    // Ordered ramps (color.timeline.kinds).
    QVariantList list;
    for (const PhArchive &value : node.elements())
      list.append(toVariant(value));
    return list;
  }
  case PhArchive::Type::String:
    return QString::fromStdString(node.asString());
  case PhArchive::Type::Int:
    return qlonglong(node.asInt());
  case PhArchive::Type::Double:
    return node.asDouble();
  case PhArchive::Type::Bool:
    return node.asBool();
  default:
    return {};
  }
}

// Deep merge: sub-tables merge key-by-key, everything else overwrites.
void mergeInto(QVariantMap &base, const QVariantMap &over) {
  for (auto it = over.begin(); it != over.end(); ++it) {
    const QVariant &incoming = it.value();
    if (incoming.typeId() == QMetaType::QVariantMap &&
        base.value(it.key()).typeId() == QMetaType::QVariantMap) {
      QVariantMap sub = base.value(it.key()).toMap();
      mergeInto(sub, incoming.toMap());
      base.insert(it.key(), sub);
    } else {
      base.insert(it.key(), incoming);
    }
  }
}

QColor parseColor(const QString &spec, const QVariantMap &palette) {
  if (spec.startsWith('$'))
    return palette.value(spec.mid(1)).value<QColor>();
  return QColor::fromString(spec);
}

QVariantMap resolveColors(const QVariantMap &raw, const QVariantMap &palette) {
  QVariantMap out;
  for (auto it = raw.begin(); it != raw.end(); ++it) {
    const QVariant &v = it.value();
    if (v.typeId() == QMetaType::QVariantMap) {
      out.insert(it.key(), resolveColors(v.toMap(), palette));
    } else if (v.typeId() == QMetaType::QVariantList) {
      // Ordered ramps (e.g. per-kind clip tints cycled by index).
      QVariantList colors;
      for (const QVariant &e : v.toList())
        colors.append(QVariant::fromValue(parseColor(e.toString(), palette)));
      out.insert(it.key(), colors);
    } else {
      out.insert(it.key(),
                 QVariant::fromValue(parseColor(v.toString(), palette)));
    }
  }
  return out;
}

// Metrics and font sizes are authored at scale 1.0 and baked here, so QML and
// the widget side never have to remember to multiply.
QVariantMap scaleNumbers(const QVariantMap &raw, qreal scale) {
  QVariantMap out;
  for (auto it = raw.begin(); it != raw.end(); ++it) {
    const QVariant &v = it.value();
    switch (v.typeId()) {
    case QMetaType::QVariantMap:
      out.insert(it.key(), scaleNumbers(v.toMap(), scale));
      break;
    case QMetaType::Int:
    case QMetaType::LongLong:
    case QMetaType::Double:
      out.insert(it.key(), qMax(1, qRound(v.toDouble() * scale)));
      break;
    default:
      out.insert(it.key(), v);
      break;
    }
  }
  return out;
}

QVariant lookup(const QVariantMap &root, const QString &dottedKey) {
  const QStringList parts = dottedKey.split('.');
  QVariantMap level = root;
  for (qsizetype i = 0; i < parts.size(); ++i) {
    const QVariant v = level.value(parts.at(i));
    if (i + 1 == parts.size())
      return v;
    if (v.typeId() != QMetaType::QVariantMap)
      return {};
    level = v.toMap();
  }
  return {};
}

bool readFile(const QString &path, std::string &out) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
    return false;
  const QByteArray data = file.readAll();
  out.assign(data.constData(), size_t(data.size()));
  return true;
}

// Qt stylesheets accept #rrggbb and rgba(), but not #aarrggbb.
QString qss(const QColor &c) {
  if (c.alpha() == 255)
    return c.name(QColor::HexRgb);
  return QStringLiteral("rgba(%1, %2, %3, %4)")
      .arg(c.red())
      .arg(c.green())
      .arg(c.blue())
      .arg(c.alpha());
}

} // namespace

PhTheme::PhTheme(QObject *parent) : QObject(parent) {
  load(QString::fromUtf8(kDefaultTheme));
}

QString PhTheme::userThemeDir() {
  const QString base =
      QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
  return base.isEmpty() ? QString() : base + QStringLiteral("/themes");
}

bool PhTheme::readInto(const QString &id, QVariantMap &palette,
                       QVariantMap &colors, QVariantMap &metrics,
                       QVariantMap &fonts, QVariantMap &meta) {
  const QString userDir = userThemeDir();
  const QStringList candidates{
      userDir.isEmpty()
          ? QString()
          : userDir + QStringLiteral("/") + id + QStringLiteral(".toml"),
      QString::fromUtf8(kBundleDir) + QStringLiteral("/") + id +
          QStringLiteral(".toml")};

  std::string text;
  bool found = false;
  for (const QString &path : candidates) {
    if (!path.isEmpty() && readFile(path, text)) {
      found = true;
      break;
    }
  }
  if (!found)
    return false;

  bool ok = false;
  std::string error;
  const PhArchive tbl =
      PhArchive::parse(text, PhArchive::Format::TOML, &ok, &error);
  if (!ok) {
    qWarning("[PhTheme] %s.toml: %s", qPrintable(id), error.c_str());
    return false;
  }

  const auto section = [&tbl](const char *key) {
    return toVariant(tbl[key]).toMap();
  };

  mergeInto(meta, section("theme"));
  mergeInto(palette, section("palette"));
  mergeInto(colors, section("color"));
  mergeInto(metrics, section("metric"));
  mergeInto(fonts, section("font"));
  return true;
}

bool PhTheme::load(const QString &id) {
  const QString target = id.isEmpty() ? QString::fromUtf8(kDefaultTheme) : id;

  QVariantMap palette, colors, metrics, fonts, meta;
  // The bundled dark theme is the default token set; anything else layers over
  // it so a user theme only has to state its differences.
  const bool haveDefaults = readInto(QString::fromUtf8(kDefaultTheme), palette,
                                     colors, metrics, fonts, meta);
  const bool haveTarget =
      target == QString::fromUtf8(kDefaultTheme)
          ? haveDefaults
          : readInto(target, palette, colors, metrics, fonts, meta);

  if (!haveDefaults && !haveTarget) {
    qWarning("[PhTheme] no theme could be loaded (wanted '%s')",
             qPrintable(target));
    return false;
  }
  if (!haveTarget)
    qWarning("[PhTheme] theme '%s' not found, using defaults",
             qPrintable(target));

  _id = haveTarget ? target : QString::fromUtf8(kDefaultTheme);
  _name = meta.value(QStringLiteral("name"), _id).toString();
  _dark = meta.value(QStringLiteral("dark"), true).toBool();
  _animations = meta.value(QStringLiteral("animations"), true).toBool();
  _scale =
      qBound(0.5, meta.value(QStringLiteral("scale"), 1.0).toDouble(), 4.0);

  const QVariantMap resolvedPalette = resolveColors(palette, {});
  _colors = resolveColors(colors, resolvedPalette);
  _metrics = scaleNumbers(metrics, _scale);
  _fonts = scaleNumbers(fonts, _scale);

  emit changed();
  return haveTarget;
}

QColor PhTheme::color(const QString &key, const QColor &fallback) const {
  const QVariant v = lookup(_colors, key);
  if (!v.isValid())
    return fallback;
  const QColor c = v.value<QColor>();
  return c.isValid() ? c : fallback;
}

int PhTheme::metric(const QString &key, int fallback) const {
  const QVariant v = lookup(_metrics, key);
  bool ok = false;
  const int n = v.toInt(&ok);
  return ok ? n : fallback;
}

QStringList PhTheme::available() const {
  QStringList ids;
  for (const QString &dir : {QString::fromUtf8(kBundleDir), userThemeDir()}) {
    if (dir.isEmpty())
      continue;
    for (const QString &file :
         QDir(dir).entryList({QStringLiteral("*.toml")}, QDir::Files))
      ids << file.chopped(5);
  }
  ids.removeDuplicates();
  ids.sort();
  return ids;
}

void PhTheme::applyToApplication() const {
  // Fusion instead of the platform style: it honours our palette everywhere
  // (the native macOS style ignores it for splitters and dock chrome) and is
  // present on every platform we ship to, so panels, dialogs and menus resolve
  // the same colours the QML side does. setStyle() resets the palette, so it
  // has to come first.
  if (auto *style = QStyleFactory::create(QStringLiteral("Fusion")))
    QApplication::setStyle(style);

  QPalette pal;
  const auto set = [&pal](QPalette::ColorRole role, const QColor &c) {
    if (c.isValid())
      pal.setColor(role, c);
  };

  set(QPalette::Window, color(QStringLiteral("background")));
  set(QPalette::WindowText, color(QStringLiteral("text")));
  set(QPalette::Base, color(QStringLiteral("surfaceAlt")));
  set(QPalette::AlternateBase, color(QStringLiteral("surface")));
  set(QPalette::Text, color(QStringLiteral("text")));
  set(QPalette::Button, color(QStringLiteral("surfaceRaised")));
  set(QPalette::ButtonText, color(QStringLiteral("text")));
  set(QPalette::BrightText, color(QStringLiteral("error")));
  set(QPalette::ToolTipBase, color(QStringLiteral("overlay")));
  set(QPalette::ToolTipText, color(QStringLiteral("text")));
  set(QPalette::PlaceholderText, color(QStringLiteral("placeholder")));
  set(QPalette::Highlight, color(QStringLiteral("accent")));
  set(QPalette::HighlightedText, color(QStringLiteral("textOnAccent")));
  set(QPalette::Link, color(QStringLiteral("info")));
  set(QPalette::LinkVisited, color(QStringLiteral("info")));
  // Frame shading roles — Fusion draws control borders from these.
  set(QPalette::Light, color(QStringLiteral("surfaceRaised")));
  set(QPalette::Midlight, color(QStringLiteral("border")));
  set(QPalette::Mid, color(QStringLiteral("borderStrong")));
  set(QPalette::Dark, color(QStringLiteral("background")));
  set(QPalette::Shadow, color(QStringLiteral("background")));

  const QColor disabled = color(QStringLiteral("textDisabled"));
  for (QPalette::ColorRole role :
       {QPalette::WindowText, QPalette::Text, QPalette::ButtonText,
        QPalette::HighlightedText})
    if (disabled.isValid())
      pal.setColor(QPalette::Disabled, role, disabled);

  QApplication::setPalette(pal);

  // The docking takes its look from the application: its style, its palette,
  // and this style sheet, which has to reach the floating windows too and so
  // cannot sit on the main window. Last, so it is resolved against the
  // palette just set.
  qApp->setStyleSheet(dockStyleSheet() + toolTipStyleSheet());
}

QString PhTheme::toolTipStyleSheet() const {
  // A widget's tooltip (a menu entry, a dock tab) in the look the QML ones take
  // from PhantomStyle/ToolTip.qml. Square: the tooltip is an opaque window, so
  // a radius would leave its corners painted.
  return QStringLiteral("\nQToolTip { background: %1; color: %2;"
                        " border: 1px solid %3; padding: %4px %5px;"
                        " font-size: %6px; }")
      .arg(qss(color(QStringLiteral("overlay"))),
           qss(color(QStringLiteral("text"))),
           qss(color(QStringLiteral("border"))))
      .arg(metric(QStringLiteral("spacingSmall"), 4))
      .arg(metric(QStringLiteral("spacing"), 6))
      .arg(_fonts.value(QStringLiteral("size"))
               .toMap()
               .value("small", 10)
               .toInt());
}

int PhTheme::dockWindowMargin() const {
  return qMax(0, metric(QStringLiteral("panel.padding"), 4) - 1);
}

int PhTheme::dockWindowRadius() const {
  return metric(QStringLiteral("panel.radius"), 6) + dockWindowMargin();
}

QString PhTheme::dockStyleSheet() const {
  const QString background = qss(color(QStringLiteral("background")));
  // A panel is a pane: one outline around its content and the tab in front,
  // which is how the two read as one thing. The outline shows only on the
  // panel being worked in. `paneCornerColor` is what lies between the panels,
  // for the round corners to be drawn over the QML content, which fills its
  // rectangle.
  const QString pane = QStringLiteral(" qproperty-paneColor: %1;"
                                      " qproperty-paneBorderColor: transparent;"
                                      " qproperty-paneActiveBorderColor: %2;"
                                      " qproperty-paneRadius: %3;"
                                      " qproperty-paneCornerColor: %4;")
                           .arg(qss(color(QStringLiteral("tabActive"))),
                                qss(color(QStringLiteral("focusFrame"))))
                           .arg(metric(QStringLiteral("panel.radius"), 6))
                           .arg(background);
  const QString noPane =
      QStringLiteral(" qproperty-paneColor: transparent;"
                     " qproperty-paneBorderColor: transparent;"
                     " qproperty-paneActiveBorderColor: transparent;"
                     " qproperty-paneCornerColor: transparent;");

  return QStringLiteral(
             "\nQFlexDock--DockTabGroup {%1 }"
             // The centre has no header: it is only where the documents are,
             // and they are the panes there.
             "\nQFlexDock--DockTabGroup[headerVisible=\"false\"] {%2 }"
             // The tab in front is part of its pane, so neither the tabs nor
             // the row they are in paint anything behind themselves.
             "\nQFlexDock--DockTabGroup #dockTitleBar {"
             " background: transparent; }"
             // Unsaved: the same dot the asset browser shows.
             "\nQFlexDock--DockTabBar {"
             " qproperty-activeIndicatorColor: transparent;"
             " qproperty-dirtyMarkColor: %12; }"
             "\nQFlexDock--DockTabBar::tab {"
             " background: transparent; border: none; margin: 0;"
             " padding: %3px %4px; color: %5;"
             " border-top-left-radius: %6px; border-top-right-radius: %6px; }"
             "\nQFlexDock--DockTabBar::tab:hover:!selected { background: %7; }"
             // The gap between two panels is the handle between them: it
             // blends into the backdrop and brightens under the pointer so it
             // stays grabbable.
             "\nQFlexDock--DockSplitHandle { background: %8; }"
             "\nQFlexDock--DockSplitHandle[hovered=\"true\"] {"
             " background: %9; }"
             // A floating window is the main one in small: the backdrop
             // around its panels, inside a line that keeps it apart from
             // what it lies over. The corners need the theme's
             // floatingCornerRadius too (PhMainWindow::applyDockTheme), which
             // makes the window see-through outside them.
             "\nQFlexDock--DockFloatingWindow { background: %8;"
             " border: 1px solid %10; border-radius: %11px; }"
             "\nQFlexDock--DockFloatingWindow[maximized=\"true\"] {"
             " border: none; border-radius: 0; }")
      .arg(pane, noPane)
      .arg(metric(QStringLiteral("tab.paddingV"), 7))
      .arg(metric(QStringLiteral("tab.paddingH"), 10))
      .arg(qss(color(QStringLiteral("text"))))
      .arg(metric(QStringLiteral("tab.radius"), 6))
      .arg(qss(color(QStringLiteral("tabHover"))), background,
           qss(color(QStringLiteral("splitterHover"))),
           qss(color(QStringLiteral("border"))))
      .arg(dockWindowRadius())
      .arg(qss(color(QStringLiteral("modified"))));
}
