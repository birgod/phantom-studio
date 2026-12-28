#pragma once

#include "asset/PhAsset.hpp"
#include "asset/PhAssetImporter.hpp"
#include "serialization/PhReflectionArchive.hpp"
#include <core/PhSubsystem.hpp>
#include <reflection/PhApi.hpp>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

class PhResource;
class PhResourceContainer;
class PhResourceServer;
class PhTypeInfo;

// A read-only asset root contributed by a plugin.
//
// Plugin assets are never editable. A plugin update replaces its bundle, so
// anything a user changed there would vanish with it; the project's own
// /assets is the only place edits belong.
struct PH_API PhAssetMount {
  std::string pluginId;
  std::string prefix; // "plugin://Mujoco/"
  std::string root;   // absolute path of the mounted directory
  // False while its plugin runs on in a project that does not use it: what is
  // in it still loads by path, and nothing offers it (isOffered).
  bool offered = true;
};

// What PhAssetServer tells.
struct PH_API PhAssetModifiedEvent {
  std::string assetPath;
  bool modified = false;
};
struct PH_API PhAssetsChangedEvent {
  // Old and new for a rename or a move.
  std::vector<std::string> paths;
  // An asset or a folder went from paths[0] to paths[1]. Two paths alone do
  // not say so: an import of two files names both.
  bool moved = false;
};

class PH_API PhAssetServer : public PhSubsystem {
public:
  bool initialize() override;
  void finalize() override;

  const PhAsset *findById(const std::string &id) const;
  const PhAsset *findByPath(const std::string &assetPath) const;
  PhAsset assetById(const std::string &id) const;
  PhAsset assetByPath(const std::string &assetPath) const;
  std::vector<const PhAsset *>
  getAssetsInDirectory(const std::string &dirPath) const;
  std::vector<const PhAsset *> allAssets() const;

  // Where the .asset for an id lives. Empty when nothing owns that id -- a
  // resource built at runtime has no file behind it.
  std::string pathForId(const std::string &id) const;
  std::vector<std::string> assetPaths() const;
  // Asset paths (the keys used by getByPath) of assets whose reflected type is
  // typeName or derives from it. Used to populate asset pickers.
  std::vector<std::string> assetPathsOfType(const std::string &typeName) const;

  // Load a single .asset file and register it.
  bool loadAsset(const std::string &assetPath);

  // Recursively scan a directory and load all .asset files found.
  int scanDirectory(const std::string &rootPath);
  // The same for a folder that was just written into the project, and tells
  // changed().
  int adoptFolder(const std::string &path);

  // Unregister every asset but the plugins' -- the project's -- along with
  // what is known of their edits and their resources. PhEngine calls this as
  // a project closes: kept, the last one's assets would still be saved, an
  // instance asset's data (assets://...) would land in the next project, and
  // its resources would be handed out again with their unsaved edits.
  void unloadProjectAssets();

  // Mount a plugin's asset directory read-only and register what is in it.
  // Called by PhPluginServer for a plugin whose manifest declares [assets].
  int mountPluginAssets(const std::string &pluginId, const std::string &root);
  // Unregister the plugin's assets and drop the mount.
  void unmountPluginAssets(const std::string &pluginId);
  const std::vector<PhAssetMount> &mounts() const { return _mounts; }

  // The plugin mount a path lives under, or null. Everything else -- the
  // project's own assets, a scratch directory in a test -- is writable.
  const PhAssetMount *mountFor(const std::string &path) const;
  bool isWritable(const std::string &path) const { return !mountFor(path); }
  // Sets a plugin's mount aside, or takes it up again: unmounting it would
  // take away what a scene open, or the plugin itself, holds of it.
  void setPluginAssetsOffered(const std::string &pluginId, bool offered);
  // Whether an asset is one to offer -- in a browser, a picker -- rather than
  // in a mount set aside.
  bool isOffered(const std::string &assetPath) const;

  void unloadAsset(const std::string &assetPath);

