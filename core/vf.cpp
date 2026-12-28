// ViceFixes core: host, log, settings, game image, memory, natives and hooks.
#include "vf.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "vf_internal.h"
#include "vise_gameui.h"

namespace vf {
namespace {

const vise_host_api_v1* g_host = nullptr;
bool g_log = true;
bool g_debug = false;
wchar_t g_iniPath[MAX_PATH * 2] = {};
wchar_t g_logPath[MAX_PATH * 2] = {};
const char* g_pluginName = "ViceFixes";

bool copyBytes(const void* from, void* to, size_t n) {
    __try {
        memcpy(to, from, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// ---- log -----------------------------------------------------------------------------------------------------------
SRWLOCK g_logLock = SRWLOCK_INIT;

// Lines go into a 64 KB buffer; a thread of ours writes it to disk every half second, so the game's thread never
// waits on the disk. A crash can lose the last half second.
DWORD WINAPI flushLog(void*);

FILE* logFile() {
    static FILE* f = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        if (g_logPath[0]) f = _wfopen(g_logPath, L"w");
        if (f) {
            setvbuf(f, nullptr, _IOFBF, 64 * 1024);
            HMODULE self = nullptr;  // the thread runs this module's code: keep it loaded
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                               reinterpret_cast<LPCWSTR>(&flushLog), &self);
            if (HANDLE t = CreateThread(nullptr, 0, &flushLog, nullptr, 0, nullptr)) CloseHandle(t);
        }
    }
    return f;
}

DWORD WINAPI flushLog(void*) {
    for (;;) {
        Sleep(500);
        AcquireSRWLockExclusive(&g_logLock);
        if (FILE* f = logFile()) fflush(f);
        ReleaseSRWLockExclusive(&g_logLock);
    }
}

// mirror: also to the VISE log (normal lines only: debug lines would flood it)
void vlog(const char* tag, const char* fmt, va_list ap, bool mirror) {
    char buf[900];
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    if (n < 0) return;
    char line[1000];
    const int m = snprintf(line, sizeof(line), "[%s] %s", tag ? tag : g_pluginName, buf);
    if (m < 0) return;
    const size_t len = size_t(m) < sizeof(line) ? size_t(m) : sizeof(line) - 1;
    if (mirror && g_host && g_host->log) g_host->log(g_host->ctx, VISE_LOG_INFO, vise_str_view_t{line, len});
    AcquireSRWLockExclusive(&g_logLock);
    if (FILE* f = logFile()) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        fprintf(f, "%02d:%02d:%02d.%03d %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, line);
    }
    ReleaseSRWLockExclusive(&g_logLock);
}

// ---- the game image ------------------------------------------------------------------------------------------------
constexpr uint32_t kStamp = 0x6AF783D4u;      // PE timestamp of Xbox Series 1.0.2.1 (1794606036)
constexpr uint32_t kImageSize = 0x0B06D000u;  // its SizeOfImage
// Tequila's native version maps the same program a little larger (0x0B073000 in 0.7.1: room it adds at the end) and keeps
// the timestamp. Any size from the normal one up to 16 MB more is taken; the bytes are still checked at every hook.
constexpr uint32_t kImageSizeMax = kImageSize + 0x01000000u;
bool sizeOk(uint32_t size) { return size >= kImageSize && size <= kImageSizeMax; }
uint64_t g_base = 0;
uint32_t g_size = 0;
int g_image = 0;  // 0 not checked, 1 ok, -1 not this build

uint64_t findGame() {
    if (VF_HOST_HAS(g_host, target_image)) {
        vise_target_image_info_v1 ti{};
        ti.size = sizeof(ti);
        if (g_host->target_image(g_host->ctx, &ti) == VISE_OK && ti.base_address) return ti.base_address;
    }
    // No image from VISE: find it in memory by its PE header.
    uint8_t* p = nullptr;
    MEMORY_BASIC_INFORMATION mbi;
    while (VirtualQuery(p, &mbi, sizeof(mbi)) == sizeof(mbi)) {
        uint8_t* base = static_cast<uint8_t*>(mbi.BaseAddress);
        const bool readable = mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
                              (mbi.Type == MEM_IMAGE || mbi.Type == MEM_PRIVATE) && mbi.RegionSize >= 0x1000;
        if (readable && base == mbi.AllocationBase) {
            uint8_t hdr[0x400];
            if (copyBytes(base, hdr, sizeof(hdr)) && hdr[0] == 'M' && hdr[1] == 'Z') {
                LONG lfanew;
                memcpy(&lfanew, hdr + 0x3C, 4);
                if (lfanew > 0 && lfanew < 0x400 - 0x108) {
                    auto nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(hdr + lfanew);
                    if (nt->Signature == IMAGE_NT_SIGNATURE && nt->FileHeader.TimeDateStamp == kStamp &&
                        sizeOk(nt->OptionalHeader.SizeOfImage))
                        return reinterpret_cast<uint64_t>(base);
                }
            }
        }
        p = base + mbi.RegionSize;
        if (reinterpret_cast<uintptr_t>(p) >= 0x7FFFFFFF0000ull) break;
    }
    return 0;
}

int g_nativeErrors = 0;

}  // namespace

// ---- internal (entry.cpp) ------------------------------------------------------------------------------------------
void setHost(const vise_host_api_v1* h) { g_host = h; }
void setPaths(const wchar_t* ini, const wchar_t* logPath, const char* pluginName) {
    wcsncpy(g_iniPath, ini, MAX_PATH * 2 - 1);
    wcsncpy(g_logPath, logPath, MAX_PATH * 2 - 1);
    g_pluginName = pluginName;
}
void setLogging(bool on, bool debugLines) {
    g_log = on;
    g_debug = on && debugLines;
}
const wchar_t* iniPath() { return g_iniPath; }

// ---- host ----------------------------------------------------------------------------------------------------------
const vise_host_api_v1* host() { return g_host; }

bool hasCapability(const char* name) {
    if (!VF_HOST_HAS(g_host, query_capability)) return false;
    int32_t v = 0;
    return g_host->query_capability(g_host->ctx, vise_str_view_t{name, strlen(name)}, &v) == VISE_OK && v;
}

// ---- log -----------------------------------------------------------------------------------------------------------
void log(const char* tag, const char* fmt, ...) {
    if (!g_log) return;
    va_list ap;
    va_start(ap, fmt);
    vlog(tag, fmt, ap, true);
    va_end(ap);
}
void debug(const char* tag, const char* fmt, ...) {
    if (!g_debug) return;
    va_list ap;
    va_start(ap, fmt);
    vlog(tag, fmt, ap, false);
    va_end(ap);
}
bool debugOn() { return g_debug; }
static volatile bool g_playerProne = false;
void setPlayerProne(bool on) { g_playerProne = on; }
bool playerProne() { return g_playerProne; }

// ---- settings ------------------------------------------------------------------------------------------------------
namespace {
void widen(const char* s, wchar_t* out, size_t cap) {
    if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, out, int(cap))) out[0] = 0;
}
}  // namespace

