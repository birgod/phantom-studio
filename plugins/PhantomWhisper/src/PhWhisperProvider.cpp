#include "PhWhisperProvider.hpp"
#include "PhWhisperSettings.hpp"
#include <PhResample.hpp>
#include <PhSettingsServer.hpp>
#include <PhVoiceDetector.hpp>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <thread>
#include <whisper.h>

namespace {
namespace fs = std::filesystem;

std::string configuredModel() {
  if (const auto *settings = PhSettingsServer::section<PhWhisperSettings>();
      settings && !settings->modelPath.empty())
    return settings->modelPath;
  const char *env = std::getenv("PHANTOM_WHISPER_MODEL");
  return env ? env : std::string();
}

// A path, or a file name in the configured model's folder.
std::string resolveModel(const std::string &requested) {
  const std::string configured = configuredModel();
  if (requested.empty())
    return configured;
  std::error_code ec;
  if (fs::is_regular_file(requested, ec))
    return requested;
  if (!configured.empty()) {
    const fs::path beside = fs::path(configured).parent_path() / requested;
    if (fs::is_regular_file(beside, ec))
      return beside.string();
  }
  return requested;
}

bool isSilero(const fs::path &file) {
  const std::string name = file.filename().string();
  return file.extension() == ".bin" && name.find("silero") != std::string::npos;
}

std::string configuredVadModel() {
  if (const auto *settings = PhSettingsServer::section<PhWhisperSettings>();
      settings && !settings->vadModelPath.empty())
    return settings->vadModelPath;
  // Kept beside the Whisper models, as whisper.cpp's download script puts it.
  if (const std::string model = configuredModel(); !model.empty()) {
    std::error_code ec;
    std::vector<fs::path> found;
    for (const auto &entry :
         fs::directory_iterator(fs::path(model).parent_path(), ec))
      if (entry.is_regular_file(ec) && isSilero(entry.path()))
        found.push_back(entry.path());
    if (!found.empty())
      return std::max_element(found.begin(), found.end())->string(); // newest
  }
  const char *env = std::getenv("PHANTOM_WHISPER_VAD_MODEL");
  return env ? env : std::string();
}

int threadCount() {
  if (const auto *settings = PhSettingsServer::section<PhWhisperSettings>();
      settings && settings->threads > 0)
    return settings->threads;
  // Past a handful the encoder stops getting faster.
  return std::clamp(int(std::thread::hardware_concurrency()), 1, 8);
}
} // namespace

struct PhWhisperProvider::Impl {
  std::mutex mutex; // one transcription at a time per context
  std::string loadedPath;
  whisper_context *context = nullptr;

  ~Impl() {
    if (context)
      whisper_free(context);
  }

  bool ensureLoaded(const std::string &path, std::string &error) {
    if (context && path == loadedPath)
      return true;
    if (context) {
      whisper_free(context);
      context = nullptr;
      loadedPath.clear();
    }
    std::error_code ec;
    if (path.empty()) {
      error = "No Whisper model: set one in the settings, or in the "
              "PHANTOM_WHISPER_MODEL environment variable";
      return false;
    }
    if (!fs::is_regular_file(path, ec)) {
      error = "Whisper model not found: " + path;
      return false;
    }
    whisper_context_params params = whisper_context_default_params();
    params.use_gpu = false; // the package is built for the CPU
    context = whisper_init_from_file_with_params(path.c_str(), params);
    if (!context) {
      error = "could not load the Whisper model " + path;
      return false;
    }
    loadedPath = path;
    return true;
  }
};

namespace {
// Silero on a stream: 512 samples at 16 kHz a decision, the network's state
// carried from one call to the next.
class PhSileroVoiceDetector : public PhVoiceDetector {
private:
  whisper_vad_context *_context;

public:
  explicit PhSileroVoiceDetector(whisper_vad_context *context)
      : _context(context) {}
  ~PhSileroVoiceDetector() override { whisper_vad_free(_context); }

  int sampleRate() const override { return WHISPER_SAMPLE_RATE; }
  size_t frameSize() const override { return 512; }