  // Register an importer. Plugins call this to teach the project a format; the
  // engine registers catch-all file/folder importers at initialize(). Highest
  // priority accepting the source wins.
  void registerImporter(std::shared_ptr<PhAssetImporter> importer);
  void unregisterImporter(const std::string &name);
  // The importer that would handle this path, or null.
  PhAssetImporter *importerFor(const std::string &sourcePath) const;
  // True when some importer accepts the path -- what the browser uses to decide
  // whether a raw file is worth showing.
  bool canImport(const std::string &sourcePath) const;

  // Single import entry point: resolves the importer, runs it, writes every
  // .asset it produced and registers them. Files and folders, copies and
  // references all take this one path. Returns the result (check `succeeded`).
  PhImportResult importAsset(const std::string &sourcePath,
                             const std::string &assetDir,
                             PhAssetMode mode = PhAssetMode::Copy,
                             const std::string &options = {});
  // The same, writing over nothing: what comes in takes names that are free.
  PhImportResult importBeside(const std::string &sourcePath,
                              const std::string &assetDir,
                              PhAssetMode mode = PhAssetMode::Copy,
                              const std::string &options = {});
  // What importAsset would write over: files, or a folder it would mix with.
  std::vector<std::string>
  importWouldReplace(const std::string &sourcePath, const std::string &assetDir,
                     PhAssetMode mode = PhAssetMode::Copy) const;

  // Re-run the importer that produced this asset, with the options it was
  // imported with. Keeps the asset's id so existing references survive. What
  // is open of it is read again at the next safe point
  // (PhResourceServer::queueReload), its edits staying -- but for a text, a
  // graph or a scene, whose edits are the file: PhResource::reload() is what
  // drops those.
  bool reimport(const std::string &assetPath);
  // Whether that has something to do for it: a file made it that is not itself
  // what is edited here, and it is not a plugin's.
  bool isReimportable(const std::string &assetPath) const;

  // Say where an asset is from, and write that into its .asset.
  bool setOrigin(const std::string &assetPath, const PhAssetOrigin &origin);
  // Say what a property of an imported asset is in place of what its file
  // gives, and write that into its .asset, as saveOverrides() would once it is
  // edited: without reading the file, however large it is. What is open of it
  // has the value too.
  bool setOverride(const std::string &assetPath, const std::string &property,
                   const PhArchive &value);

  // Create a blank .asset of the given type at assetPath.
  //
  // `sourceExtension` picks among the formats a type claims, for the ones that
  // write a file the user edits: a script asset is Python or C# depending on
  // which the caller asked for. Empty takes the type's first, which is what a
  // type with only one format wants.
  //
  // `variant` is which of the things a type can be made as: for a script the
  // engine type it extends (empty takes the conventional one; the editor passes
  // one when the place it was created from implies it).
  //
  // False, and nothing is written, when the .asset or its data file is already
  // there: uniqueNewAssetName gives a name that is free.
  bool createAsset(const std::string &typeName, const std::string &assetPath,
                   const std::string &sourceExtension = {},
                   const std::string &variant = {});

  // Move an asset (its .asset file and owned source) to the OS trash and
  // unregister it. Recoverable from the trash.
  bool deleteAsset(const std::string &assetPath);

  // Rename an asset's .asset file and owned source to newBaseName (no ext).
  bool renameAsset(const std::string &assetPath,
                   const std::string &newBaseName);

  // A collision-free base name (no extension) in dir: returns baseName, or
  // "baseName N" for the smallest N>=1 whose "<dir>/<name>.asset" is free.
  // excludePath (an existing .asset) is the one being renamed: its own files
  // are ignored, so renaming to the same name does not bump it, and the name
  // is free for its data file too.
  std::string uniqueAssetBaseName(const std::string &dir,
                                  const std::string &baseName,
                                  const std::string &excludePath = {}) const;
  // The same for an asset about to be made: free for the data file createAsset
  // writes for this type (and `sourceExtension`) as well.
  std::string uniqueNewAssetName(const std::string &typeName,
                                 const std::string &dir,
                                 const std::string &baseName,
                                 const std::string &sourceExtension = {}) const;

  // Create a new folder named `name` under parentDir.
  bool createFolder(const std::string &parentDir, const std::string &name);

  // Move a folder (and unregister assets under it) to the OS trash.
  bool deleteFolder(const std::string &dirPath);

