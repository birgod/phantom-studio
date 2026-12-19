#include "ai/PhAgentAttachment.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhBase64.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "os/PhFile.hpp"

#include <algorithm>
#include <filesystem>

namespace {

// What a model can take in whole; a bigger picture is scaled to it.
constexpr int kLongestSide = 1568;
// Past this, a picture is re-encoded rather than sent as it is.
constexpr size_t kMaxImageBytes = 4 * 1024 * 1024;
constexpr size_t kMaxTextBytes = 200 * 1024;

std::string extensionOf(const std::string &path) {
  std::string ext = std::filesystem::path(path).extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  return ext;
}

const char *imageMimeFor(const std::string &extension) {
  if (extension == ".png")
    return "image/png";
  if (extension == ".jpg" || extension == ".jpeg")
    return "image/jpeg";
  if (extension == ".webp")
    return "image/webp";
  if (extension == ".gif")
    return "image/gif";
  return nullptr;
}

bool looksBinary(const std::vector<uint8_t> &bytes) {
  const size_t sample = std::min<size_t>(bytes.size(), 4096);
  for (size_t i = 0; i < sample; ++i)
    if (bytes[i] == 0)
      return true;
  return false;
}

} // namespace

const char *phAgentAttachmentKindName(PhAgentAttachment::Kind kind) {
  switch (kind) {
  case PhAgentAttachment::Kind::Image:
    return "image";
  case PhAgentAttachment::Kind::Text:
    return "text";
  case PhAgentAttachment::Kind::Asset:
    return "asset";
  case PhAgentAttachment::Kind::Document:
    return "document";
  }
  return "image";
}

std::optional<PhAgentAttachment>
PhAgentAttachment::fromImage(const PhImage &image, const std::string &name,
                             std::string &error, int longestSide) {
  if (image.width() <= 0 || image.height() <= 0) {
    error = name + " has no picture";
    return std::nullopt;
  }
  // JPEG takes gray or RGB: a camera's RGBA8 frame loses its (opaque) alpha,
  // and a video's YUV or block-compressed frame is expanded.
  std::shared_ptr<PhImage> rgb;
  if (image.format() != PhPixelFormat::RGB8 &&
      image.format() != PhPixelFormat::R8) {
    rgb = PhImageOps::convert(image, PhPixelFormat::RGB8);
    if (!rgb || !rgb->isValid()) {
      error = name + " is not a picture a model can be shown";
      return std::nullopt;
    }
  }
  const PhImage &opaque = rgb ? *rgb : image;
  const int limit =
      longestSide > 0 ? std::min(longestSide, kLongestSide) : kLongestSide;
  std::shared_ptr<PhImage> scaled;
  if (const int longest = std::max(opaque.width(), opaque.height());
      longest > limit) {
    const float scale = static_cast<float>(limit) / longest;
    scaled = PhImageOps::resize(
        opaque, std::max(1, static_cast<int>(opaque.width() * scale)),
        std::max(1, static_cast<int>(opaque.height() * scale)));
  }
  const PhImage &source = scaled ? *scaled : opaque;
  PhByteArray jpeg;
  if (!PhEncodeImage(source, "jpg", jpeg) || jpeg.empty()) {
    error = "could not encode " + name;
    return std::nullopt;
  }
  PhAgentAttachment attachment;
  attachment.kind = Kind::Image;
  attachment.name = name;
  attachment.mimeType = "image/jpeg";
  attachment.base64 = phBase64Encode(jpeg.data(), jpeg.size());
  attachment.bytes = jpeg.size();
  attachment.width = source.width();
  attachment.height = source.height();
  attachment.truncated = scaled != nullptr;
  return attachment;
}

