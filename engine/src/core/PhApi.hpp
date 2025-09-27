#pragma once

// Platform detection
#if defined(_WIN32) || defined(_WIN64)
#define PH_PLATFORM_WINDOWS
#elif defined(__linux__)
#define PH_PLATFORM_LINUX
#elif defined(__APPLE__)
#define PH_PLATFORM_MACOS
#endif

// DLL export/import macros
#ifdef PH_PLATFORM_WINDOWS
#ifdef defined(PH_ENGINE_BUILD_DLL)
#define PH_API __declspec(dllexport)
#elif defined(PH_ENGINE_USE_DLL)
#define PH_API __declspec(dllimport)
#else
#define PH_API
#endif
#else
#if defined(PH_ENGINE_BUILD_DLL) || defined(PH_ENGINE_USE_DLL)
#define PH_API __attribute__((visibility("default")))
#else
#define PH_API
#endif
#endif

// C interface export
#ifdef __cplusplus
#define PH_CAPI extern "C" PH_API
#else
#define PH_CAPI PH_API
#endif

// Plugin export
#ifdef PH_PLATFORM_WINDOWS
#define PH_PLUGIN_EXPORT extern "C" __declspec(dllexport)
#else
#define PH_PLUGIN_EXPORT extern "C" __attribute__((visibility("default")))
#endif

// Namespace
#define PH_BEGIN_NAMESPACE namespace Phantom {
#define PH_END_NAMESPACE }
