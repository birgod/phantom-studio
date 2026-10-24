#include "PhVoicevoxCoreProvider.hpp"
#include "PhVoicevoxCore.hpp"
#include "PhVoicevoxQuery.hpp"
#include "PhVoicevoxSettings.hpp"
#include <PhAiModelResource.hpp>
#include <PhEngine.hpp>
#include <PhLog.hpp>
#include <PhPluginServer.hpp>
#include <PhSettingsServer.hpp>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <mutex>
#include <set>
#include <voicevox_core.h>

namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {
constexpr const char *kDictionary = "open_jtalk_dic_utf_8-1.11";
// How much of a sentence is rendered at once. Each render works over some
// context either side of its slice, so small slices cost more in all: on an
// i7-1260P, 0.3 s slices (the user guide's figure) took 0.46 of real time,
// 1 s slices 0.34. The first is short, so the sound starts soon (about
// 0.3 s); the rest are long enough to stay well ahead of the playback.
constexpr double kFirstSliceSeconds = 0.5;
constexpr double kSliceSeconds = 1.0;

bool exists(const std::string &path) {
  std::error_code ec;
  return !path.empty() && fs::exists(path, ec);
}

PhVoicevoxSettings settings() {
  const auto *section = PhSettingsServer::section<PhVoicevoxSettings>();
  return section ? *section : PhVoicevoxSettings();
}

bool styleOf(const std::string &voice, VoicevoxStyleId &style) {
  const char *end = voice.data() + voice.size();
  return !voice.empty() && std::from_chars(voice.data(), end, style).ptr == end;
}
} // namespace

struct PhVoicevoxCoreProvider::Impl {
  // The voices, from each .vvm's metas: read once per file version.
  struct Model {
    std::string path;
    fs::file_time_type time;
    std::vector<PhAiVoice> voices;
  };
  mutable std::mutex tableMutex;
  mutable std::vector<Model> models;
  mutable std::chrono::steady_clock::time_point scannedAt;
  mutable bool scanned = false;

  // The core, one speaker at a time.
  std::mutex coreMutex;
  std::string dictionaryOverride;
  const VoicevoxOnnxruntime *onnxruntime = nullptr;
  OpenJtalkRc *openJtalk = nullptr;
  std::string openJtalkDirectory;
  VoicevoxSynthesizer *synthesizer = nullptr;
  PhVoicevoxSettings::Acceleration builtAcceleration{};
  int builtThreads = -1;
  std::set<std::string> loaded; // .vvm paths in the synthesizer

  ~Impl() {
    if (synthesizer)
      voicevox_synthesizer_delete(synthesizer);
    if (openJtalk)
      voicevox_open_jtalk_rc_delete(openJtalk);
  }

  // The .vvm files there are now: the project's, then the downloader's.
  static std::vector<std::string> modelFiles() {
    std::vector<std::string> paths;
    for (const auto &id : phAiModelAssets("VoicevoxModelResource"))
      if (std::string path = phAiModelFile(id); exists(path))
        paths.push_back(std::move(path));
    const std::string directory = settings().directory;
    std::vector<std::string> downloaded;
    // The downloader's folder, or its models/vvms itself.
    for (const fs::path dir :
         {fs::path(directory) / "models" / "vvms", fs::path(directory)}) {
      std::error_code ec;
      if (directory.empty() || !fs::is_directory(dir, ec))
        continue;
      for (const auto &entry : fs::directory_iterator(dir, ec))
        if (entry.path().extension() == ".vvm")
          downloaded.push_back(entry.path().string());
      if (!downloaded.empty())
        break;
    }
    std::sort(downloaded.begin(), downloaded.end());
    for (auto &path : downloaded)
      if (std::find(paths.begin(), paths.end(), path) == paths.end())
        paths.push_back(std::move(path));
    return paths;
  }

  // At most once a second: a dropdown asks every time it is published.
  void scan() const {
    const auto now = std::chrono::steady_clock::now();
    if (scanned && now - scannedAt < std::chrono::seconds(1))
      return;
    scanned = true;
    scannedAt = now;
    std::vector<Model> next;
    for (const auto &path : modelFiles()) {
      std::error_code ec;
      const auto time = fs::last_write_time(path, ec);
      auto known = std::find_if(models.begin(), models.end(),
                                [&](const Model &m) { return m.path == path; });
      if (known != models.end() && known->time == time) {
        next.push_back(std::move(*known));
        continue;
      }
      std::string error;
      Model model{path, time, phVoicevoxModelVoices(path, &error)};
      // No talking voices is fine (a singing model); not opening is not.
      if (!error.empty())
        PH_LOG_WARN("VOICEVOX: cannot read {}: {}", path, error);
      next.push_back(std::move(model));
    }
    models = std::move(next);
  }

