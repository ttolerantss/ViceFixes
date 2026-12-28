// ViceFixes core: what every fix shares. The VISE host, the log, the settings file, the game image, memory, natives,
// hooks and the VISE menu page.
//
// A fix is one Fix struct (see the bottom of this file). The same fix source builds into ViceFixes.asi (all fixes, one
// ViceFixes.ini) and into its own <Id>.asi (that fix alone, <Id>.ini). If both are installed, the first one the game
// loads runs the fix and the other leaves it alone.
#pragma once
#include <cstddef>
#include <cstdint>

#include "vise.h"

namespace vf {

// ---- host ----------------------------------------------------------------------------------------------------------
const vise_host_api_v1* host();
bool hasCapability(const char* name);  // query_capability(name) is 1

// ---- log -----------------------------------------------------------------------------------------------------------
// One log file next to the plugin (ViceFixes.log, or <Id>.log for a single fix) and the VISE log. Any thread.
// `tag` is the fix's id; every line starts with it.
void log(const char* tag, const char* fmt, ...);
void debug(const char* tag, const char* fmt, ...);  // only with DebugLog=1
bool debugOn();
// Set by Prone while the player is lying down or getting down/up, so other fixes leave the player's speed alone.
void setPlayerProne(bool on);
bool playerProne();

// ---- settings ------------------------------------------------------------------------------------------------------
// The plugin's ini. Each fix has its own [<Id>] section. Values are read when asked, so call these once at start.
int iniInt(const char* section, const char* key, int def);
float iniFloat(const char* section, const char* key, float def);
bool iniBool(const char* section, const char* key, bool def);
// The text value (trimmed), or def. out must hold cap bytes.
const char* iniString(const char* section, const char* key, const char* def, char* out, size_t cap);
void iniWrite(const char* section, const char* key, const char* value);  // stores a value (the menu's toggles use it)
// A key name as a Windows virtual-key code: a letter or digit, F1..F24, Numpad0..9, or 0x.. hex. 0 if empty/unknown.
int parseKey(const char* name);

// A row in the game's Settings screen, right after the fix's own switch, that runs `onPress` when it is picked. The game
// lends only on/off switches there, so the row is a switch and each flip counts as a press. Register it at load (a
// static initializer), before the Settings section is built. onPress runs on a thread of ours: the Settings screen
// pauses scripts, so no tick runs while it is open.
void settingsButton(const char* fixId, const char* label, void (*onPress)());

// ---- the game image ------------------------------------------------------------------------------------------------
// The game image base when it is Xbox Series build 1.0.2.1 (PE timestamp 0x6AF783D4), else 0. Every RVA in a fix is for
// that build.
uint64_t gameBase();
// Its SizeOfImage as mapped (larger than 1.0.2.1's 0x0B06D000 under Tequila's native version), or 0 like gameBase().
uint32_t gameImageSize();
inline void* rva(uint64_t offset) { return reinterpret_cast<void*>(gameBase() + offset); }
bool readMem(const void* at, void* out, size_t n);         // false if the memory can't be read
bool canRead(const void* at, size_t n);                    // readable right now (no fault, nothing copied)
bool writeMem(void* at, const void* from, size_t n);        // unprotects the page while writing; false on failure
bool bytesAre(uint64_t offset, const uint8_t* bytes, size_t n);  // the game image has these bytes at offset

// A patch to the game image that remembers what it replaced. apply() checks `expect` first (when given).
struct Patch {
    uint64_t offset = 0;
    uint8_t original[64] = {};
    size_t size = 0;
    bool applied = false;
    bool apply(uint64_t at, const uint8_t* bytes, size_t n, const uint8_t* expect = nullptr);
    void restore();
};

// ---- natives (script thread: a fix's tick) -------------------------------------------------------------------------
// A script entity (ped, vehicle, object): two 8-byte cells. All zero = none.
struct Entity {
    uint64_t a = 0, b = 0;
    bool valid() const { return a || b; }
    bool operator==(const Entity& o) const { return a == o.a && b == o.b; }
    bool operator!=(const Entity& o) const { return !(*this == o); }
};

// One native call. Arguments are 8-byte cells; an entity or a vector takes several.
struct Native {
    vise_native_ctx_v1 c{};
    Native() { c.size = sizeof(c); }
    Native& arg(uint64_t v);
    Native& arg(int v) { return arg(uint64_t(int64_t(v))); }
    Native& arg(unsigned v) { return arg(uint64_t(v)); }
    Native& arg(bool v) { return arg(uint64_t(v ? 1 : 0)); }
    Native& arg(float v);
    Native& arg(const Entity& e) { return arg(e.a).arg(e.b); }
    bool call(uint64_t id);  // false (and a log line, the first few times) if VISE refuses it
    uint64_t ret(int i = 0) const { return i < int(c.return_count) ? c.returns[i] : 0; }
    int retInt(int i = 0) const { return int(int32_t(uint32_t(ret(i)))); }
    bool retBool(int i = 0) const { return (ret(i) & 0xFF) != 0; }
    float retFloat(int i = 0) const;
    Entity retEntity() const { return Entity{ret(0), ret(1)}; }
};

Entity playerPed();                     // PLAYER_PED_ID
Entity vehicleOf(const Entity& ped);    // GET_VEHICLE_PED_IS_USING
bool exists(const Entity& e);           // DOES_ENTITY_EXIST

// ---- hooks ---------------------------------------------------------------------------------------------------------
// Hooks a function of the game image through VISE (needs the "hooks" capability, VISE ABI 1.6+). `expect` (up to 32
// bytes) must match the function's start or nothing is hooked. *original receives the way to call the real function.
// Returns a handle for unhook(), or {0,0} on failure (logged under tag).
vise_handle_t hook(const char* tag, uint64_t offset, void* detour, void** original, const uint8_t* expect, size_t n);
void unhook(vise_handle_t& h);

// ---- a fix ---------------------------------------------------------------------------------------------------------
struct Fix {
    const char* id;          // "MoreVehicleStorage": the ini section, log tag, the single build's file name
    const char* title;       // "More Vehicle Storage": shown on the menu page
    const char* summary;     // one line for the menu and the ini
    const char* version;     // "1.0.0"
    bool defaultOn;          // Enabled= when the ini doesn't say
    const char* iniDefaults; // the fix's own settings for a new ini, "; comment\r\nKey=Value\r\n" lines, or nullptr
    // Called on the script thread once natives work and the fix is enabled. Return false if the fix can't run (log why);
    // it then stays off until the game restarts.
    bool (*start)();
    void (*tick)(double dt);  // every script frame while running (may be nullptr)
    void (*stop)();           // undo everything start did: the menu toggle, or the plugin unloading (may be nullptr)
};

}  // namespace vf

// Each fix defines exactly one of these in its own source: VF_FIX(MoreVehicleStorage) = { "MoreVehicleStorage", ... };
#define VF_FIX(Id) extern const vf::Fix vf_fix_##Id; const vf::Fix vf_fix_##Id