  // Rename a folder and rescan the assets under its new path.
  bool renameFolder(const std::string &dirPath, const std::string &newName);

  // Copy what `path` names into destDir, the way a paste does. An asset gets a
  // fresh id and its own copy of a project-owned data file (a reference keeps
  // pointing at the same external file); a folder is copied whole, every asset
  // in it the same way; any other file is copied as it is. A name already taken
  // is auto-numbered ("Rock" -> "Rock 1"). The source may be read-only -- a
  // plugin's asset copied into the project is a copy the user can change --
  // but destDir may not.
  //
  // Returns the path of the copy, or empty when nothing was copied.
  std::string copy(const std::string &path, const std::string &destDir);

  // Move what `path` names into destDir, the way a cut and paste does. An
  // asset keeps its id, so every reference to it still holds; the data file
  // next to it goes with it, and a folder takes everything in it along.
  // Refused when the name is already taken there -- renaming instead would
  // quietly change what a script is imported by -- and for anything in a
  // plugin's read-only assets, on either side.
  //
  // Returns the path it now has (the same one when it was already there), or
  // empty when nothing moved.
  std::string move(const std::string &path, const std::string &destDir);

  // The ResourceServer assets are opened into. Defaults to the engine's; set
  // it explicitly when driving an AssetServer standalone (tests, tools).
  void setResourceServer(PhResourceServer *rs);
  PhResourceServer *resourceServer() const;

  // Open the asset's source file and return the resource it produced. Null when
  // the asset is unknown or is not source-backed (a scene, say) -- opening it
  // is still a no-op success in that case.
  //
  // Callers no longer pass a ResourceServer: the one place that knows which
  // server to use is this one, so nothing has to thread it through.
  std::shared_ptr<PhResource> openAsset(const std::string &assetPath);

  // Write one opened instance-backed resource (an internal asset whose source
  // is a .res TOML) back to its data file. False when the asset is not one, or
  // when writing failed. Lets an editor save the single document it has open
  // instead of the whole project.
  bool saveInstanceAsset(const std::string &assetPath);

  // Write what was changed on one opened source-backed resource (an imported
  // image, a model's textures) into its .asset, as the properties that differ
  // from what its file produced. The file itself is never touched. False when
  // the asset is not opened, not source-backed, or writing failed.
  bool saveOverrides(const std::string &assetPath);

  // Both of the above for every asset. Called on project save, mirroring how
  // scenes persist.
  void saveAssets();

  // Whether saving an opened asset would write anything: an instance-backed
  // resource that no longer holds what its .res does, an imported one whose
  // edits differ from the overrides its .asset keeps. Asked now.
  bool isAssetModified(const std::string &assetPath);
  // The paths of the opened assets that are.
  std::vector<std::string> modifiedAssets();
  // On the thread that runs update(), whenever an asset comes to need saving
  // or stops to. While anyone listens, update() looks again after any edit and
  // every second (a resource can be set without a command: a remote tool, a
  // script).
  PhSignal<PhAssetModifiedEvent> &modifiedChanged();
  // On the thread that made the change, whenever assets or folders come or
  // go: imported, created, deleted, renamed, moved, copied. What lets a view
  // of the project show what a script, a remote tool or a plugin did.
  PhSignal<PhAssetsChangedEvent> &changed();
  // Once per engine update, on the thread resources are edited on.
  void update();

  // Open an asset by its id (resolves the path internally).
  std::shared_ptr<PhResource> openAssetById(const std::string &id);

  // Every non-scene asset made in the resource cache and read ahead on a
  // loading thread -- while the content held fits the memory budget; past it
  // the rest are read when something uses them (PhResourceLoad::IfRoom).
  void preloadAll();

  // Map a file extension (lower-case, no dot) to an asset type name.
  static std::string typeForExtension(const std::string &ext);

  // Absolute path of an asset's data file. Every mode names its file directly:
  // project-owned data through an assets:// URI, a reference through an
  // absolute external path.
  static std::string resolveSource(const PhAsset &asset);

