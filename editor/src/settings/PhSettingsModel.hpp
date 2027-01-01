#pragma once

#include <reflection/PhVariant.hpp>

#include <QHash>
#include <QObject>
#include <QString>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>
#include <optional>
#include <vector>

class PhTypeInfo;

// QML-facing view of the engine's settings sections.
//
// It lists no section by name: everything comes from PhSettingsServer, which in
// turn discovers sections through reflection. Adding a section -- in the engine
// or in a plugin -- makes it appear here with no edit to this file or to the
// QML, which is the whole point of the settings layer.
//
// The sections are gathered into pages: those of the application by their
// PhMeta::Category, those of a plugin on a page of that plugin's.
class PhSettingsModel : public QObject {
  Q_OBJECT

  // [{id, title, plugin, ofPlugins, sections, related}], in the order of the
  // list beside them.
  //   plugin     the id of the plugin whose page it is, or empty
  //   ofPlugins  whether it is listed under Plugins
  //   sections   [{name, title, scope, domain, description, page}]
  //   related    the plugins' pages about the same: [{id, title}]
  Q_PROPERTY(QVariantList pages READ pages NOTIFY pagesChanged)
  Q_PROPERTY(QString currentPage READ currentPage WRITE setCurrentPage NOTIFY
                 currentPageChanged)
  // What is searched for among the settings: their names, what they say they
  // do and what can be chosen for them. Never what somebody has entered, which
  // may be a password.
  Q_PROPERTY(QString query READ query WRITE setQuery NOTIFY queryChanged)
  // The pages to draw: the current one or, while searching, those with a match,
  // each with only the sections that have one. Such a section also has `rows`,
  // the names of the properties found.
  Q_PROPERTY(QVariantList shown READ shown NOTIFY shownChanged)
  // How many settings the search found, by the id of the page.
  Q_PROPERTY(QVariantMap found READ found NOTIFY shownChanged)
  // Where the label column was dragged (PhLabelColumn::chosenRatio), kept
  // for this user across sessions. Negative: fit the labels.
  Q_PROPERTY(double labelRatio READ labelRatio WRITE setLabelRatio NOTIFY
                 labelRatioChanged)

public:
  explicit PhSettingsModel(QObject *parent = nullptr);
  ~PhSettingsModel() override;

  QVariantList pages() const { return _pages; }
  QString currentPage() const { return _currentPage; }
  void setCurrentPage(const QString &id);
  QString query() const { return _query; }
  void setQuery(const QString &query);
  QVariantList shown() const { return _shown; }
  QVariantMap found() const { return _found; }
  double labelRatio() const;
  void setLabelRatio(double ratio);

  // Leaves the search and goes to the page a section is on, which scrolls to it
  // (sectionAsked). Nothing for a section that is not listed.
  Q_INVOKABLE void showSection(const QString &section);

  // PropertyField descriptors for a section.
  Q_INVOKABLE QVariantList properties(const QString &section) const;
  // One of them as it is now: what can be chosen for it may have changed since
  // it was drawn, a device plugged in, a server having answered.
  Q_INVOKABLE QVariantMap property(const QString &section,
                                   const QString &name) const;

  // Applies an edited value and persists the owning scope. Settings apply the
  // moment they are edited: there is no OK button to press, and no undo stack
  // to mix them into.
  Q_INVOKABLE void commit(const QString &section, const QString &property,
                          const QVariant &value);
  Q_INVOKABLE void resetSection(const QString &section);

  // A gesture (a slider drag): each step applies at once, the file is written
  // and the rows refreshed once, when it ends.
  Q_INVOKABLE void beginEdit();
  Q_INVOKABLE void endEdit();

  // Rows of a container setting (the MCP tool list, the RFID keys). The same
  // row edits the property panel makes, stored straight into the section.
  // With a value, a text chosen for the new row.
  Q_INVOKABLE void appendListElement(const QString &section,
                                     const QString &property,
                                     const QVariant &value = {});
  Q_INVOKABLE void removeListElementAt(const QString &section,
                                       const QString &property, int index);
  Q_INVOKABLE void moveListElement(const QString &section,
                                   const QString &property, int from, int to);
  Q_INVOKABLE void setListElementValue(const QString &section,
                                       const QString &property, int index,
                                       const QVariant &value);
  Q_INVOKABLE void setListElementKey(const QString &section,
                                     const QString &property, int index,
                                     const QString &key);

  // Re-reads sections (after plugins came or went) and re-emits values.
  Q_INVOKABLE void refresh();

signals:
  void pagesChanged();
  void currentPageChanged();
  void queryChanged();
  void shownChanged();
  // The values of a section, or which of its properties show.
  void sectionChanged(const QString &section);
  void sectionAsked(const QString &section);
  void labelRatioChanged();

private:
  // The words one property is found by.
  struct Words {
    QString property;
    QString text;
  };

  QVariantList makePages() const;
  const std::vector<Words> &wordsOf(const QString &section);
  void search();

  // Write a new value of a section's property, then persist.
  void store(const QString &section, const QString &property,
             const std::optional<PhVariant> &value);
  void persist(const QString &section);

  QVariantList _pages;
  QString _currentPage;
  QString _query;
  QVariantList _shown;
  QVariantMap _found;
  // Made when a section is first searched, until something of it changes.
  QHash<QString, std::vector<Words>> _words;
  int _editDepth = 0;
  // The section a gesture changed, saved when the gesture ends. By name: its
  // plugin may be gone by then.
  QString _unsavedSection;
};
