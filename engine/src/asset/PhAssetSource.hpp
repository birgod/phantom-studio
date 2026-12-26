#pragma once

#include "asset/PhAsset.hpp"
#include "network/PhHttpClient.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

// What a thing an asset site offers becomes in a project.
enum class PhOnlineAssetKind : uint8_t {
  Model,       // a file of meshes and what it names
  Material,    // a PBR material made of its pictures
  Environment, // a panorama to light a scene with
};

// One thing a site offers, as its lists show it.
struct PhOnlineAsset {
  std::string id;
  std::string name;
  PhOnlineAssetKind kind = PhOnlineAssetKind::Model;
  std::string description;
  std::vector<std::string> tags;
  std::string picture; // a URL, of a small PNG or JPEG
  // All but the variant, which is chosen later, and the name.
  PhAssetOrigin origin;
};

// What comes first in a list.
enum class PhOnlineAssetSort : uint8_t {
  Relevance, // what fits the words best; without any, as the site has it
  Popular,
  Newest,
  Name,
};

// One of the groups a site sorts its things into.
struct PhOnlineAssetCategory {
  std::string id;
  std::string name;
};

// A licence some of a site's things are under.
struct PhOnlineAssetLicense {
  std::string id; // as PhAssetOrigin::license has it
  std::string name;
  // Of PhAssetSource::restrictedLicense().
  bool isRestricted = false;
};

struct PhOnlineAssetQuery {
  // All of them are to fit. Empty: what the site would show first.
  std::string words;
  // None for every kind.
  std::optional<PhOnlineAssetKind> kind;
  // Ids of PhAssetSource::categories() and licenses(). Empty for all.
  std::string category;
  std::string license;
  // One of PhAssetSource::sorts(). None for the first of them.
  std::optional<PhOnlineAssetSort> sort;
  size_t offset = 0;
  size_t limit = 60;
  // Also those of PhAssetSource::restrictedLicense(). Whoever asks for them
  // knows it and agreed to it.
  bool withRestricted = false;
};

struct PhOnlineAssetPage {
  std::vector<PhOnlineAsset> assets;
  // How many fit, on every page. 0 with assets: the site does not say.
  size_t total = 0;
  // The offset of the page after this one, from a source that passes over some
  // of what the site has. 0: right after these assets, or, with no total, that
  // there are no more.
  size_t next = 0;
};

struct PhOnlineAssetFile {
  // Where it goes in the asset's folder, with '/': other files name it so.
  std::string path;
  std::string url;
  int64_t size = 0; // 0 when the site does not say
  std::string md5;  // in hex; empty when the site does not say
  // A zip: what PhAssetSource::unpacked wants of it takes its place.
  bool isArchive = false;
};

// The maps of a PBR material. PhPbrMaterial3dResource takes the first ones; the
// others are made into those (red is what counts in them).
enum class PhOnlineAssetMap : uint8_t {
  BaseColor,
  Normal, // OpenGL's: green is up
  // Green is roughness, blue is metalness.
  MetalnessRoughness,
  Occlusion, // red
  Emission,
  Roughness,
  Metalness,
  Opacity,
};

// One of the sizes a thing is offered in.
struct PhOnlineAssetVariant {
  std::string name; // "2k"
  std::vector<PhOnlineAssetFile> files;
  // The path of the file the others belong to, also when it is still in an
  // archive. Empty for a material.
  std::string main;
  // Of a material: which file is which map, by its path.
  std::map<PhOnlineAssetMap, std::string> maps;
  // Of a material: what is less than half opaque is not there.
  bool isCutOut = false;

  int64_t size() const {
    int64_t sum = 0;
    for (const PhOnlineAssetFile &file : files)
      sum += file.size;
    return sum;
  }
};

// A licence a site has things under that a work may not use just like that:
// whoever wants them is told what it asks, and agrees to it first.
struct PhRestrictedLicense {
  std::string name; // empty for none
  // Of its text. Who agreed to another one is asked again.
  std::string version;
  std::string url;
  // What it asks, in short, for whoever is about to agree to it.
  std::string terms;
  // What its assets are marked with, of PhAssetOrigin.
  bool isProtected = false;
  bool isNonCommercial = false;
};

// A site assets are got from: a plugin implements it and hands it to
// PhAssetSourceServer. It only says what there is and where; fetching the
// files, and making assets of them, is the server's.
//
// Every call may come from any thread, and several at once.
class PhAssetSource {
public:
  virtual ~PhAssetSource() = default;

  // As a person knows it, and as PhAssetOrigin::provider has it.
  virtual std::string name() const = 0;
  virtual std::string website() const = 0;
  // What is shown beside its assets, where the site asks for that ("Powered by
  // Poly Haven"). Empty for nothing.
  virtual std::string credit() const { return {}; }
  virtual std::vector<PhOnlineAssetKind> kinds() const = 0;
  virtual PhRestrictedLicense restrictedLicense() const { return {}; }
  // What there is to choose from, if anything. Empty where all is under one.
  virtual std::vector<PhOnlineAssetLicense> licenses() const { return {}; }
  // The orders it can list in, the one it does by itself first.
  virtual std::vector<PhOnlineAssetSort> sorts() const { return {}; }
  // Whether a model is as large as the thing it shows. False where that is up
  // to who made it: what comes from there may be brought to a size.
  virtual bool hasRealSizes() const { return true; }
  // The settings section (its reflected name) an account there is given in.
  // Empty for a site that needs none.
  virtual std::string settingsSection() const { return {}; }
  // What every request to the site carries, those for files too: nothing
  // secret, a file may be at another host.
  virtual PhHttpClient::Headers headers() const { return {}; }

  // These ask the network and wait. False, with `error`, when there is no
  // answer; soon after `stop` is asked.
  virtual bool search(const PhOnlineAssetQuery &query, std::stop_token stop,
                      PhOnlineAssetPage &page, std::string &error) = 0;
  // Those things of `kind` are in, or of any kind, by their names. Every one
  // may be asked for as PhOnlineAssetQuery::category with that kind.
  virtual bool categories(std::optional<PhOnlineAssetKind> /*kind*/,
                          std::stop_token, std::vector<PhOnlineAssetCategory> &,
                          std::string & /*error*/) {
    return true;
  }
  // The smallest first.
  virtual bool variants(const PhOnlineAsset &asset, std::stop_token stop,
                        std::vector<PhOnlineAssetVariant> &variants,
                        std::string &error) = 0;
  // Right before `file` is fetched: puts its address in `url`, and its size if
  // it is another, for a site that gives one only to who is about to use it.
  // Asks the network, like those above.
  virtual bool locate(PhOnlineAssetFile &, std::stop_token, std::string &) {
    return true;
  }
  // The files of `variant` are now those in its archives, not yet taken out.
  // Leaves the ones that are wanted, and says which is the main one and which
  // are maps.
  virtual void unpacked(PhOnlineAssetVariant &) const {}
};
