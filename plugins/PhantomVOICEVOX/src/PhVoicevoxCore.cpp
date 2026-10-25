#include "PhVoicevoxCore.hpp"
#include "PhVoicevoxQuery.hpp"
#include <PhLog.hpp>
#include <filesystem>
#include <voicevox_core.h>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#endif

std::vector<PhAiVoice> phVoicevoxModelVoices(const std::string &path,
                                             std::string *error) {
  VoicevoxVoiceModelFile *model = nullptr;
  const VoicevoxResultCode result =
      voicevox_voice_model_file_open(path.c_str(), &model);
  if (result != VOICEVOX_RESULT_OK || !model) {
    if (error)
      *error = phVoicevoxMessage(result);
    return {};
  }
  char *metas = voicevox_voice_model_file_create_metas_json(model);
  auto voices = phVoicevoxVoices(
      nlohmann::json::parse(metas ? metas : "", nullptr, false));
  voicevox_string_free(metas);
  voicevox_voice_model_file_delete(model);
  return voices;
}

std::string phVoicevoxMessage(int32_t resultCode) {
  const char *message = voicevox_error_result_to_message(
      static_cast<VoicevoxResultCode>(resultCode));
  return message ? message : "VOICEVOX error " + std::to_string(resultCode);
}

std::string phVoicevoxModuleDir() {
  static const std::string folder = [] {
    const void *inside = reinterpret_cast<const void *>(&phVoicevoxModuleDir);
    std::filesystem::path module;
#if defined(_WIN32)
    HMODULE handle = nullptr;
    wchar_t name[MAX_PATH];
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(inside), &handle) &&
        GetModuleFileNameW(handle, name, MAX_PATH) > 0)
      module = name;
#else
    Dl_info info{};
    if (dladdr(inside, &info) && info.dli_fname)
      module = info.dli_fname;
#endif
    const auto bundle = module.parent_path().parent_path().parent_path();
    std::error_code ec;
    return !module.empty() &&
                   std::filesystem::exists(bundle / "plugin.toml", ec)
               ? module.parent_path().string()
               : std::string();
  }();
  return folder;
}

void phVoicevoxPinLibrary() {
  static const bool pinned = [] {
    // Any of the library's own functions says which file it came from.
    const void *inside = reinterpret_cast<const void *>(&voicevox_get_version);
#if defined(_WIN32)
    HMODULE module = nullptr;
    return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                  GET_MODULE_HANDLE_EX_FLAG_PIN,
                              reinterpret_cast<LPCWSTR>(inside), &module) != 0;
#else
    Dl_info info{};
    if (!dladdr(inside, &info) || !info.dli_fname)
      return false;
    // Already loaded: this only takes a reference that is never let go.
    return dlopen(info.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE) !=
           nullptr;
#endif
  }();
  if (!pinned)
    PH_LOG_WARN("VOICEVOX: could not keep the core loaded; unloading the "
                "plugin and loading it again may crash");
}
