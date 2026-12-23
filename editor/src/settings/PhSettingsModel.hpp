#pragma once

#include <reflection/PhVariant.hpp>

#include <QObject>
#include <QString>
#include <QVariant>
#include <QVariantList>
#include <optional>

class PhTypeInfo;

// QML-facing view of the engine's settings sections.
//
// It lists no section by name: everything comes from PhSettingsServer, which in
// turn discovers sections through reflection. Adding a section -- in the engine
// or in a plugin -- makes it appear here with no edit to this file or to the
// QML, which is the whole point of the settings layer.
class PhSettingsModel : public QObject {
  Q_OBJECT

  // [{name, title, category, scope, domain}] in declaration order.
  Q_PROPERTY(QVariantList sections READ sections NOTIFY sectionsChanged)
  Q_PROPERTY(QString currentSection READ currentSection WRITE setCurrentSection
                 NOTIFY currentSectionChanged)
  // PropertyField descriptors for the current section.
  Q_PROPERTY(
      QVariantList properties READ properties NOTIFY currentPropertiesChanged)
  // Where the label column was dragged (PhLabelColumn::chosenRatio), kept
  // for this user across sessions. Negative: fit the labels.
  Q_PROPERTY(double labelRatio READ labelRatio WRITE setLabelRatio NOTIFY
                 labelRatioChanged)
  // Bumped whenever values change, so value rows re-sync.
  Q_PROPERTY(qulonglong revision READ revision NOTIFY currentPropertiesChanged)

public:
  explicit PhSettingsModel(QObject *parent = nullptr);
  ~PhSettingsModel() override;

  QVariantList sections() const;
  QString currentSection() const { return _currentSection; }
  void setCurrentSection(const QString &typeName);
  QVariantList properties() const;
  qulonglong revision() const { return _revision; }
  double labelRatio() const;
  void setLabelRatio(double ratio);

  // Applies an edited value and persists the owning scope. Settings apply the
  // moment they are edited: there is no OK button to press, and no undo stack
  // to mix them into.
  Q_INVOKABLE void commit(const QString &property, const QVariant &value);
  Q_INVOKABLE void resetCurrentSection();

  // A gesture (a slider drag): each step applies at once, the file is written
  // and the rows refreshed once, when it ends.
  Q_INVOKABLE void beginEdit();
  Q_INVOKABLE void endEdit();

  // Rows of a container setting (the MCP tool list, the RFID keys). The same
  // row edits the property panel makes, stored straight into the section.
  Q_INVOKABLE void appendListElement(const QString &property);
  Q_INVOKABLE void removeListElementAt(const QString &property, int index);
  Q_INVOKABLE void moveListElement(const QString &property, int from, int to);
  Q_INVOKABLE void setListElementValue(const QString &property, int index,
                                       const QVariant &value);
  Q_INVOKABLE void setListElementKey(const QString &property, int index,
                                     const QString &key);

  // Re-reads sections (after a plugin loads) and re-emits values.
  Q_INVOKABLE void refresh();

signals:
  void sectionsChanged();
  void currentSectionChanged();
  void currentPropertiesChanged();
  void labelRatioChanged();

private:
  PhTypeInfo *currentType() const;
  void *currentSectionPtr() const;
  // Write a new value of the current section's property, then persist.
  void store(const QString &property, const std::optional<PhVariant> &value);
  void persist(PhTypeInfo *type);

  QString _currentSection;
  qulonglong _revision = 0;
  int _editDepth = 0;
  // The section a gesture changed, saved when the gesture ends.
  PhTypeInfo *_unsavedType = nullptr;
};
