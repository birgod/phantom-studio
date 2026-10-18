#include "PhAddObjectMenu.hpp"
#include <QCoreApplication>
#include <QMenu>

void phFillAddObjectMenu(QMenu *menu, PhSceneKind kind,
                         std::function<void(const QString &presetId)> add) {
  if (!menu || !add)
    return;
  menu->addAction(QCoreApplication::translate("PhAddObjectMenu", "Empty Node"),
                  menu, [add] { add(QString()); });

  const auto presets = PhObjectPresetRegistry::presets(kind);
  if (presets.empty())
    return;
  menu->addSeparator();
  // The registry orders by category, so each category is one run.
  QMenu *category = nullptr;
  std::string current;
  for (const auto &preset : presets) {
    if (!category || preset.category != current) {
      current = preset.category;
      category = menu->addMenu(QString::fromStdString(current));
    }
    category->addAction(QString::fromStdString(preset.displayName), menu,
                        [add, id = QString::fromStdString(preset.id)] {
                          add(id);
                        });
  }
}