const char* iniString(const char* section, const char* key, const char* def, char* out, size_t cap) {
    wchar_t ws[128], wk[128], wv[512];
    widen(section, ws, 128);
    widen(key, wk, 128);
    GetPrivateProfileStringW(ws, wk, L"\x01", wv, 512, g_iniPath);
    if (wv[0] == 1 && wv[1] == 0) {
        snprintf(out, cap, "%s", def ? def : "");
        return out;
    }
    // Drop a trailing ; comment and spaces.
    for (wchar_t* c = wv; *c; ++c)
        if (*c == L';') {
            *c = 0;
            break;
        }
    size_t len = wcslen(wv);
    while (len && (wv[len - 1] == L' ' || wv[len - 1] == L'\t')) wv[--len] = 0;
    const wchar_t* start = wv;
    while (*start == L' ' || *start == L'\t') ++start;
    if (!WideCharToMultiByte(CP_UTF8, 0, start, -1, out, int(cap), nullptr, nullptr) && cap) out[0] = 0;
    return out;
}

int iniInt(const char* section, const char* key, int def) {
    char v[64];
    iniString(section, key, "", v, sizeof(v));
    if (!v[0]) return def;
    char* end = nullptr;
    const long r = strtol(v, &end, 0);
    return end == v ? def : int(r);
}