  // The assets opened ahead that this server has yet to see, by id.
  class OpenedAhead {
  public:
    void add(const std::string &id) {
      const std::lock_guard lock(_mutex);
      _ids.insert(id);
    }
    std::set<std::string> takeAll() {
      const std::lock_guard lock(_mutex);
      return std::exchange(_ids, {});
    }

  private:
    std::mutex _mutex;
    std::set<std::string> _ids;
  };

  // What a loading thread may do with an asset ahead of this server's thread:
  // open its resource (`opensAhead`: read from a file of its own -- a picture,
  // a model -- which asks this server nothing), or read its file for the ids
  // it names (`readsIds`: a scene, a prefab, a .res). By id, a snapshot.
  struct AheadAsset {
    PhTypeInfo *type = nullptr;
    std::string source;
    bool opensAhead = false;
    bool readsIds = false;
    std::shared_ptr<OpenedAhead> opened;
  };
  std::unordered_map<std::string, AheadAsset> aheadAssets() const;
  // Opens the resource of one that `opensAhead`, on whatever thread. It is as
  // its file has it until adoptOpenedAhead(), on this server's thread, puts on
  // what the assets say otherwise (their overrides): before a scene that was
  // read ahead is made of them.
  static void openAhead(const std::string &id, const AheadAsset &asset,
                        PhResourceServer &resources);
  void adoptOpenedAhead();
  // How an asset's resource is made: its type, read from `source`. Asks this
  // server nothing for a source of the asset's own (not a .res, which reads
  // references back through it).
  static std::shared_ptr<PhResource> makeResource(PhTypeInfo *type,
                                                  const std::string &source);

  // Turns a reference id back into the live resource, opening the asset that
  // holds it on demand (a container for "<asset>#<local>"). What loading a
  // file and assigning a reference by id both need.
  static PhArchiveRefResolver referenceResolver();

  // The value a reference slot takes for the object with this id: a resource,
  // opened on demand, or a live object (a scene node), wrapped as `type` --
  // what the slot refers to -- so the property accepts it. An empty id is the
  // empty reference. Unset, with `error` filled, when nothing has the id or it
  // is not a `type`: an unresolved id stores an empty reference, and whoever
  // asked would be told it worked.
  static PhVariant resolveReference(const std::string &id, PhTypeInfo *type,
                                    std::string *error = nullptr);

  // Store project-local files under assets:// when possible.
  static std::string makeAssetSourcePath(const std::string &path);
  // What a reference asset (a file left where it is) records: relative to the
  // project ("project://../data/clip.mp4") when the file is in the working
  // tree the project is in -- the nearest folder above it holding .git -- so
  // a clone elsewhere still finds it; the absolute path otherwise.
  static std::string makeReferenceSourcePath(const std::string &path);

  // For an open container whose parts are about to be others or hold other
  // things than its file first gave (another variant of a model): `change`
  // sees them as the file made them, and what was edited on each is on it again
  // afterwards -- on one that is gone, when it comes back.
  void changeParts(PhResourceContainer &container,
                   const std::function<void()> &change);