  void process(const float *samples, size_t frames,
               std::vector<float> &probabilities) override {
    probabilities.assign(frames, 0.0f);
    if (frames == 0 ||
        !whisper_vad_detect_speech_no_reset(
            _context, samples, static_cast<int>(frames * frameSize())))
      return;
    const int n = std::min<int>(whisper_vad_n_probs(_context), int(frames));
    std::copy_n(whisper_vad_probs(_context), n, probabilities.begin());
  }

  void reset() override { whisper_vad_reset_state(_context); }
};
} // namespace

PhWhisperProvider::PhWhisperProvider() : _impl(std::make_unique<Impl>()) {}

PhWhisperProvider::~PhWhisperProvider() = default;

std::vector<std::string> PhWhisperProvider::transcriptionModelNames() const {
  const std::string configured = configuredModel();
  if (configured.empty())
    return {};
  std::vector<std::string> models = {configured};
  std::error_code ec;
  const fs::path folder = fs::path(configured).parent_path();
  for (const auto &entry : fs::directory_iterator(folder, ec)) {
    const fs::path file = entry.path();
    // The VAD models sit beside them but do not transcribe.
    if (entry.is_regular_file(ec) && file.extension() == ".bin" &&
        file.filename().string().starts_with("ggml-") && !isSilero(file) &&
        file != fs::path(configured))
      models.push_back(file.string());
  }
  std::sort(models.begin() + 1, models.end());
  return models;
}

bool PhWhisperProvider::supportsVoiceActivity() const {
  std::error_code ec;
  const std::string path = configuredVadModel();
  return !path.empty() && fs::is_regular_file(path, ec);
}

std::unique_ptr<PhVoiceDetector>
PhWhisperProvider::createVoiceDetector() const {
  if (!supportsVoiceActivity())
    return nullptr;
  whisper_vad_context_params params = whisper_vad_default_context_params();
  params.use_gpu = false;
  params.n_threads = 1; // a few frames a step; more threads only wait
  whisper_vad_context *context = whisper_vad_init_from_file_with_params(
      configuredVadModel().c_str(), params);
  if (!context)
    return nullptr;
  return std::make_unique<PhSileroVoiceDetector>(context);
}

PhAiResponse PhWhisperProvider::complete(const PhAiRequest &) {
  PhAiResponse out;
  out.errorMessage = "Whisper transcribes speech; it does not converse";
  return out;
}

PhAiResponse
PhWhisperProvider::transcribe(const PhAiTranscriptionRequest &request) {
  PhAiResponse out;
  if (request.samples.empty() || request.sampleRate <= 0) {
    out.errorMessage = "nothing was recorded";
    return out;
  }
  // The model hears 16 kHz.
  const std::vector<float> audio =
      phResampleMono(request.samples.data(), request.samples.size(),
                     request.sampleRate, WHISPER_SAMPLE_RATE);

  std::lock_guard lock(_impl->mutex);
  if (!_impl->ensureLoaded(resolveModel(request.model), out.errorMessage))
    return out;

  whisper_full_params params =
      whisper_full_default_params(WHISPER_SAMPLING_GREEDY);
  params.n_threads = threadCount();
  params.print_progress = false;
  params.print_realtime = false;
  params.print_special = false;
  params.print_timestamps = false;
  params.no_timestamps = true;
  params.translate = false;
  // A phrase stands alone: the one before it is not this one's context.
  params.no_context = true;
  params.language =
      request.language.empty() ? "auto" : request.language.c_str();
  params.detect_language = false;
  params.initial_prompt =
      request.prompt.empty() ? nullptr : request.prompt.c_str();

  if (whisper_full(_impl->context, params, audio.data(),
                   static_cast<int>(audio.size())) != 0) {
    out.errorMessage = "Whisper could not transcribe the recording";
    return out;
  }
  std::string text;
  const int segments = whisper_full_n_segments(_impl->context);
  for (int i = 0; i < segments; ++i)
    text += whisper_full_get_segment_text(_impl->context, i);
  // Segments start with the space before their first word.
  const auto begin = text.find_first_not_of(" \t\r\n");
  const auto end = text.find_last_not_of(" \t\r\n");
  out.ok = true;
  out.message.role = PhAiRole::Assistant;
  out.message.content = begin == std::string::npos
                            ? std::string()
                            : text.substr(begin, end - begin + 1);
  return out;
}
