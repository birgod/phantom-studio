#pragma once

#include <QAbstractListModel>
#include <QColor>
#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>

struct PhLogEntry {
  int level;
  QString time;
  QString message;
};

// Every entry is kept; the rows are the entries that pass the level toggles and
// the search text. With collapse on, identical (level, message) entries share
// the row of their first occurrence and count up instead of appending.
class PhLogPanelModel : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
  Q_PROPERTY(
      bool collapse READ collapse WRITE setCollapse NOTIFY collapseChanged)
  Q_PROPERTY(QString filterText READ filterText WRITE setFilterText NOTIFY
                 filterTextChanged)
  Q_PROPERTY(
      bool showInfo READ showInfo WRITE setShowInfo NOTIFY levelFilterChanged)
  Q_PROPERTY(bool showWarnings READ showWarnings WRITE setShowWarnings NOTIFY
                 levelFilterChanged)
  Q_PROPERTY(bool showErrors READ showErrors WRITE setShowErrors NOTIFY
                 levelFilterChanged)
  Q_PROPERTY(int infoCount READ infoCount NOTIFY levelCountsChanged)
  Q_PROPERTY(int warningCount READ warningCount NOTIFY levelCountsChanged)
  Q_PROPERTY(int errorCount READ errorCount NOTIFY levelCountsChanged)

public:
  enum Roles {
    LevelRole = Qt::UserRole + 1,
    TimeRole,
    MessageRole,
    ColorRole,
    RepeatRole,
    SelectedRole
  };

  explicit PhLogPanelModel(QObject *parent = nullptr);

  int rowCount(const QModelIndex &parent = {}) const override;
  QVariant data(const QModelIndex &index, int role) const override;
  QHash<int, QByteArray> roleNames() const override;

  bool collapse() const { return _collapse; }
  void setCollapse(bool collapse);
  QString filterText() const { return _filterText; }
  void setFilterText(const QString &text);
  bool showInfo() const { return _shown[Info]; }
  void setShowInfo(bool show) { setShown(Info, show); }
  bool showWarnings() const { return _shown[Warning]; }
  void setShowWarnings(bool show) { setShown(Warning, show); }
  bool showErrors() const { return _shown[Error]; }
  void setShowErrors(bool show) { setShown(Error, show); }
  int infoCount() const { return _counts[Info]; }
  int warningCount() const { return _counts[Warning]; }
  int errorCount() const { return _counts[Error]; }

  Q_INVOKABLE void clear();
  // modifiers: Qt.KeyboardModifiers of the click (Ctrl toggles, Shift extends).
  Q_INVOKABLE void select(int row, int modifiers);
  Q_INVOKABLE void selectAll();
  Q_INVOKABLE void copySelection() const;
  Q_INVOKABLE void showContextMenu(int row);

public slots:
  void appendEntry(int level, const QString &time, const QString &message);

signals:
  void countChanged();
  void collapseChanged();
  void filterTextChanged();
  void levelFilterChanged();
  void levelCountsChanged();

private:
  enum Bucket { Info, Warning, Error, BucketCount };

  struct Row {
    int first;  // entry that defines the row and keys the selection
    int last;   // latest occurrence, for the time column
    int repeat; // occurrences folded into this row
  };

  static Bucket bucketOf(int level);
  static QColor colorForLevel(int level);
  bool accepts(const PhLogEntry &entry) const;
  void setShown(Bucket bucket, bool show);
  void rebuild();
  void addRow(int entryIndex, bool notify);
  QString formatRows(bool withPrefix, bool selectedOnly) const;
  void emitSelectionChanged();

  QList<PhLogEntry> _entries;
  QList<Row> _rows;
  QHash<QPair<int, QString>, int> _groupRows;
  QSet<int> _selected;
  int _anchorRow = -1;

  bool _collapse = false;
  QString _filterText;
  bool _shown[BucketCount] = {true, true, true};
  int _counts[BucketCount] = {0, 0, 0};
};