float iniFloat(const char* section, const char* key, float def) {
    char v[64];
    iniString(section, key, "", v, sizeof(v));
    if (!v[0]) return def;
    char* end = nullptr;
    const float r = strtof(v, &end);
    return end == v ? def : r;
}

bool iniBool(const char* section, const char* key, bool def) {
    char v[64];
    iniString(section, key, "", v, sizeof(v));
    if (!v[0]) return def;
    if (!_stricmp(v, "true") || !_stricmp(v, "on") || !_stricmp(v, "yes")) return true;
    if (!_stricmp(v, "false") || !_stricmp(v, "off") || !_stricmp(v, "no")) return false;
    return atoi(v) != 0;
}

void iniWrite(const char* section, const char* key, const char* value) {
    wchar_t ws[128], wk[128], wv[512];
    widen(section, ws, 128);
    widen(key, wk, 128);
    widen(value, wv, 512);
    WritePrivateProfileStringW(ws, wk, wv, g_iniPath);
}

int parseKey(const char* s) {
    if (!s || !s[0]) return 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) return int(strtol(s, nullptr, 16) & 0xFF);
    if (!s[1]) {
        const char c = char(toupper(static_cast<unsigned char>(s[0])));
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return c;
    }
    if ((s[0] == 'F' || s[0] == 'f') && s[1] >= '1' && s[1] <= '9') {
        const int n = atoi(s + 1);
        if (n >= 1 && n <= 24) return VK_F1 + n - 1;
    }
    if (!_strnicmp(s, "Numpad", 6) && s[6] >= '0' && s[6] <= '9' && !s[7]) return VK_NUMPAD0 + (s[6] - '0');
    struct Named { const char* name; int vk; };
    static const Named kNamed[] = {{"NumpadPlus", VK_ADD},   {"NumpadMinus", VK_SUBTRACT}, {"NumpadStar", VK_MULTIPLY},
                                   {"NumpadSlash", VK_DIVIDE}, {"NumpadDot", VK_DECIMAL}, {"Insert", VK_INSERT},
                                   {"Delete", VK_DELETE},    {"Home", VK_HOME},         {"End", VK_END},
                                   {"PageUp", VK_PRIOR},     {"PageDown", VK_NEXT},     {"Space", VK_SPACE},
                                   {"Ctrl", VK_CONTROL},     {"Shift", VK_SHIFT},       {"Alt", VK_MENU},
                                   {"CapsLock", VK_CAPITAL}, {"Tab", VK_TAB}};
    for (const Named& k : kNamed)
        if (!_stricmp(s, k.name)) return k.vk;
    return 0;
}

// ---- the game image ------------------------------------------------------------------------------------------------
uint64_t gameBase() {
    if (g_image == 0) {
        g_image = -1;
        g_base = findGame();
        uint32_t pe = 0, stamp = 0, size = 0;
        if (!g_base || !copyBytes(reinterpret_cast<const void*>(g_base + 0x3C), &pe, 4) || pe < 0x40 || pe > 0x1000 ||
            !copyBytes(reinterpret_cast<const void*>(g_base + pe + 8), &stamp, 4) ||
            !copyBytes(reinterpret_cast<const void*>(g_base + pe + 0x18 + 0x38), &size, 4)) {
            log(nullptr, "the game image wasn't found");
        } else if (stamp != kStamp || !sizeOk(size)) {
            log(nullptr, "the game has timestamp %08X size %08X: not build 1.0.2.1, the one these fixes are for", stamp,
                size);
        } else {
            g_image = 1;
            g_size = size;
            if (size != kImageSize)
                log(nullptr, "the game is build 1.0.2.1 mapped at size %08X (Tequila's native version maps it larger)",
                    size);
        }
    }
    return g_image > 0 ? g_base : 0;
}

uint32_t gameImageSize() { return gameBase() ? g_size : 0; }

