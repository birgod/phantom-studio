#include "PhVoicevoxCoreRuntime.hpp"

#include <core/PhLog.hpp>
#include <os/PhThread.hpp>
#include <resource/ai/PhAiModelResource.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhVoicevoxCore.hpp"
#include "PhVoicevoxQuery.hpp"
#include "PhVoicevoxSettings.hpp"
#include "PhVoicevoxStream.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <map>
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
// 0.3 s) on an idle machine; on a busy one rendering only just keeps up, and
// PhVoicevoxStream holds the sound back until it will not run dry.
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

struct PhVoicevoxCoreRuntime::Impl {
  // The voices of each .vvm asked about, from its metas: read once per file
  // version.
  struct Model {
    fs::file_time_type time;
    std::vector<PhAiVoice> voices;
  };
  mutable std::mutex tableMutex;
  mutable std::map<std::string, Model> models;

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

  // The file a request names: a model asset (a path stands as it is), or
  // for none the project's first.
  static std::string modelFile(const std::string &model) {
    if (!model.empty())
      return phAiModelFile(model);
    const auto assets = phAiModelAssets("VoicevoxModelResource");
    return assets.empty() ? std::string() : phAiModelFile(assets.front());
  }

  std::vector<PhAiVoice> voicesOf(const std::string &path) const {
    if (!exists(path))
      return {};
    std::error_code ec;
    const auto time = fs::last_write_time(path, ec);
    std::lock_guard lock(tableMutex);
    if (auto known = models.find(path);
        known != models.end() && known->second.time == time)
      return known->second.voices;
    std::string error;
    Model model{time, phVoicevoxModelVoices(path, &error)};
    // No talking voices is fine (a singing model); not opening is not.
    if (!error.empty())
      PH_LOG_WARN("VOICEVOX: cannot read {}: {}", path, error);
    return models.insert_or_assign(path, std::move(model)).first->second.voices;
  }

  std::string dictionary() const {
    if (exists(dictionaryOverride))
      return dictionaryOverride;
    // <bundle>/resources, two above the module.
    const std::string module = phVoicevoxModuleDir();
    const std::string bundled =
        module.empty() ? std::string()
                       : (fs::path(module).parent_path().parent_path() /
                          "resources" / kDictionary)
                             .string();
    return exists(bundled) ? bundled : std::string();
  }

