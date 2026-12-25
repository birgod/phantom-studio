#pragma once

#include "codec/3d/Ph3dCodec.hpp"
#include "codec/image/PhPictureCompression.hpp"
#include "serialization/PhArchive.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

class PhTypeInfo;

// Makes what an exported project has in place of its pictures and models: a
// picture of a surface in blocks the GPU samples as they are, and a model as
// its file was read. They load faster, take less of the GPU's memory, and are
// no files another program opens.
//
// A picture is seen a little differently then, so only one that nothing but
// materials use is made so, or one that says so (PhTextureCompression). Which
// those are is known when all of the project was gone through: first the
// assets, then whatever may name one.
class PhProjectCook {
public:
  explicit PhProjectCook(bool compressesPictures);

  // An asset (what its .asset says) and the file it is read from, by its name
  // in the project.
  void addAsset(const PhArchive &asset, const std::string &source);

  // Whatever may name one: a scene or a resource, an asset (what was changed on
  // it), and any other text (a script).
  void lookThrough(const PhArchive &document);
  void lookThroughAsset(const PhArchive &asset);
  void lookThroughText(const std::string &text);

  // Whether the file is a model that may be made one of the engine's. What only
  // it is read from is no longer needed then.
  bool isModel(const std::string &source) const;
  // Whether it is that or a picture, and has nobody's name in it.
  bool isCooked(const std::string &source) const;

  // What the pack is to have in place of the file; nothing when that is the
  // file itself.
  std::optional<std::vector<uint8_t>> cook(const std::string &source,
                                           const std::filesystem::path &file);
  // How many pictures were compressed, those of models too.
  size_t compressed() const { return _compressed; }

private:
  // What names an asset, or a part of one ("<asset>#tex:...").
  struct Uses {
    std::optional<PhPictureUse> as;
    bool otherwise = false; // not only by what is a surface's
  };
  struct Asset {
    std::string id;
    std::string type;
    PhArchive changed; // on it, since its file was read
    PhArchive parts;   // and on the parts of a model, by their names
  };

  void use(const std::string &name, std::optional<PhPictureUse> as);
  void look(const PhArchive &node, PhTypeInfo *owner,
            std::optional<PhPictureUse> as);
  // As what a picture is to be compressed, if at all: from what was changed on
  // it, what names it, what else it is known to be used for, and whether it is
  // to be seen pixel by pixel.
  std::optional<PhPictureUse> compressionOf(const PhArchive *changed,
                                            const std::string &name,
                                            std::optional<PhPictureUse> known,
                                            bool hasPixels) const;
  std::optional<std::vector<uint8_t>>
  cookPicture(const std::vector<Asset> &assets,
              const std::filesystem::path &file);
  std::optional<std::vector<uint8_t>>
  cookModel(const Asset &asset, const std::filesystem::path &file);

  bool _compressesPictures;
  size_t _compressed = 0;
  std::map<std::string, std::vector<Asset>>
      _assets;                       // by what they are read from
  std::map<std::string, Uses> _uses; // of what names pictures and models have
};
