// ViceFixes core: what only the core and the plugin entry use.
#pragma once
#include <cstddef>

#include "vise.h"

// True when the host table is new enough to have `fn` and fills it in.
#define VF_HOST_HAS(h, fn)                                                                               \
    ((h) && (h)->size >= offsetof(vise_host_api_v1, fn) + sizeof((h)->fn) && (h)->fn != nullptr)

namespace vf {
void setHost(const vise_host_api_v1* h);
void setPaths(const wchar_t* ini, const wchar_t* logPath, const char* pluginName);
void setLogging(bool on, bool debugLines);
const wchar_t* iniPath();
}  // namespace vf
