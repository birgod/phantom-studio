#include "PhKimodoDownload.hpp"

#include <network/PhHttpClient.hpp>
#include <os/PhFilePath.hpp>
#include "PhKimodoSha256.hpp"

#include <format>
#include <fstream>
#include <system_error>

namespace fs = std::filesystem;

namespace {

// Pinned 2026-11-13 from each repository's MANIFEST.json at these revisions.
constexpr PhKimodoModelFile kSomaRp{
    "LocalAI-io/Kimodo-SOMA-RP-v1.1-GGML",
    "65f8b8ab34ee7524161cc87b20ae4cb4f5d3a12d",
    "models/kimodo-soma-rp-v1.1-f32.gguf", 1133166784,
    "3bf1229f4c1eff1d28f5196a854113da2df9a11a5e21c60694630903bf948ee4"};
constexpr const char *kTextRepository = "LocalAI-io/Llama-3-Kimodo-GGML";
constexpr const char *kTextRevision =
    "f583f3ee2b093f6d9ec524463b4152622abf11a6";
constexpr PhKimodoModelFile kTokenizer{
    kTextRepository, kTextRevision, "tokenizer.gguf", 7295054,
    "81614aca62a98846c02b72cc2e5378e5bdce8b4d507b88f96eb1faa90dae607e"};
constexpr PhKimodoModelFile kTextQ8{
    kTextRepository, kTextRevision, "Llama-3-Kimodo-Q8_0.gguf", 8142058752,
    "b26d0e74b115b33a7f2df5aca04426548365e99217cd590986f8abc4172e4c5c"};
constexpr PhKimodoModelFile kTextQ4KM{
    kTextRepository, kTextRevision, "Llama-3-Kimodo-Q4_K_M.gguf", 5058327904,
    "c06f2cb6a7615e949bcbb5b582ad35a191338b68b5a51abe17d259ebe574c005"};

fs::path hashFile(const fs::path &file) {
  fs::path sidecar = file;
  sidecar += ".sha256";
  return sidecar;
}

} // namespace

PhKimodoModelSet phKimodoModelSet(PhKimodoTextQuantization quantization) {
  return {kSomaRp,
          quantization == PhKimodoTextQuantization::Q4_K_M ? kTextQ4KM
                                                           : kTextQ8,
          kTokenizer};
}

fs::path phKimodoModelPath(const PhKimodoModelFile &file,
                           const fs::path &directory) {
  // One kind of separator, whatever the repository path and the setting
  // were written with: the path ends up in the settings.
  fs::path path = directory / PhFilePath::fromUtf8(file.repository) /
                  PhFilePath::fromUtf8(file.path);
  return path.lexically_normal().make_preferred();
}

bool phKimodoModelPresent(const PhKimodoModelFile &file,
                          const fs::path &directory) {
  const fs::path path = phKimodoModelPath(file, directory);
  std::error_code error;
  if (fs::file_size(path, error) != file.bytes || error)
    return false;
  std::ifstream recorded(hashFile(path));
  std::string hash;
  return recorded >> hash && hash == file.sha256;
}

std::string phKimodoDownload(const PhKimodoModelFile &file,
                             const fs::path &directory,
                             const std::function<bool(uint64_t)> &progress) {
  if (phKimodoModelPresent(file, directory))
    return {};
  const fs::path target = phKimodoModelPath(file, directory);
  fs::path partial = target;
  partial += ".part";
  std::error_code error;
  fs::create_directories(target.parent_path(), error);
  if (error)
    return "Could not make " + PhFilePath::toUtf8(target.parent_path()) + ": " +
           error.message();

  bool stopped = false;
  uint64_t received = 0;
  PhKimodoSha256 hash;
  {
    std::ofstream out(partial, std::ios::binary | std::ios::trunc);
    if (!out)
      return "Could not write " + PhFilePath::toUtf8(partial) + ".";
    PhHttpClient client("https://huggingface.co");
    client.setConnectionTimeout(30);
    client.setReadTimeout(120);
    client.setDefaultHeader("User-Agent", "PhantomStudio-Kimodo");
    const int status =
        client.getStream(std::format("/{}/resolve/{}/{}", file.repository,
                                     file.revision, file.path),
                         [&](const char *data, size_t size) {
                           out.write(data, static_cast<std::streamsize>(size));
                           hash.update(data, size);
                           received += size;
                           if (!out || received > file.bytes)
                             return false;
                           if (progress && !progress(received)) {
                             stopped = true;
                             return false;
                           }
                           return true;
                         });
    out.close();
    if (stopped) {
      fs::remove(partial, error);
      return "Stopped.";
    }
    if (status < 200 || status >= 300) {
      fs::remove(partial, error);
      return status == 0 ? std::format("Could not reach Hugging Face for {}.",
                                       file.path)
                         : std::format("Hugging Face answered {} for {}.",
                                       status, file.path);
    }
    if (!out) {
      fs::remove(partial, error);
      return "Could not write " + PhFilePath::toUtf8(partial) +
             " (is the disk full?).";
    }
  }

  const std::string digest = hash.hex();
  if (received != file.bytes || digest != file.sha256) {
    fs::remove(partial, error);
    return std::format("{} arrived damaged ({} of {} bytes, SHA-256 {}).",
                       file.path, received, file.bytes, digest);
  }
  fs::rename(partial, target, error);
  if (error)
    return "Could not put " + PhFilePath::toUtf8(target) +
           " in place: " + error.message();
  std::ofstream(hashFile(target)) << digest << '\n';
  return {};
}