  // The runtime, the dictionary and the synthesizer, built as far as they
  // can be. Under coreMutex.
  bool ensureCore(std::string &error) {
    const PhVoicevoxSettings now = settings();
    if (!onnxruntime) {
      // Loaded once per process: the core keeps the first that loads.
      // The setting's (the library, or a folder with it: the downloader's
      // voicevox_core/, whose CUDA or DirectML build runs on the GPU), then
      // the CPU build the bundle ships beside the module.
      std::vector<std::string> candidates;
      std::error_code ec;
      const auto lookIn = [&](const fs::path &folder) {
        for (const fs::path lib : {folder / "onnxruntime" / "lib", folder}) {
          candidates.push_back(
              (lib /
               voicevox_get_onnxruntime_lib_recommended_versioned_filename())
                  .string());
          // The downloader fetches the runtime it pairs with the models,
          // which need not be the version this core recommends: any of that
          // name. Whether it is new enough the core says when it loads it.
          const std::string stem =
              fs::path(
                  voicevox_get_onnxruntime_lib_recommended_unversioned_filename())
                  .stem()
                  .string();
          std::vector<std::string> found;
          for (const auto &entry : fs::directory_iterator(lib, ec))
            if (entry.path().filename().string().starts_with(stem))
              found.push_back(entry.path().string());
          std::sort(found.rbegin(), found.rend()); // the newest name first
          candidates.insert(candidates.end(), found.begin(), found.end());
        }
      };
      if (fs::is_directory(now.onnxruntime, ec))
        lookIn(now.onnxruntime);
      else
        candidates.push_back(now.onnxruntime);
      if (const std::string module = phVoicevoxModuleDir(); !module.empty())
        lookIn(module);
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
        error = "VOICEVOX ONNX Runtime not found: the plugin's bundle has "
                "none, and none is set in the VOICEVOX settings";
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
    // Its own choice is the whole machine, which the scenes are using too.
    options.cpu_num_threads = static_cast<uint16_t>(
        now.cpuThreads > 0 ? std::min(now.cpuThreads, 1024)
                           : int(PhThread::backgroundComputeThreads()));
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

  // `model`'s file in the synthesizer, if it has `voice`. Under coreMutex.
  bool ensureVoice(const std::string &model, const std::string &voice,
                   std::string &error) {
    const std::string path = modelFile(model);
    if (!exists(path)) {
      error = path.empty() ? "no VOICEVOX model: import a .vvm"
                           : "the VOICEVOX model is missing: " + path;
      return false;
    }
    const auto voices = voicesOf(path);
    if (std::none_of(voices.begin(), voices.end(),
                     [&](const PhAiVoice &v) { return v.id == voice; })) {
      error = fs::path(path).filename().string() + " has no voice " + voice;
      return false;
    }
    if (loaded.contains(path))
      return true;
    VoicevoxVoiceModelFile *file = nullptr;
    VoicevoxResultCode result =
        voicevox_voice_model_file_open(path.c_str(), &file);
    if (result == VOICEVOX_RESULT_OK) {
      VoicevoxLoadVoiceModelOptions options =
          voicevox_make_default_load_voice_model_options();
      options.on_existing = VOICEVOX_ON_EXISTING_VOICE_MODEL_ID_SKIP;
      result =
          voicevox_synthesizer_load_voice_model(synthesizer, file, options);
      voicevox_voice_model_file_delete(file);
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

namespace {
std::mutex sharedMutex;
std::shared_ptr<PhVoicevoxCoreRuntime> sharedRuntime;
} // namespace

PhVoicevoxCoreRuntime::PhVoicevoxCoreRuntime()
    : _impl(std::make_unique<Impl>()) {}

std::shared_ptr<PhVoicevoxCoreRuntime> PhVoicevoxCoreRuntime::shared() {
  std::lock_guard lock(sharedMutex);
  if (!sharedRuntime)
    sharedRuntime = std::make_shared<PhVoicevoxCoreRuntime>();
  return sharedRuntime;
}

void PhVoicevoxCoreRuntime::release() {
  std::lock_guard lock(sharedMutex);
  sharedRuntime.reset();
}

PhVoicevoxCoreRuntime::~PhVoicevoxCoreRuntime() = default;

void PhVoicevoxCoreRuntime::setDictionaryDirectory(
    const std::string &directory) {
  std::lock_guard lock(_impl->coreMutex);
  _impl->dictionaryOverride = directory;
}

std::vector<PhAiVoice>
PhVoicevoxCoreRuntime::voices(const std::string &model) const {
  return _impl->voicesOf(Impl::modelFile(model));
}

void PhVoicevoxCoreRuntime::prepare(const std::string &model,
                                    const std::string &voice) {
  std::string id = voice;
  if (id.empty()) {
    const auto voices = this->voices(model);
    if (voices.empty())
      return;
    id = voices.front().id;
  }
  std::lock_guard lock(_impl->coreMutex);
  std::string error;
  if (!_impl->ensureCore(error) || !_impl->ensureVoice(model, id, error))
    PH_LOG_WARN("VOICEVOX: {}", error);
}

PhAiResponse PhVoicevoxCoreRuntime::synthesize(
    const PhVoicevoxSpeech &request,
    const PhSpeechSynthesizer::AudioCallback &onAudio) {
  PhAiResponse response;
  std::string voice = request.voice;
  if (voice.empty()) {
    const auto voices = this->voices(request.model);
    if (voices.empty()) {
      response.errorMessage = "no VOICEVOX voices: import a .vvm and choose "
                              "it as the model";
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
  if (!_impl->ensureCore(error) ||
      !_impl->ensureVoice(request.model, voice, error)) {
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

  // A fraction of a second at a time: heard before the rest is made (as soon
  // as it will not run dry), and a stop is heeded between pieces.
  const uintptr_t frames = voicevox_audio_feature_len(feature);
  PhVoicevoxStream stream(double(frames) / VOICEVOX_FRAME_RATE,
                          kFirstSliceSeconds, kSliceSeconds);
  std::vector<float> held;
  response.ok = true;
  for (uintptr_t start = 0; start < frames;) {
    const uintptr_t end = std::min(static_cast<uintptr_t>(std::ceil(
                                       stream.nextEnd() * VOICEVOX_FRAME_RATE)),
                                   frames);
    const auto began = std::chrono::steady_clock::now();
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
    const size_t at0 = held.size();
    held.resize(at0 + count, 0.0f);
    for (size_t f = 0; f < count; ++f)
      for (int c = 0; c < channels; ++c) {
        const size_t at = (f * channels + c) * 2;
        const auto sample = static_cast<int16_t>(uint16_t(pcm[at]) |
                                                 (uint16_t(pcm[at + 1]) << 8));
        held[at0 + f] += sample / 32768.0f / channels;
      }
    if (bytes > 0)
      voicevox_bytes_free(pcm);
    start = end;
    const bool flowing = stream.rendered(
        std::chrono::duration<double>(std::chrono::steady_clock::now() - began)
            .count());
    if (!onAudio)
      continue;
    // Held back, it still asks whether to go on.
    if (!onAudio(flowing ? std::span<const float>(held)
                         : std::span<const float>(),
                 sampleRate))
      break;
    if (flowing)
      held.clear();
  }
  voicevox_audio_feature_delete(feature);
  return response;
}