  std::vector<PhAiVoice> voices() const {
    std::lock_guard lock(tableMutex);
    scan();
    std::vector<PhAiVoice> all;
    std::set<std::string> seen;
    for (const auto &model : models)
      for (const auto &voice : model.voices)
        if (seen.insert(voice.id).second)
          all.push_back(voice);
    return all;
  }

  std::string modelWith(const std::string &voice) const {
    std::lock_guard lock(tableMutex);
    scan();
    for (const auto &model : models)
      for (const auto &known : model.voices)
        if (known.id == voice)
          return model.path;
    return {};
  }

  std::string dictionary() const {
    if (exists(dictionaryOverride))
      return dictionaryOverride;
    if (auto *plugins = PhEngine::getInstance().getSubsystem<PhPluginServer>())
      if (const std::string bundle = plugins->bundleDir("VOICEVOX");
          !bundle.empty()) {
        const std::string bundled =
            (fs::path(bundle) / "resources" / kDictionary).string();
        if (exists(bundled))
          return bundled;
      }
    const std::string directory = settings().directory;
    const std::string downloaded =
        directory.empty()
            ? std::string()
            : (fs::path(directory) / "dict" / kDictionary).string();
    return exists(downloaded) ? downloaded : std::string();
  }

  // The runtime, the dictionary and the synthesizer, built as far as they
  // can be. Under coreMutex.
  bool ensureCore(std::string &error) {
    const PhVoicevoxSettings now = settings();
    if (!onnxruntime) {
      // Loaded once per process: the core keeps the first that loads.
      std::vector<std::string> candidates;
      if (!now.onnxruntime.empty())
        candidates.push_back(now.onnxruntime);
      if (!now.directory.empty()) {
        const fs::path lib = fs::path(now.directory) / "onnxruntime" / "lib";
        candidates.push_back(
            (lib /
             voicevox_get_onnxruntime_lib_recommended_versioned_filename())
                .string());
        // The downloader fetches the runtime it pairs with the models, which
        // need not be the version this core recommends: any of that name.
        // Whether it is new enough the core says when it loads it.
        const std::string stem =
            fs::path(
                voicevox_get_onnxruntime_lib_recommended_unversioned_filename())
                .stem()
                .string();
        std::error_code ec;
        std::vector<std::string> found;
        for (const auto &entry : fs::directory_iterator(lib, ec))
          if (entry.path().filename().string().starts_with(stem))
            found.push_back(entry.path().string());
        std::sort(found.rbegin(), found.rend()); // the newest name first
        candidates.insert(candidates.end(), found.begin(), found.end());
      }
      VoicevoxLoadOnnxruntimeOptions options =
          voicevox_make_default_load_onnxruntime_options();
      for (const auto &candidate : candidates)
        if (exists(candidate)) {
          options.filename = candidate.c_str();
          if (voicevox_onnxruntime_load_once(options, &onnxruntime) ==
              VOICEVOX_RESULT_OK)
            break;
        }
      // Wherever the system finds it (the library path).
      if (!onnxruntime) {
        options = voicevox_make_default_load_onnxruntime_options();
        if (voicevox_onnxruntime_load_once(options, &onnxruntime) !=
            VOICEVOX_RESULT_OK)
          onnxruntime = nullptr;
      }
      if (!onnxruntime) {
        error = "VOICEVOX ONNX Runtime not found: run VOICEVOX's downloader "
                "and set its folder in the VOICEVOX settings";
        return false;
      }
    }

    const std::string dictionaryDirectory = dictionary();
    if (dictionaryDirectory.empty()) {
      error = "the Open JTalk dictionary is missing from the VOICEVOX plugin";
      return false;
    }
    if (!openJtalk || openJtalkDirectory != dictionaryDirectory) {
      OpenJtalkRc *next = nullptr;
      const VoicevoxResultCode result =
          voicevox_open_jtalk_rc_new(dictionaryDirectory.c_str(), &next);
      if (result != VOICEVOX_RESULT_OK) {
        error = "the Open JTalk dictionary cannot be read: " +
                phVoicevoxMessage(result);
        return false;
      }
      if (synthesizer) {
        voicevox_synthesizer_delete(synthesizer);
        synthesizer = nullptr;
      }
      if (openJtalk)
        voicevox_open_jtalk_rc_delete(openJtalk);
      openJtalk = next;
      openJtalkDirectory = dictionaryDirectory;
    }

    if (synthesizer && builtAcceleration == now.acceleration &&
        builtThreads == now.cpuThreads)
      return true;
    if (synthesizer)
      voicevox_synthesizer_delete(synthesizer);
    synthesizer = nullptr;
    loaded.clear();
    VoicevoxInitializeOptions options =
        voicevox_make_default_initialize_options();
    options.acceleration_mode =
        now.acceleration == PhVoicevoxSettings::Acceleration::Cpu
            ? VOICEVOX_ACCELERATION_MODE_CPU
        : now.acceleration == PhVoicevoxSettings::Acceleration::Gpu
            ? VOICEVOX_ACCELERATION_MODE_GPU
            : VOICEVOX_ACCELERATION_MODE_AUTO;
    options.cpu_num_threads =
        static_cast<uint16_t>(std::clamp(now.cpuThreads, 0, 1024));
    const VoicevoxResultCode result =
        voicevox_synthesizer_new(onnxruntime, openJtalk, options, &synthesizer);
    if (result != VOICEVOX_RESULT_OK) {
      synthesizer = nullptr;
      error = "VOICEVOX could not start: " + phVoicevoxMessage(result);
      return false;
    }
    builtAcceleration = now.acceleration;
    builtThreads = now.cpuThreads;
    PH_LOG_INFO("VOICEVOX {} runs on the {}", voicevox_get_version(),
                voicevox_synthesizer_is_gpu_mode(synthesizer) ? "GPU" : "CPU");
    return true;
  }