// Reads of game memory never fault on a bad address. A fault would be caught, but it goes through every exception
// handler in the game (the host's, other plugins') first, which takes time and lands in their crash logs.
// - A read is first done by Windows with ReadProcessMemory: about half a microsecond, and a bad address just fails.
//   (Not VirtualQuery: inside a big committed heap it walks the page tables to size the region, 1 to 8 ms a call,
//   which made JacketRestore's twice-a-second outfit reads hold the game up for 100 to 670 ms in one frame.)
// - Pages read that way are remembered per thread (64 of them); later reads inside them are a plain guarded copy.
//   A remembered page that has since gone away faults once, is caught, and is forgotten.
constexpr int kPageSlots = 64;
thread_local uintptr_t t_pages[kPageSlots] = {};  // page number + 1, at page number % kPageSlots

bool userRange(uintptr_t p, size_t n) { return n && p >= 0x10000 && p + n > p && ((p + n - 1) >> 47) == 0; }
bool pagesKnown(uintptr_t from, uintptr_t to) {
    for (uintptr_t pg = from >> 12; pg <= (to - 1) >> 12; ++pg)
        if (t_pages[pg % kPageSlots] != pg + 1) return false;
    return true;
}
void rememberPages(uintptr_t from, uintptr_t to) {
    for (uintptr_t pg = from >> 12; pg <= (to - 1) >> 12 && pg - (from >> 12) < kPageSlots; ++pg)
        t_pages[pg % kPageSlots] = pg + 1;
}
void forgetPages(uintptr_t from, uintptr_t to) {
    for (uintptr_t pg = from >> 12; pg <= (to - 1) >> 12 && pg - (from >> 12) < kPageSlots; ++pg)
        if (t_pages[pg % kPageSlots] == pg + 1) t_pages[pg % kPageSlots] = 0;
}

bool readMem(const void* at, void* out, size_t n) {
    const uintptr_t p = reinterpret_cast<uintptr_t>(at);
    if (!userRange(p, n)) return false;
    if (pagesKnown(p, p + n)) {
        if (copyBytes(at, out, n)) return true;
        forgetPages(p, p + n);
        return false;
    }
    SIZE_T got = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), at, out, n, &got) || got != n) return false;
    rememberPages(p, p + n);
    return true;
}

bool canRead(const void* at, size_t n) {
    const uintptr_t p = reinterpret_cast<uintptr_t>(at);
    if (!userRange(p, n)) return false;
    for (uintptr_t q = p; q < p + n; q = (q | 0xFFF) + 1) {  // one byte of each page: access is per page
        const uintptr_t pg = q >> 12;
        if (t_pages[pg % kPageSlots] == pg + 1) continue;
        uint8_t b = 0;
        SIZE_T got = 0;
        if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(q), &b, 1, &got) || got != 1)
            return false;
        t_pages[pg % kPageSlots] = pg + 1;
    }
    return true;
}

