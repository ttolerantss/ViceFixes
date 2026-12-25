// ViceFixes core: the start of VISE's native Game UI table, as far as the fixes use it.
//
// VISE (https://github.com/letilav0/VISE, MIT) publishes this table from vise_core.dll through
// vise_core_get_gameui_api (core/include/vise/core_runtime.h). The layout below is the leading part of its
// vise_gameui_api_v1 (core/include/vise/game_ui.hpp), field for field; the table only grows at its end, so a copy
// of this prefix stays valid on newer VISE builds. Only the members up to settings_row_poll are declared.
#pragma once
#include <cstddef>
#include <cstdint>

#include "vise.h"

namespace vf {

struct GameUi {
    uint32_t size;
    uint32_t version;
    uint32_t available;
    uint32_t reserved;
    void* ctx;

    vise_status_t(VISE_CALL* status)(void* ctx, const char** out_text);

    vise_status_t(VISE_CALL* notice_show)(void* ctx, int32_t kind, const char* title, const char* body,
                                          uint64_t picture_key, float seconds, const char* const* answers,
                                          uint32_t answer_count, uint32_t* out_id);
    vise_status_t(VISE_CALL* notice_cancel)(void* ctx, uint32_t id);

    vise_status_t(VISE_CALL* hud_show)(void* ctx, int32_t type, const char* title, const char* body,
                                       uint64_t picture_key, float seconds, const char* const* answers,
                                       uint32_t answer_count, uint32_t* out_id);
    vise_status_t(VISE_CALL* hud_poll)(void* ctx, uint32_t id, int32_t* out_answer);

    vise_status_t(VISE_CALL* prompt_show)(void* ctx, const char* desc, uint32_t* out_id);
    vise_status_t(VISE_CALL* prompt_pressed)(void* ctx, uint32_t id, int32_t* out_pressed);
    vise_status_t(VISE_CALL* prompt_hide)(void* ctx, uint32_t id);

    vise_status_t(VISE_CALL* group_show)(void* ctx, const char* heading, const char* const* choices,
                                         uint32_t choice_count, uint32_t* out_id);
    vise_status_t(VISE_CALL* group_poll)(void* ctx, uint32_t id, int32_t* out_choice);
    vise_status_t(VISE_CALL* group_close)(void* ctx, uint32_t id);

    // The title's alert screen (WarningScreenMgr). Buttons are 1..5 labels in the order A, B, X, Y, fifth.
    // page_poll gives 1..5 for the button pressed since the last poll, 0 for none.
    vise_status_t(VISE_CALL* page_show)(void* ctx, const char* heading, const char* body, const char* const* buttons,
                                        uint32_t button_count, uint32_t priority, uint32_t background,
                                        uint64_t* out_handle);
    vise_status_t(VISE_CALL* page_close)(void* ctx, uint64_t handle);
    vise_status_t(VISE_CALL* page_update)(void* ctx, uint64_t handle, const char* heading, const char* body);
    vise_status_t(VISE_CALL* page_poll)(void* ctx, uint64_t handle, int32_t* out_slot);

    vise_status_t(VISE_CALL* phone_app_add)(void* ctx, const char* name, const char* label, uint64_t icon_key,
                                            uint32_t* out_id);
    vise_status_t(VISE_CALL* phone_app_remove)(void* ctx, uint32_t id);
    vise_status_t(VISE_CALL* phone_reminder_add)(void* ctx, const char* title, const char* body, uint32_t* out_id);
    vise_status_t(VISE_CALL* phone_message_send)(void* ctx, const char* thread, const char* body, uint32_t* out_id);
    vise_status_t(VISE_CALL* phone_feed_post)(void* ctx, const char* title, const char* body, uint64_t picture_key,
                                              uint32_t* out_id);
    vise_status_t(VISE_CALL* phone_wallpaper_set)(void* ctx, uint64_t picture_key);
    vise_status_t(VISE_CALL* phone_picture_set)(void* ctx, uint64_t picture_key);

    // A section of the game's own Settings screen (one for every plugin: a later caller replaces it) with up to 8
    // on/off switches. settings_row_poll gives the switch and a one-shot "changed" flag.
    vise_status_t(VISE_CALL* pause_row_add)(void* ctx, const char* label, uint32_t* out_id);
    vise_status_t(VISE_CALL* pause_row_remove)(void* ctx, uint32_t id);
    vise_status_t(VISE_CALL* settings_section_add)(void* ctx, const char* name, uint32_t* out_id);
    vise_status_t(VISE_CALL* settings_section_remove)(void* ctx, uint32_t id);
    vise_status_t(VISE_CALL* settings_row_add)(void* ctx, uint32_t section_id, const char* label, uint32_t* out_id);
    vise_status_t(VISE_CALL* settings_row_remove)(void* ctx, uint32_t id);
    vise_status_t(VISE_CALL* settings_row_add_ex)(void* ctx, uint32_t section_id, const char* label, int32_t kind,
                                                  int32_t value, uint32_t* out_id);
    vise_status_t(VISE_CALL* settings_row_poll)(void* ctx, uint32_t id, int32_t* out_value, int32_t* out_changed);
};

constexpr int32_t kNoticeTip = 0;  // VISE_GAMEUI_NOTICE_TIP

// The table field is there in the copy VISE gave us and is filled in.
#define VF_UI_HAS(ui, fn) ((ui).size >= offsetof(vf::GameUi, fn) + sizeof((ui).fn) && (ui).fn != nullptr)

// A fresh copy of the table, or false (VISE's core isn't loaded, is too old, or hasn't published it yet).
bool gameUi(GameUi& out);

}  // namespace vf