  // List instantiable PhResource-derived type names via reflection.
  std::vector<std::string> availableAssetTypes() const;

private:
  // Tells changed(), on this thread.
  void notifyChanged(const std::vector<std::string> &paths);
  void notifyMoved(const std::string &from, const std::string &to);
  bool registerAsset(PhAsset asset, const std::string &canonicalPath);
  // Remember what a resource just made from its source looks like -- what
  // saving it is compared against -- then put the asset's own overrides on it.
  // From the factory, before it loads: it loads once, as the asset says, not
  // as the file says and then again as each override lands (a knowledge base
  // read its sources with half its settings, dropped what it had and embedded
  // everything again).
  void adoptResource(const PhAsset &asset,
                     const std::shared_ptr<PhResource> &resource);
  // After it is made and its subresources published: adopt it if the factory
  // did not, and put the subresources' overrides on them. Once per resource
  // instance.
  void trackResource(const PhAsset &asset,
                     const std::shared_ptr<PhResource> &resource);
  // Whether saving the asset at this canonical path would write anything, and
  // for an imported one what its overrides would become.
  struct PendingSave;
  // `forSaving` waits for a load under way: what saving writes is what was
  // done, even to one still being read. Otherwise one being read is not
  // compared (nothing has been done to it yet).
  PendingSave pendingSave(const std::string &canonicalPath,
                          bool forSaving = false);
  // What is open of a reimported asset takes what its file is now.
  void readOpenAgain(const PhAsset &asset);
  // Tell an open resource where its file went, without that reading as an
  // edit on the next save.
  void followSourceMove(const std::string &assetId, PhResource &resource,
                        const std::string &newPath);
  // Gives the open resources what they keep for plugins that were not loaded
  // (PhAbsentValues), where one now is. Nor is that an edit.
  void reviveAbsentValues();
  // The one place a write into a plugin's assets is refused. Every mutating
  // entry point above goes through it, the way every gated property edit goes
  // through postPropertyEdit.
  bool refuseReadOnly(const std::string &path, const char *action) const;
  PhImportResult runImport(const PhImportContext &context);
  // The two halves of copy(), past its checks on destDir.
  std::string copyAsset(const std::string &assetPath,
                        const std::string &destDir);
  std::string copyFolder(const std::string &dirPath,
                         const std::string &destDir);
  // The halves of move(), from a canonical source to a free target.
  std::string moveAsset(const std::string &assetPath,
                        const std::string &target);
  std::string moveFolder(const std::string &dirPath, const std::string &target);
  // After the files moved: `asset`, registered at `oldPath`, is now at
  // `newPath`, its data at `newData` (empty: where it was).
  void relocate(const std::string &oldPath, const std::string &newPath,
                PhAsset asset, const std::string &newData);

  std::unordered_map<std::string, PhAsset> _byPath; // canonical path → asset
  std::unordered_map<std::string, std::string> _idToPath; // id → canonical path
  std::vector<std::shared_ptr<PhAssetImporter>> _importers;
  std::vector<PhAssetMount> _mounts;

  // A resource as its file holds it: what the next save diffs against. For a
  // source-backed one, what its file produced before its overrides; for an
  // instance-backed one, what its .res says. Keyed by asset id.
  //
  // Shared and never changed in place: pendingSave() takes the baseline out of
  // the lock to compare against, and a model's animation clips save to
  // hundreds of thousands of archive nodes.
  struct SourceBaseline {
    std::weak_ptr<PhResource> resource;
    bool instanceData = false;
    std::shared_ptr<const PhArchive> state;
    std::unordered_map<std::string, std::shared_ptr<const PhArchive>>
        subresources; // by local id
    bool subresourcesTracked = false;
    // The edits of those the container does not have now (changeParts), which
    // are saved with the others'.
    std::unordered_map<std::string, PhArchive> away;
  };
  std::mutex _baselineMutex;
  std::unordered_map<std::string, SourceBaseline> _baselines;
  std::shared_ptr<OpenedAhead> _openedAhead = std::make_shared<OpenedAhead>();
  PhResourceServer *_resourceServer = nullptr;

  PhSignal<PhAssetModifiedEvent> _modifiedChanged;
  PhSignal<PhAssetsChangedEvent> _changed;
  // Whether update() had anyone to tell last time: a first listener is owed a
  // look at once.
  bool _modifiedListened = false;
  // What the listeners were last told (canonical paths).
  std::mutex _modifiedMutex;
  std::set<std::string> _modifiedAssets;
  // Something may have changed since update() last looked: an edit through
  // the command history, a save, an asset opened.
  std::atomic<bool> _modifiedCheckOwed{true};
  uint64_t _lastModifiedCheckNs = 0;
  uint64_t _historyCallback = 0;
  uint64_t _pluginsCallback = 0;
  // What update() last found for each asset, and the property revisions of
  // its resource and subresources then. update() thread only.
  struct SweepMemo {
    uint64_t revisions = 0;
    uint64_t checkedNs = 0;
    bool modified = false;
  };
  std::unordered_map<std::string, SweepMemo> _sweepMemo; // canonical path
  bool sweepFindsModified(const std::string &canonicalPath, uint64_t nowNs);
  uint64_t revisionsOf(const std::string &canonicalPath);
};
