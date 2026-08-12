#pragma once

#if defined(_WIN32) || defined(_WIN64)
#if defined(PH_EDITOR_BUILD_DLL)
#define PH_EDITOR_API __declspec(dllexport)
#elif defined(PH_EDITOR_USE_DLL)
#define PH_EDITOR_API __declspec(dllimport)
#else
#define PH_EDITOR_API
#endif
#else
#if defined(PH_EDITOR_BUILD_DLL) || defined(PH_EDITOR_USE_DLL)
#define PH_EDITOR_API __attribute__((visibility("default")))
#else
#define PH_EDITOR_API
#endif
#endif
