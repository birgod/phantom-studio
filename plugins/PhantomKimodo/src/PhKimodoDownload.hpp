#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

// Kimodo's weights as kimodo.cpp publishes them on Hugging Face (LocalAI-io),
// pinned: each file by repository, revision, size and SHA-256, so what is
// downloaded is exactly what was tried here. Only checkpoints that may be used
// commercially: SOMA (NVIDIA Open Model License) and the text encoder (Meta
// Llama 3 material, under its licence).
struct PhKimodoModelFile {
  const char *repository; // "LocalAI-io/Kimodo-SOMA-RP-v1.1-GGML"
  const char *revision;   // commit
  const char *path;       // in the repository
  uint64_t bytes;
  const char *sha256;
};

// The text encoder's quantization: Q8_0 is Kimodo's own choice (8.1 GB);
// Q4_K_M is smaller (5.1 GB) for a machine short of memory.
enum class PhKimodoTextQuantization { Q8_0, Q4_K_M };

struct PhKimodoModelSet {
  PhKimodoModelFile motion;
  PhKimodoModelFile text;
  PhKimodoModelFile tokenizer; // beside the text encoder
};

PhKimodoModelSet phKimodoModelSet(PhKimodoTextQuantization quantization);

// Where a file goes under `directory`: its repository path, by repository
// (directory/LocalAI-io/Kimodo-SOMA-RP-v1.1-GGML/models/...gguf).
std::filesystem::path phKimodoModelPath(const PhKimodoModelFile &file,
                                        const std::filesystem::path &directory);

// Whether the file is there, whole and as published: its size, and the hash a
// finished download recorded beside it.
bool phKimodoModelPresent(const PhKimodoModelFile &file,
                          const std::filesystem::path &directory);

// Downloads `file` into `directory` unless it is present already, checking
// size and SHA-256 as it arrives; nothing is left in place unless both match.
// `progress` is told the bytes so far and returns false to stop. Empty on
// success, else why not. Blocking: call it off the editor's thread.
std::string phKimodoDownload(const PhKimodoModelFile &file,
                             const std::filesystem::path &directory,
                             const std::function<bool(uint64_t)> &progress);