  // The model that has `voice`, in the synthesizer. Under coreMutex.
  bool ensureVoice(const std::string &voice, std::string &error) {
    const std::string path = modelWith(voice);
    if (path.empty()) {
      error = "no VOICEVOX model here has voice " + voice;
      return false;
    }
    if (loaded.contains(path))
      return true;
    VoicevoxVoiceModelFile *model = nullptr;
    VoicevoxResultCode result =
        voicevox_voice_model_file_open(path.c_str(), &model);
    if (result == VOICEVOX_RESULT_OK) {
      VoicevoxLoadVoiceModelOptions options =
          voicevox_make_default_load_voice_model_options();
      options.on_existing = VOICEVOX_ON_EXISTING_VOICE_MODEL_ID_SKIP;
      result =
          voicevox_synthesizer_load_voice_model(synthesizer, model, options);
      voicevox_voice_model_file_delete(model);
    }
    if (result != VOICEVOX_RESULT_OK) {
      error = "VOICEVOX could not load " + fs::path(path).filename().string() +
              ": " + phVoicevoxMessage(result);
      return false;
    }
    loaded.insert(path);
    return true;
  }
};

PhVoicevoxCoreProvider::PhVoicevoxCoreProvider()
    : _impl(std::make_unique<Impl>()) {}

PhVoicevoxCoreProvider::~PhVoicevoxCoreProvider() = default;

void PhVoicevoxCoreProvider::setDictionaryDirectory(
    const std::string &directory) {
  std::lock_guard lock(_impl->coreMutex);
  _impl->dictionaryOverride = directory;
}

PhAiResponse PhVoicevoxCoreProvider::complete(const PhAiRequest &) {
  PhAiResponse response;
  response.errorMessage = displayName() + " speaks; it does not converse";
  return response;
}

std::vector<PhAiVoice>
PhVoicevoxCoreProvider::speechVoices(const std::string &) const {
  return _impl->voices();
}

PhAiSpeechControls PhVoicevoxCoreProvider::speechControls() const {
  PhAiSpeechControls controls;
  controls.speed = true;
  controls.pitch = true;
  controls.intonation = true;
  return controls;
}

