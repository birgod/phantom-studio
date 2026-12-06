#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <optional>
#include <string>
#include <vector>

class PhImage;

// Something the person put in the conversation alongside their message: a
// picture to look at, a file to read, or one of the project's own assets.
//
// An asset travels as its id rather than its bytes: the agent already has tools
// that open assets, and a 3D model is not something to paste into a prompt.
struct PH_API PhAgentAttachment {
  enum class Kind { Image, Text, Asset, Document };

  Kind kind = Kind::Image;
  std::string name;     // what to call it in the conversation
  std::string mimeType; // Image / Document
  std::string base64;   // Image / Document
  std::string text;     // Text, already cut to a sane length
  std::string assetId;  // Asset
  std::string path;     // where it came from, when it came from a file
  size_t bytes = 0;     // of the original
  int width = 0;        // Image: as sent
  int height = 0;
  bool truncated = false;

  // Reads a file as an image or as text; returns nothing and says why for
  // anything else (a binary the agent could only stare at). Large images are
  // scaled down and re-encoded, long text is cut.
  static std::optional<PhAgentAttachment> fromFile(const std::string &path,
                                                   std::string &error);
  // A picture made in the engine (a camera frame), scaled to what a model
  // takes whole -- or to `longestSide`, when that is smaller (0 = as large as
  // a model takes). JPEG, which is what a photograph wants and what keeps a
  // frame sent every few seconds small.
  static std::optional<PhAgentAttachment> fromImage(const PhImage &image,
                                                    const std::string &name,
                                                    std::string &error,
                                                    int longestSide = 0);
  static PhAgentAttachment fromAsset(const std::string &assetId,
                                     const std::string &name);

  // What the transcript keeps: enough to show a chip, never the bytes.
  PhArchive describe() const;
};

PH_API const char *phAgentAttachmentKindName(PhAgentAttachment::Kind kind);

// The part of the attachments that goes into the message text: files as their
// contents, assets as what to ask for them by. Images are left out -- they
// travel as images.
PH_API std::string
phAgentAttachmentsAsText(const std::vector<PhAgentAttachment> &attachments);
