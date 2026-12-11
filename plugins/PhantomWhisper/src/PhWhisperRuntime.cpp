#include "PhWhisperRuntime.hpp"

#include <PhEngine.hpp>
#include <ai/PhAiChoices.hpp>
#include <asset/PhAssetServer.hpp>
#include <audio/PhResample.hpp>
#include <audio/PhVoiceDetector.hpp>
#include <os/PhEnvironment.hpp>
#include <os/PhThread.hpp>
#include <resource/ai/PhAiModelResource.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhWhisperModelResource.hpp"
#include "PhWhisperSettings.hpp"

#include <algorithm>
#include <filesystem>
#include <mutex>

#include <whisper.h>

namespace {
namespace fs = std::filesystem;

// The project's model assets of one kind: Whisper models, or Silero ones.
std::vector<std::string> modelAssets(bool voiceDetector) {
  std::vector<std::string> ids;
  for (const auto &id : phAiModelAssets("WhisperModelResource"))
    if (phWhisperFileKind(phAiModelFile(id)) ==
        (voiceDetector ? PhWhisperFileKind::VoiceDetector
                       : PhWhisperFileKind::Whisper))
      ids.push_back(id);
  return ids;
}

// What Default is: this machine's setting, then the environment, then the
// project's own (its first model of the kind).
std::string fallbackModel(bool voiceDetector) {
  if (const auto *settings = PhSettingsServer::section<PhWhisperSettings>()) {
    const std::string &path =
        voiceDetector ? settings->vadModelPath : settings->modelPath;
    if (!path.empty())
      return path;
  }
  if (auto env = PhEnvironment::get(voiceDetector ? "PHANTOM_WHISPER_VAD_MODEL"
                                                  : "PHANTOM_WHISPER_MODEL"))
    return std::move(*env);
  const auto assets = modelAssets(voiceDetector);
  return assets.empty() ? std::string() : assets.front();
}

// Default first, then the project's.
std::vector<std::string> models(bool voiceDetector) {
  std::vector<std::string> out;
  if (std::string fallback = fallbackModel(voiceDetector); !fallback.empty())
    out.push_back(std::move(fallback));
  for (auto &id : modelAssets(voiceDetector))
    if (std::find(out.begin(), out.end(), id) == out.end())
      out.push_back(std::move(id));
  return out;
}

// The file a request names: a model asset, a path, or (empty) the default.
std::string modelFile(const std::string &requested, bool voiceDetector) {
  return phAiModelFile(requested.empty() ? fallbackModel(voiceDetector)
                                         : requested);
}

int threadCount() {
  if (const auto *settings = PhSettingsServer::section<PhWhisperSettings>();
      settings && settings->threads > 0)
    return settings->threads;
  // Not the whole machine: the scenes keep stepping meanwhile.
  return static_cast<int>(PhThread::backgroundComputeThreads());
}
} // namespace

struct PhWhisperRuntime::Impl {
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
    if (path.empty()) {
      error = "No Whisper model: import a ggml model file into the project, "
              "or set one in Settings > AI > Whisper";
      return false;
    }
    // whisper.cpp only says "bad magic", and only to the log.
    error = phWhisperFileProblem(path, PhWhisperFileKind::Whisper);
    if (!error.empty())
      return false;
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

PhWhisperRuntime::PhWhisperRuntime() : _impl(std::make_unique<Impl>()) {}

PhWhisperRuntime::~PhWhisperRuntime() = default;

namespace {
std::mutex sharedMutex;
std::shared_ptr<PhWhisperRuntime> sharedRuntime;
} // namespace

std::shared_ptr<PhWhisperRuntime> PhWhisperRuntime::shared() {
  std::lock_guard lock(sharedMutex);
  if (!sharedRuntime)
    sharedRuntime = std::make_shared<PhWhisperRuntime>();
  return sharedRuntime;
}

void PhWhisperRuntime::release() {
  std::lock_guard lock(sharedMutex);
  sharedRuntime.reset();
}

std::vector<std::string> PhWhisperRuntime::transcriptionModels() const {
  return models(false);
}

std::vector<std::string> PhWhisperRuntime::voiceDetectorModels() const {
  return models(true);
}

std::unique_ptr<PhVoiceDetector>
PhWhisperRuntime::createVoiceDetector(const std::string &model,
                                      std::string &error) const {
  const std::string path = modelFile(model, true);
  if (path.empty()) {
    error = "No Silero model: import ggml-silero-v5.1.2.bin into the project, "
            "or set one in Settings > AI > Whisper";
    return nullptr;
  }
  error = phWhisperFileProblem(path, PhWhisperFileKind::VoiceDetector);
  if (!error.empty())
    return nullptr;
  whisper_vad_context_params params = whisper_vad_default_context_params();
  params.use_gpu = false;
  params.n_threads = 1; // a few frames a step; more threads only wait
  whisper_vad_context *context =
      whisper_vad_init_from_file_with_params(path.c_str(), params);
  if (!context) {
    error = "could not load the Silero model " + path;
    return nullptr;
  }
  return std::make_unique<PhSileroVoiceDetector>(context);
}

PhAiResponse
PhWhisperRuntime::transcribe(std::span<const float> samples, int sampleRate,
                             const PhWhisperTranscription &request) {
  PhAiResponse out;
  if (samples.empty() || sampleRate <= 0) {
    out.errorMessage = "nothing was recorded";
    return out;
  }
  // The model hears 16 kHz.
  const std::vector<float> audio = phResampleMono(
      samples.data(), samples.size(), sampleRate, WHISPER_SAMPLE_RATE);

  std::lock_guard lock(_impl->mutex);
  if (!_impl->ensureLoaded(modelFile(request.model, false), out.errorMessage))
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
  if (request.fitContext) {
    // The encoder sees 50 frames a second; a second more keeps the end of a
    // word that runs to the end of the recording. Below about 5 s (256
    // frames) the decoder repeats itself (a robot's 2 s commands came out
    // twice).
    const double seconds =
        static_cast<double>(audio.size()) / WHISPER_SAMPLE_RATE;
    params.audio_ctx =
        std::clamp(static_cast<int>((seconds + 1.0) * 50.0), 256, 1500);
    // A repeating decode is not tried again hotter (each try a whole decode,
    // up to five): it is cut at what so short a recording can hold.
    params.temperature_inc = 0.0f;
    params.max_tokens = 16 + static_cast<int>(16.0 * seconds);
  }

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

std::string phWhisperModelChoices(const std::vector<std::string> &models) {
  std::string choices = "\tDefault";
  if (!models.empty())
    choices += " (" + phAiModelLabel(models.front()) + ")";
  auto *assets = PhEngine::getInstance().findSubsystem<PhAssetServer>();
  for (const auto &model : models)
    if (assets && assets->getById(model))
      choices += "\n" + model + "\t" + phAiModelLabel(model);
  return choices;
}