void PhVoicevoxCoreProvider::prepareSpeech(const std::string &model,
                                           const std::string &voice) {
  std::string id = voice;
  if (id.empty()) {
    const auto voices = speechVoices(model);
    if (voices.empty())
      return;
    id = voices.front().id;
  }
  std::lock_guard lock(_impl->coreMutex);
  std::string error;
  if (!_impl->ensureCore(error) || !_impl->ensureVoice(id, error))
    PH_LOG_WARN("VOICEVOX: {}", error);
}

PhAiResponse
PhVoicevoxCoreProvider::synthesize(const PhAiSpeechRequest &request,
                                   const SpeechCallback &onAudio) {
  PhAiResponse response;
  std::string voice = request.voice;
  if (voice.empty()) {
    const auto voices = speechVoices(request.model);
    if (voices.empty()) {
      response.errorMessage =
          "no VOICEVOX voices: import a .vvm, or set the downloader's folder "
          "in the VOICEVOX settings";
      return response;
    }
    voice = voices.front().id;
  }
  VoicevoxStyleId style = 0;
  if (!styleOf(voice, style)) {
    response.errorMessage = "not a VOICEVOX voice: " + voice;
    return response;
  }

  std::lock_guard lock(_impl->coreMutex);
  std::string error;
  if (!_impl->ensureCore(error) || !_impl->ensureVoice(voice, error)) {
    response.errorMessage = error;
    return response;
  }
  VoicevoxSynthesizer *synthesizer = _impl->synthesizer;

  char *queryJson = nullptr;
  VoicevoxResultCode result = voicevox_synthesizer_create_audio_query(
      synthesizer, request.text.c_str(), style, &queryJson);
  if (result != VOICEVOX_RESULT_OK) {
    response.errorMessage = phVoicevoxMessage(result);
    return response;
  }
  Json query = Json::parse(queryJson, nullptr, false);
  voicevox_string_free(queryJson);
  if (!query.is_object()) {
    response.errorMessage = "VOICEVOX made an audio query that is not JSON";
    return response;
  }
  phVoicevoxApply(query, request);
  const int sampleRate = query.value("outputSamplingRate", 24000);
  const int channels = query.value("outputStereo", false) ? 2 : 1;

  VoicevoxSynthesisOptions options = voicevox_make_default_synthesis_options();
  VoicevoxAudioFeature *feature = nullptr;
  result = voicevox_synthesizer_create_audio_feature(
      synthesizer, query.dump().c_str(), style, options, &feature);
  if (result != VOICEVOX_RESULT_OK) {
    response.errorMessage = phVoicevoxMessage(result);
    return response;
  }

  // A fraction of a second at a time: heard before the rest is made, and a
  // stop is heeded between pieces.
  const uintptr_t frames = voicevox_audio_feature_len(feature);
  const auto framesOf = [](double seconds) {
    return static_cast<uintptr_t>(std::ceil(seconds * VOICEVOX_FRAME_RATE));
  };
  std::vector<float> mono;
  response.ok = true;
  for (uintptr_t start = 0, end = 0; start < frames; start = end) {
    end = std::min(
        start + framesOf(start == 0 ? kFirstSliceSeconds : kSliceSeconds),
        frames);
    VoicevoxAudioFeatureSlice slice{};
    result = voicevox_audio_feature_slice(feature, start, end, false, false,
                                          false, &slice);
    uintptr_t bytes = 0;
    uint8_t *pcm = nullptr;
    if (result == VOICEVOX_RESULT_OK)
      result = voicevox_synthesizer_render(synthesizer, slice, &bytes, &pcm);
    if (result != VOICEVOX_RESULT_OK) {
      response.ok = false;
      response.errorMessage = phVoicevoxMessage(result);
      break;
    }
    // 16-bit little-endian PCM, mixed to mono as speech is handed on.
    const size_t count = bytes / 2 / channels;
    mono.assign(count, 0.0f);
    for (size_t f = 0; f < count; ++f)
      for (int c = 0; c < channels; ++c) {
        const size_t at = (f * channels + c) * 2;
        const auto sample = static_cast<int16_t>(uint16_t(pcm[at]) |
                                                 (uint16_t(pcm[at + 1]) << 8));
        mono[f] += sample / 32768.0f / channels;
      }
    if (bytes > 0)
      voicevox_bytes_free(pcm);
    if (onAudio && !mono.empty() && !onAudio(mono, sampleRate))
      break;
  }
  voicevox_audio_feature_delete(feature);
  return response;
}