bool writeMem(void* at, const void* from, size_t n) {
    if (!at) return false;
    MEMORY_BASIC_INFORMATION mi{};
    if (!VirtualQuery(at, &mi, sizeof(mi)) || mi.State != MEM_COMMIT) return false;
    // Keep code executable while it's written: another thread may be running on that page.
    const bool code = (mi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
    DWORD old = 0;
    const bool changed = VirtualProtect(at, n, code ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE, &old) != 0;
    const bool ok = copyBytes(from, at, n);
    if (changed) VirtualProtect(at, n, old, &old);
    if (ok && code) FlushInstructionCache(GetCurrentProcess(), at, n);
    return ok;
}

bool bytesAre(uint64_t offset, const uint8_t* bytes, size_t n) {
    const uint64_t base = gameBase();
    if (!base || n > 256) return false;
    uint8_t now[256];
    return readMem(reinterpret_cast<const void*>(base + offset), now, n) && memcmp(now, bytes, n) == 0;
}

bool Patch::apply(uint64_t at, const uint8_t* bytes, size_t n, const uint8_t* expect) {
    if (applied || n > sizeof(original)) return false;
    const uint64_t base = gameBase();
    if (!base) return false;
    void* p = reinterpret_cast<void*>(base + at);
    if (!readMem(p, original, n)) return false;
    if (expect && memcmp(original, expect, n) != 0) return false;
    if (!writeMem(p, bytes, n)) return false;
    offset = at;
    size = n;
    applied = true;
    return true;
}

void Patch::restore() {
    if (!applied) return;
    writeMem(reinterpret_cast<void*>(gameBase() + offset), original, size);
    applied = false;
}

// ---- natives -------------------------------------------------------------------------------------------------------
Native& Native::arg(uint64_t v) {
    if (c.arg_count < VISE_NATIVE_MAX_ARGS) c.args[c.arg_count++] = v;
    return *this;
}
Native& Native::arg(float v) {
    uint32_t bits;
    memcpy(&bits, &v, 4);
    return arg(uint64_t(bits));
}
float Native::retFloat(int i) const {
    const uint32_t bits = uint32_t(ret(i));
    float f;
    memcpy(&f, &bits, 4);
    return f;
}
bool Native::call(uint64_t id) {
    if (!VF_HOST_HAS(g_host, invoke_native)) return false;
    const vise_status_t st = g_host->invoke_native(g_host->ctx, id, &c);
    if (st != VISE_OK) {
        if (g_nativeErrors < 40) {
            ++g_nativeErrors;
            log(nullptr, "native 0x%016llX failed: %s", (unsigned long long)id, vise_status_name(st));
        }
        return false;
    }
    return true;
}

Entity playerPed() {
    Native n;
    return n.call(0x6471F11FF69D8A77ull) ? n.retEntity() : Entity{};  // PLAYER_PED_ID
}
Entity vehicleOf(const Entity& ped) {
    if (!ped.valid()) return {};
    Native n;
    n.arg(ped).arg(false);
    return n.call(0xE5D157829F6B52FEull) ? n.retEntity() : Entity{};  // GET_VEHICLE_PED_IS_USING
}
bool exists(const Entity& e) {
    if (!e.valid()) return false;
    Native n;
    n.arg(e);
    return n.call(0xD1F0E9882BD42914ull) && n.retBool();  // DOES_ENTITY_EXIST
}

// ---- hooks ---------------------------------------------------------------------------------------------------------
vise_handle_t hook(const char* tag, uint64_t offset, void* detour, void** original, const uint8_t* expect, size_t n) {
    if (!VF_HOST_HAS(g_host, register_hook) || !hasCapability("hooks")) {
        log(tag, "this VISE can't hook game functions: VISE ABI 1.6 or newer is needed");
        return {};
    }
    if (!gameBase()) return {};
    vise_hook_desc_v1 d{};
    d.size = sizeof(d);
    d.target_rva = offset;
    d.detour = detour;
    d.original = original;
    d.expected = expect;
    d.expected_len = expect ? uint32_t(n) : 0;
    vise_handle_t h{};
    const vise_status_t st = g_host->register_hook(g_host->ctx, &d, &h);
    if (st != VISE_OK) {
        log(tag, "couldn't hook the game function at +%08llX: %s", (unsigned long long)offset, vise_status_name(st));
        return {};
    }
    return h;
}

void unhook(vise_handle_t& h) {
    if (h.id && VF_HOST_HAS(g_host, unregister_hook)) g_host->unregister_hook(g_host->ctx, h);
    h = vise_handle_t{};
}

// ---- VISE game UI table ----------------------------------------------------------------------------------------------
bool gameUi(GameUi& out) {
    memset(&out, 0, sizeof(out));
    HMODULE core = GetModuleHandleW(L"vise_core.dll");
    if (!core) return false;
    using GetFn = int(VISE_CALL*)(void*, uint32_t);
    const FARPROC p = GetProcAddress(core, "vise_core_get_gameui_api");
    if (!p) return false;
    GetFn get = nullptr;
    static_assert(sizeof(get) == sizeof(p), "function pointer size");
    memcpy(&get, &p, sizeof(get));
    int ok = 0;
    __try {
        ok = get(&out, uint32_t(sizeof(out)));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = 0;
    }
    return ok && out.version >= 1 && out.ctx && out.available;
}

}  // namespace vf