std::optional<PhAgentAttachment>
PhAgentAttachment::fromFile(const std::string &path, std::string &error) {
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly)) {
    error = "cannot read " + path;
    return std::nullopt;
  }
  std::vector<uint8_t> bytes = file.readAllBytes();
  if (bytes.empty()) {
    error = path + " is empty";
    return std::nullopt;
  }

  PhAgentAttachment attachment;
  attachment.name = std::filesystem::path(path).filename().string();
  attachment.path = path;
  attachment.bytes = bytes.size();

  const std::string extension = extensionOf(path);
  if (const char *mime = imageMimeFor(extension)) {
    attachment.kind = Kind::Image;
    PhImage image;
    const bool decoded = PhDecodeImage(bytes.data(), bytes.size(), image);
    const int longest = decoded ? std::max(image.width(), image.height()) : 0;
    // Send the file as it is when it is already small enough; only a picture
    // too large to be read whole is re-encoded.
    if (decoded && (longest > kLongestSide || bytes.size() > kMaxImageBytes)) {
      std::shared_ptr<PhImage> scaled;
      if (longest > kLongestSide) {
        const float scale = static_cast<float>(kLongestSide) / longest;
        scaled = PhImageOps::resize(
            image, std::max(1, static_cast<int>(image.width() * scale)),
            std::max(1, static_cast<int>(image.height() * scale)));
      }
      const PhImage &source = scaled ? *scaled : image;
      PhByteArray png;
      if (!PhEncodeImage(source, "png", png)) {
        error = "could not re-encode " + attachment.name;
        return std::nullopt;
      }
      attachment.mimeType = "image/png";
      attachment.base64 = phBase64Encode(png.data(), png.size());
      attachment.truncated = true; // scaled down
    } else {
      attachment.mimeType = mime;
      attachment.base64 = phBase64Encode(bytes.data(), bytes.size());
    }
    return attachment;
  }

  // A PDF goes to the model as a document: it reads the pages itself, text and
  // figures alike, which no amount of pasting here would do.
  if (extension == ".pdf") {
    // The API takes 32MB in one request, base64 included.
    constexpr size_t kMaxDocumentBytes = 20 * 1024 * 1024;
    if (bytes.size() > kMaxDocumentBytes) {
      error = attachment.name + " is too large to send (over 20 MB)";
      return std::nullopt;
    }
    attachment.kind = Kind::Document;
    attachment.mimeType = "application/pdf";
    attachment.base64 = phBase64Encode(bytes.data(), bytes.size());
    return attachment;
  }

  if (looksBinary(bytes)) {
    error = attachment.name +
            " is not an image, a PDF or text; put it in the project as an "
            "asset and attach that instead";
    return std::nullopt;
  }

  attachment.kind = Kind::Text;
  attachment.truncated = bytes.size() > kMaxTextBytes;
  const size_t length = std::min(bytes.size(), kMaxTextBytes);
  attachment.text.assign(reinterpret_cast<const char *>(bytes.data()), length);
  return attachment;
}

PhAgentAttachment PhAgentAttachment::fromAsset(const std::string &assetId,
                                               const std::string &name) {
  PhAgentAttachment attachment;
  attachment.kind = Kind::Asset;
  attachment.assetId = assetId;
  attachment.name = name.empty() ? assetId : name;
  return attachment;
}

PhArchive PhAgentAttachment::describe() const {
  PhArchive json = PhArchive::object(
      {{"kind", phAgentAttachmentKindName(kind)}, {"name", name}});
  if (bytes > 0)
    json["bytes"] = bytes;
  if (!assetId.empty())
    json["asset"] = assetId;
  if (truncated)
    json["truncated"] = true;
  return json;
}

std::string
phAgentAttachmentsAsText(const std::vector<PhAgentAttachment> &attachments) {
  std::string out;
  for (const auto &attachment : attachments) {
    if (attachment.kind == PhAgentAttachment::Kind::Image ||
        attachment.kind == PhAgentAttachment::Kind::Document)
      continue;
    if (attachment.kind == PhAgentAttachment::Kind::Asset) {
      out += "\n\n<attached-asset name=\"" + attachment.name + "\" id=\"" +
             attachment.assetId +
             "\" />\nThat id addresses the asset: object_describe / object_get "
             "{ object: id } read it (a mesh's bounds, a model's resources), "
             "PreviewServer.thumbnail { asset: id } shows it, and a mesh's "
             "project method draws it with exact coordinates.";
      continue;
    }
    out += "\n\n<attached-file name=\"" + attachment.name + "\"" +
           (attachment.truncated ? " truncated=\"true\"" : "") + ">\n" +
           attachment.text + "\n</attached-file>";
  }
  return out;
}
