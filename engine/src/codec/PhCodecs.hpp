#pragma once

#include "codec/3d/Ph3dCodec.hpp"
#include "codec/PhCodecRegistry.hpp"
#include "codec/audio/PhAudioCodec.hpp"
#include "codec/color/PhColorLutCodec.hpp"
#include "codec/document/PhDocumentCodec.hpp"
#include "codec/image/PhImageCodec.hpp"
#include "codec/movie/PhMovieCodec.hpp"
#include "codec/pointcloud/PhPointCloudCodec.hpp"
#include "codec/splat/PhSplatCodec.hpp"
#include "codec/video/PhVideoCodec.hpp"
#include "codec/volume/PhVolumeCodec.hpp"
#include <reflection/PhApi.hpp>

#include <string>
#include <string_view>
#include <vector>

class PhImage;

// Process-wide codec registries, one per domain. Codecs are discovered through
// reflection (see PhCodecRegistry), so these have no registration list to
// maintain: writing a reflected codec class is the whole job.
PH_API PhCodecRegistry<PhImageCodecInterface> &PhImageCodecs();
PH_API PhCodecRegistry<Ph3dCodecInterface> &Ph3dCodecs();
PH_API PhCodecRegistry<PhPointCloudCodecInterface> &PhPointCloudCodecs();
PH_API PhCodecRegistry<PhSplatCodecInterface> &PhSplatCodecs();
PH_API PhCodecRegistry<PhVideoCodecInterface> &PhVideoCodecs();
PH_API PhCodecRegistry<PhAudioCodecInterface> &PhAudioCodecs();
PH_API PhCodecRegistry<PhDocumentCodecInterface> &PhDocumentCodecs();
PH_API PhCodecRegistry<PhMovieCodecInterface> &PhMovieCodecs();
PH_API PhCodecRegistry<PhColorLutCodecInterface> &PhColorLutCodecs();
PH_API PhCodecRegistry<PhVolumeCodecInterface> &PhVolumeCodecs();

// The codec that writes movies with this extension (with or without the dot,
// any case), or null.
PH_API PhMovieCodecInterface *PhMovieCodecFor(std::string_view extension);

// The 3D codec that opens this extension (with or without the dot, any case),
// or null.
PH_API Ph3dCodecInterface *Ph3dCodecForExtension(std::string_view extension);

// The same for a file of volumes, by the extension of its path.
PH_API PhVolumeCodecInterface *PhVolumeCodecFor(const std::string &path);

// The audio codec that reads these bytes, judged by up to 16 leading bytes and
// the extension (with or without the dot, any case); either may be absent. Null
// when none does -- the media backend's turn, or raw PCM.
PH_API PhAudioCodecInterface *PhAudioCodecFor(const uint8_t *header,
                                              size_t headerSize,
                                              std::string_view extension = {});

// Decodes with PhAudioCodecFor's codec. False with the reason in `error`.
PH_API bool PhDecodeAudio(const uint8_t *data, size_t size,
                          PhAudioDecodeResult &out,
                          std::string_view extension = {},
                          std::string *error = nullptr);

// Encodes into the format the extension names ("wav"). False when no codec
// writes it.
PH_API bool PhEncodeAudio(const PhAudioEncodeInput &in,
                          std::string_view extension, PhByteArray &out);

// Decodes an image with the codec its first bytes or the extension (with or
// without the dot, any case) pick. False, `out` as it was, when none reads it.
// An EXR or a Radiance HDR comes as the light it holds (RGBA16F, linear);
// PhImageOps::convert makes the picture for display of it.
PH_API bool PhDecodeImage(const uint8_t *data, size_t size, PhImage &out,
                          std::string_view extension = {},
                          const PhImageDecodeParams &params = {});
// Encodes into the format the extension names ("png", "jpg"). False when no
// codec writes it, or not from pixels like these (other than 8 bits a channel;
// alpha, for a JPEG).
PH_API bool PhEncodeImage(const PhImage &image, std::string_view extension,
                          PhByteArray &out,
                          const PhImageEncodeParams &params = {});
// The same from and to a file; project:// paths work.
PH_API bool PhReadImage(const std::string &path, PhImage &out,
                        const PhImageDecodeParams &params = {});
PH_API bool PhWriteImage(const std::string &path, const PhImage &image,
                         const PhImageEncodeParams &params = {});

// Reads or writes a point cloud with the codec its extension names (.ply,
// .pcd); project:// paths work. False with the reason in `error`.
PH_API bool PhReadPointCloud(const std::string &path, PhPointCloud &out,
                             std::string *error = nullptr);
PH_API bool PhWritePointCloud(const std::string &path,
                              const PhPointCloud &cloud,
                              std::string *error = nullptr);

// Reads a document as text with the codec its first bytes or its extension
// (with or without the dot, any case) pick. False with the reason in `error`.
PH_API bool PhDecodeDocument(const uint8_t *data, size_t size,
                             PhDocumentText &out,
                             std::string_view extension = {},
                             std::string *error = nullptr);
// The same from a file; project:// paths work.
PH_API bool PhReadDocument(const std::string &path, PhDocumentText &out,
                           std::string *error = nullptr);

// Reads a lookup table with the first codec of the extension (with or without
// the dot, any case) that can: a `.cube` is several formats, and the engine's
// own reads one of them. The codec that did, or null with the reason in `error`
// and `out` as it was.
PH_API PhColorLutCodecInterface *PhDecodeColorLut(const uint8_t *data,
                                                  size_t size, PhColorLut &out,
                                                  std::string_view extension,
                                                  std::string *error = nullptr);

// Every extension some codec of a domain opens, sorted and unique. The domain
// is named by its interface's reflected name ("Ph3dCodecInterface"), which is
// how a resource type's PhMeta::CodecExtensions points at it. Empty for a
// domain whose codecs do not declare extensions.
PH_API std::vector<std::string>
PhCodecExtensions(std::string_view interfaceName);
// The same as a file dialog's patterns: "*.exr *.hdr".
PH_API std::string PhCodecPatterns(std::string_view interfaceName);

// Drop every discovered codec, in every registry of any layer (the scene's
// file importers too), so the next lookup rediscovers.
// Called before a plugin module is unmapped: a discovered codec is an instance
// of a class that lives in that module, so it cannot outlive it -- not even
// until the registries are destroyed at exit.
PH_API void PhRefreshCodecs();
