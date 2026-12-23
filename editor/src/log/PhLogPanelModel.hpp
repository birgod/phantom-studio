#pragma once

#include <QAbstractListModel>
#include <QColor>
#include <QHash>
#include <QList>
#include <QMap>
#include <QObject>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QVariantMap>

struct PhLogEntry {
  qint64 seq; // never reused, so it keys rows and selection across trims
  int level;
  QString time;
  QString message;
  QString category;
  QString file; // absolute; empty when the message names no place
  int line;
  bool typed; // of the prompt, not of the engine (PhLogPrompt)
};

// Keeps the newest entries up to PhLogSettings::historyLimit; the rows are the
// entries that pass the level toggles, the categories and the filter. With
// collapse on, identical (level, message) entries share the row of their first
// occurrence and count up instead of appending.
//
// Rows are always in ascending order of their first entry, which is what lets a
// row be found again from a sequence number after the model is rebuilt.
class PhLogPanelModel : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
  Q_PROPERTY(
      bool collapse READ collapse WRITE setCollapse NOTIFY collapseChanged)
  Q_PROPERTY(QString filterText READ filterText WRITE setFilterText NOTIFY
                 filterChanged)
  Q_PROPERTY(bool filterRegex READ filterRegex WRITE setFilterRegex NOTIFY
                 filterChanged)
  Q_PROPERTY(bool filterValid READ filterValid NOTIFY filterChanged)
  Q_PROPERTY(
      bool showInfo READ showInfo WRITE setShowInfo NOTIFY levelFilterChanged)
  Q_PROPERTY(bool showWarnings READ showWarnings WRITE setShowWarnings NOTIFY
                 levelFilterChanged)
  Q_PROPERTY(bool showErrors READ showErrors WRITE setShowErrors NOTIFY
                 levelFilterChanged)
  Q_PROPERTY(int infoCount READ infoCount NOTIFY levelCountsChanged)
  Q_PROPERTY(int warningCount READ warningCount NOTIFY levelCountsChanged)
  Q_PROPERTY(int errorCount READ errorCount NOTIFY levelCountsChanged)
  Q_PROPERTY(
      int hiddenCategoryCount READ hiddenCategoryCount NOTIFY categoriesChanged)
  Q_PROPERTY(QVariantMap current READ current NOTIFY currentChanged)
  Q_PROPERTY(qreal detailHeight READ detailHeight WRITE setDetailHeight NOTIFY
                 detailHeightChanged)

public:
  enum Roles {
    LevelRole = Qt::UserRole + 1,
    TimeRole,
    MessageRole,
    ColorRole,
    CategoryRole,
    RepeatRole,
    SelectedRole,
    HasSourceRole
  };

  explicit PhLogPanelModel(QObject *parent = nullptr);

  int rowCount(const QModelIndex &parent = {}) const override;
  QVariant data(const QModelIndex &index, int role) const override;
  QHash<int, QByteArray> roleNames() const override;

  bool collapse() const { return _collapse; }
  void setCollapse(bool collapse);
  QString filterText() const { return _filterText; }
  void setFilterText(const QString &text);
  bool filterRegex() const { return _filterRegex; }
  void setFilterRegex(bool regex);
  bool filterValid() const { return _filterValid; }
  bool showInfo() const { return _shown[Info]; }
  void setShowInfo(bool show) { setShown(Info, show); }
  bool showWarnings() const { return _shown[Warning]; }
  void setShowWarnings(bool show) { setShown(Warning, show); }
  bool showErrors() const { return _shown[Error]; }
  void setShowErrors(bool show) { setShown(Error, show); }
  int infoCount() const { return _counts[Info]; }
  int warningCount() const { return _counts[Warning]; }
  int errorCount() const { return _counts[Error]; }
  // The newest warning or error, whatever the filters hide: {message,
  // isError}. Empty when none came since the log was cleared.
  QVariantMap lastProblem() const { return _lastProblem; }
  int hiddenCategoryCount() const { return _hiddenCategories.size(); }
  QVariantMap current() const;
  qreal detailHeight() const { return _detailHeight; }
  void setDetailHeight(qreal height);

  Q_INVOKABLE void clear();
  // modifiers: Qt.KeyboardModifiers of the click (Ctrl toggles, Shift extends).
  Q_INVOKABLE void select(int row, int modifiers);
  Q_INVOKABLE void selectAll();
  Q_INVOKABLE void copySelection() const;
  // Row -1 opens the current entry's source.
  Q_INVOKABLE void openSource(int row = -1);
  Q_INVOKABLE void showContextMenu(int row);
  Q_INVOKABLE void showCategoryMenu();

public slots:
  void appendEntry(int level, const QString &time, const QString &message,
                   const QString &file, int line);
  // What was typed at the prompt, or an answer to it. The one who typed it is
  // looking: it shows whatever the level toggles say, is never folded into an
  // earlier row, and is no message, warning or error of the engine's to count.
  void appendTyped(int level, const QString &time, const QString &message);

signals:
  void countChanged();
  void collapseChanged();
  void filterChanged();
  void levelFilterChanged();
  void levelCountsChanged();
  void categoriesChanged();
  void currentChanged();
  void detailHeightChanged();
  void errorAppended();
  void sourceRequested(const QString &file, int line);

private:
  enum Bucket { Info, Warning, Error, BucketCount };

  struct Row {
    qint64 first; // entry that defines the row and keys the selection
    qint64 last;  // latest occurrence, for the time column
    int repeat;   // occurrences folded into this row
  };

  static Bucket bucketOf(int level);
  static QColor colorForLevel(int level);
  const PhLogEntry &entry(qint64 seq) const { return _entries[seq - _base]; }
  int rowOf(qint64 seq) const;
  void append(PhLogEntry entry);
  bool accepts(const PhLogEntry &entry) const;
  bool hasSource(const QString &file) const;
  void setShown(Bucket bucket, bool show);
  void setCategoryHidden(const QString &category, bool hidden);
  void rebuild();
  void addRow(const PhLogEntry &entry, bool notify);
  void trimHistory();
  bool hasSelection() const;
  QString formatRows(bool withPrefix, bool selectedOnly) const;
  void emitSelectionChanged();
  void persist();

  QList<PhLogEntry> _entries;
  qint64 _base = 0; // seq of _entries.front()
  QList<Row> _rows;
  QHash<QPair<int, QString>, int> _groupRows;
  QSet<qint64> _selected;
  qint64 _currentSeq = -1; // anchor of the selection, shown in the detail pane

  bool _collapse = false;
  QString _filterText;
  bool _filterRegex = false;
  bool _filterValid = true;
  QRegularExpression _filterPattern;
  bool _shown[BucketCount] = {true, true, true};
  int _counts[BucketCount] = {0, 0, 0};
  QVariantMap _lastProblem;
  QMap<QString, int> _categoryCounts;
  QSet<QString> _hiddenCategories;
  qreal _detailHeight = 120;
  mutable QHash<QString, bool> _fileExists;
};
