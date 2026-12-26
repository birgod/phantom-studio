#pragma once

#include "common/PhEditorApi.hpp"
#include <asset/PhAssetSource.hpp>

#include <QAbstractListModel>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <stop_token>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

class PhWorkLine;
class QWidget;

// What the Online Assets panel shows: what an asset site offers
// (PhAssetSourceServer), one row each, and the one of it that is chosen.
//
// Nothing is asked of a site before the panel is up, and all of it is asked on
// threads beside.
class PH_EDITOR_API PhOnlineAssetsModel : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(QStringList sources READ sources NOTIFY sourcesChanged)
  Q_PROPERTY(QString source READ source WRITE setSource NOTIFY sourcesChanged)
  Q_PROPERTY(QString credit READ credit NOTIFY sourcesChanged)
  Q_PROPERTY(QString website READ website NOTIFY sourcesChanged)
  // {name, version, url, terms, isProtected, isNonCommercial} of
  // PhAssetSource::restrictedLicense(); empty for none. Its assets are listed
  // once someone agreed to it.
  Q_PROPERTY(QVariantMap restrictedLicense READ restrictedLicense NOTIFY
                 sourcesChanged)
  Q_PROPERTY(bool withRestricted READ withRestricted NOTIFY queryChanged)
  // "" for every kind, and then what the source has: "Model", "Material",
  // "Environment".
  Q_PROPERTY(QStringList kinds READ kinds NOTIFY sourcesChanged)
  Q_PROPERTY(QString kind READ kind WRITE setKind NOTIFY queryChanged)
  Q_PROPERTY(QString search READ search WRITE setSearch NOTIFY queryChanged)
  // [{id, name}] of the kind, once the source has said them; `category` is an
  // id, or "" for all of them.
  Q_PROPERTY(QVariantList categories READ categories NOTIFY categoriesChanged)
  Q_PROPERTY(
      QString category READ category WRITE setCategory NOTIFY queryChanged)
  // [{id, name}], where there is more than one to choose from: the restricted
  // ones once they are agreed to. `license` is an id, or "" for all of them.
  Q_PROPERTY(QVariantList licenses READ licenses NOTIFY queryChanged)
  Q_PROPERTY(QString license READ license WRITE setLicense NOTIFY queryChanged)
  // What the source can list by: "Relevance", "Popular", "Newest", "Name".
  Q_PROPERTY(QStringList sorts READ sorts NOTIFY sourcesChanged)
  Q_PROPERTY(QString sort READ sort WRITE setSort NOTIFY queryChanged)

  // False where a model's file does not say how large the thing is: it is then
  // multiplied as it is added, by `modelScale`, or with `autoScalesModels` by
  // what its size tells. Both are remembered.
  Q_PROPERTY(bool hasRealSizes READ hasRealSizes NOTIFY sourcesChanged)
  Q_PROPERTY(bool autoScalesModels READ autoScalesModels WRITE
                 setAutoScalesModels NOTIFY modelScaleChanged)
  Q_PROPERTY(double modelScale READ modelScale WRITE setModelScale NOTIFY
                 modelScaleChanged)
  // The settings section the source's account is given in; "" for none.
  Q_PROPERTY(QString settingsSection READ settingsSection NOTIFY sourcesChanged)

  // "", "searching", "ready" or "failed", and then `error`.
  Q_PROPERTY(QString state READ state NOTIFY stateChanged)
  Q_PROPERTY(QString error READ error NOTIFY stateChanged)
  // How many fit; when the site does not say, those shown, with isTotalKnown
  // false while there are more.
  Q_PROPERTY(int total READ total NOTIFY stateChanged)
  Q_PROPERTY(bool isTotalKnown READ isTotalKnown NOTIFY stateChanged)

  // {id, name, kind} and what PhAssetOrigins::describe says of it; empty for
  // none.
  Q_PROPERTY(QVariantMap chosen READ chosen NOTIFY chosenChanged)
  // Its sizes: [{name, bytes, isInProject}]; empty while they are asked for.
  Q_PROPERTY(QVariantList variants READ variants NOTIFY chosenChanged)
  Q_PROPERTY(int variant READ variant WRITE setVariant NOTIFY chosenChanged)
  // The project has the chosen one in the chosen size.
  Q_PROPERTY(bool isInProject READ isInProject NOTIFY chosenChanged)

  // One is fetched at a time: its name, and how far it is, from 0 to 1.
  Q_PROPERTY(QString fetching READ fetching NOTIFY fetchingChanged)
  Q_PROPERTY(double progress READ progress NOTIFY fetchingChanged)
  // Why the last one did not become the project's.
  Q_PROPERTY(QString fetchError READ fetchError NOTIFY fetchingChanged)

public:
  enum Roles {
    IdRole = Qt::UserRole + 1,
    NameRole,
    KindRole,
    PictureRole, // a URL; empty until it is there
    // Of PhAssetOrigin.
    ProtectedRole,
    NonCommercialRole,
    RestrictedRole,
    LicenseRole,   // PhAssetOrigins::licenseLabel
    InProjectRole, // in one size or another
  };

  explicit PhOnlineAssetsModel(QObject *parent = nullptr);
  ~PhOnlineAssetsModel() override;

  int rowCount(const QModelIndex &parent = {}) const override;
  QVariant data(const QModelIndex &index,
                int role = Qt::DisplayRole) const override;
  QHash<int, QByteArray> roleNames() const override;
  bool canFetchMore(const QModelIndex &parent) const override;
  void fetchMore(const QModelIndex &parent) override;

  QStringList sources() const { return _sources; }
  QString source() const { return _source; }
  void setSource(const QString &source);
  QString credit() const { return _credit; }
  QString website() const { return _website; }
  QVariantMap restrictedLicense() const;
  bool withRestricted() const;
  QStringList kinds() const { return _kinds; }
  QString kind() const { return _kind; }
  void setKind(const QString &kind);
  QString search() const { return _search; }
  void setSearch(const QString &words);
  QVariantList categories() const;
  QString category() const { return _category; }
  void setCategory(const QString &id);
  QVariantList licenses() const;
  QString license() const { return _license; }
  void setLicense(const QString &id);
  QStringList sorts() const { return _sorts; }
  QString sort() const { return _sort; }
  void setSort(const QString &sort);
  bool hasRealSizes() const { return _hasRealSizes; }
  bool autoScalesModels() const;
  void setAutoScalesModels(bool isAuto);
  double modelScale() const;
  void setModelScale(double scale);
  QString settingsSection() const { return _settingsSection; }
  QString state() const { return _state; }
  QString error() const { return _error; }
  int total() const { return _total; }
  bool isTotalKnown() const { return _isTotalKnown; }
  QVariantMap chosen() const;
  QVariantList variants() const;
  int variant() const { return _variant; }
  void setVariant(int index);
  bool isInProject() const;
  QString fetching() const { return _fetching; }
  double progress() const { return _progress; }
  QString fetchError() const { return _fetchError; }

  // Asks the source for the first time when `widget` comes up.
  void follow(QWidget *widget);

  // Someone read the source's restricted licence and agrees to it: remembered,
  // for this version of it, until they want its assets no more.
  Q_INVOKABLE void agreeToLicense();
  Q_INVOKABLE void leaveRestrictedOut();
  // Asks again what is asked now.
  Q_INVOKABLE void refresh();
  Q_INVOKABLE void choose(const QString &id);
  // The chosen one, in the chosen size, made the project's. One it has is only
  // shown.
  Q_INVOKABLE void addToProject();
  Q_INVOKABLE void showInProject();
  Q_INVOKABLE void cancelFetching();
  // The page of the chosen one, its licence, or the source's own.
  Q_INVOKABLE void openLink(const QString &url);

signals:
  void sourcesChanged();
  void queryChanged();
  void categoriesChanged();
  void modelScaleChanged();
  void stateChanged();
  void chosenChanged();
  void fetchingChanged();
  // The asset to use, in the project.
  void added(const QString &path);
  // The person wants to see where in the project it is.
  void shown(const QString &path);

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  struct Row {
    PhOnlineAsset asset;
    QString picture;
  };

  void readSources();
  // From any thread: something in the project changed. It is looked at once,
  // when all that is going on now is done.
  void noteProject();
  void readProject();
  // The sizes the project has it in; null for none.
  const std::set<std::string> *broughtOf(const PhOnlineAsset &asset) const;
  void ask(size_t offset);
  // Unless they are known. A source that does not answer has none to show.
  void askCategories();
  void showPage(PhOnlineAssetPage page, size_t offset);
  void showVariants(std::vector<PhOnlineAssetVariant> variants);
  void endFetching(const QString &error);
  void setState(const QString &state, const QString &error = {});

  QStringList _sources;
  QString _source;
  QString _credit;
  QString _website;
  PhRestrictedLicense _restricted;
  QStringList _kinds;
  QString _kind;
  QString _search;
  // What the sources said, by their name and the kind.
  std::map<std::pair<QString, QString>, std::vector<PhOnlineAssetCategory>>
      _categories;
  QString _category;
  std::vector<PhOnlineAssetLicense> _licenses;
  QString _license;
  QStringList _sorts;
  QString _sort;
  bool _hasRealSizes = true;
  QString _settingsSection;
  QString _state;
  QString _error;
  int _total = 0;
  bool _isTotalKnown = true;
  size_t _next = 0; // where the page after those shown starts
  std::vector<Row> _rows;
  bool _isUp = false; // the panel has been seen
  // Asks once the typing pauses: some sites are asked anew for each search.
  QTimer _typing;
  // What comes back for an older question is not shown.
  uint64_t _question = 0;

  std::unique_ptr<PhOnlineAsset> _chosen;
  std::vector<PhOnlineAssetVariant> _variants;
  int _variant = -1;
  // What the project has: the sizes, by site, the site's id and kind.
  std::map<std::tuple<std::string, std::string, PhOnlineAssetKind>,
           std::set<std::string>>
      _brought;
  QTimer _looking;
  // The size picked last, kept from one to the next.
  std::string _size = "2k";

  QString _fetching;
  double _progress = 0.0;
  QString _fetchError;
  uint64_t _fetch = 0;
  std::stop_source _stopFetching;

  uint64_t _connection = 0;
  uint64_t _assetsConnection = 0;
  uint64_t _openedConnection = 0;
  uint64_t _closingConnection = 0;
  // Declared last: joined first, while what they post back to still exists.
  std::unique_ptr<PhWorkLine> _asking;
  std::unique_ptr<PhWorkLine> _sorting; // the categories
  std::unique_ptr<PhWorkLine> _choosing;
  std::unique_ptr<PhWorkLine> _downloading;
  std::vector<std::unique_ptr<PhWorkLine>> _picturing;
};
