#pragma once
#include <imgui.h>
#include <string>
#include <cstring>
#include <cstdio>
#include "types.h"
#include "settings.h"
#include "offsets.h"
#include "memory/imemory.h"
#include "entity_utils.h"
#include "helpers/icons.h"
#include "overlay.h"

struct PlantedC4State {
    uintptr_t entity = 0;
    Vec3  world_pos{};
    int   bomb_site = 0;
    bool  being_defused = false;
    float defuse_end_time = 0.f;
    float c4_blow_time = 0.f;
    bool  valid = false;
};

static float get_cur_time() {
    if (!g_offsets.client.dwGlobalVars) return 0.f;
    uintptr_t gv = g_memory->read<uintptr_t>(
        g_memory->get_client_base() + g_offsets.client.dwGlobalVars);
    if (!gv) return 0.f;
    return g_memory->read<float>(gv + 0x30);
}

// Read the designer name (class name string) of an entity instance.
// Chain: entity -> CEntityInstance::m_pEntity (CEntityIdentity*)
//        -> CEntityIdentity::m_designerName (CUtlSymbolLarge, char* at +0)
static bool entity_designer_name(uintptr_t entity, char* out, size_t max_len)
{
    if (!entity || max_len == 0) return false;
    out[0] = 0;

    uintptr_t ident = g_memory->read<uintptr_t>(
        entity + g_offsets.CEntityInstance.m_pEntity);
    if (!ident) return false;

    // m_designerName is a CUtlSymbolLarge; its first 8 bytes hold a
    // pointer to the null-terminated name string.
    uintptr_t str_ptr = g_memory->read<uintptr_t>(
        ident + g_offsets.CEntityIdentity.m_designerName);
    if (!str_ptr || str_ptr < 0x10000) return false;

    size_t n = max_len - 1;
    if (n > 32) n = 32;
    if (!g_memory->read_raw(str_ptr, out, n)) return false;
    out[n] = 0;
    return true;
}

// Scan the entity list for the planted C4 by designer name "c4_planted".
// Uses the same bulk-read approach as the entity reader — reads the first
// entity page in one syscall and scans every slot for a matching entity.
static PlantedC4State read_planted_c4()
{
    PlantedC4State state{};
    uintptr_t client = g_memory->get_client_base();
    if (!client || !g_offsets.client.dwEntityList) return state;

    uintptr_t entity_list = g_memory->read<uintptr_t>(client + g_offsets.client.dwEntityList);
    if (!entity_list) return state;

    // Read both entity pages (page 0 = indices 0-511, page 1 = indices 512-1023)
    // in one or two bulk syscalls. Each page is ENTRY_STRIDE * PAGE_SIZE bytes.
    static constexpr size_t PAGE_ENTRIES = 512;
    static constexpr size_t PAGE_BUF_BYTES = EntityList::ENTRY_STRIDE * PAGE_ENTRIES;
    static uint8_t page_buf[PAGE_BUF_BYTES];

    uintptr_t pages[2]{};
    uint32_t handle0 = 1;               // page 0
    uint32_t handle1 = (uint32_t)PAGE_ENTRIES; // page 1
    pages[0] = EntityList::get_page(entity_list, handle0);
    pages[1] = EntityList::get_page(entity_list, handle1);

    for (int pg = 0; pg < 2; pg++) {
        if (!pages[pg]) continue;

        if (!g_memory->read_raw(pages[pg], page_buf, PAGE_BUF_BYTES)) continue;

        for (size_t slot = 1; slot < PAGE_ENTRIES; slot++) {
            uintptr_t ent;
            memcpy(&ent, page_buf + EntityList::ENTRY_STRIDE * slot, sizeof(uintptr_t));
            if (!ent) continue;

            char name[33]{};
            if (!entity_designer_name(ent, name, sizeof(name))) continue;
            if (strcmp(name, "c4_planted") != 0) continue;

            // Found the planted C4.
            uintptr_t scene = g_memory->read<uintptr_t>(
                ent + g_offsets.C_BaseEntity.m_pGameSceneNode);
            if (scene)
                state.world_pos = g_memory->read<Vec3>(
                    scene + g_offsets.CGameSceneNode.m_vecAbsOrigin);

            if (g_offsets.C4.m_nBombSite)
                state.bomb_site = g_memory->read<int>(ent + g_offsets.C4.m_nBombSite);
            if (g_offsets.C4.m_bBeingDefused)
                state.being_defused = g_memory->read<bool>(ent + g_offsets.C4.m_bBeingDefused);
            if (g_offsets.C4.m_flDefuseCountDown)
                state.defuse_end_time = g_memory->read<float>(ent + g_offsets.C4.m_flDefuseCountDown);
            if (g_offsets.C4.m_flC4Blow)
                state.c4_blow_time = g_memory->read<float>(ent + g_offsets.C4.m_flC4Blow);

            bool ticking = g_offsets.C4.m_bBombTicking
                ? g_memory->read<bool>(ent + g_offsets.C4.m_bBombTicking)
                : true;

            state.entity = ent;
            state.valid = ticking;
            return state;
        }
    }

    return state;
}

static void draw_c4_esp(ImDrawList* draw, const PlantedC4State& c4, int sw, int sh, const Matrix4x4& vm)
{
    if (!g_settings.c4_esp_enabled || !g_settings.master_switch) return;

    ImVec2 screen;
    if (!w2s(c4.world_pos, vm, sw, sh, screen))
        return;

    ImU32 text_color = ImGui::GetColorU32({1.0f, 0.47f, 0.47f, 1.0f});
    ImU32 defuse_color = ImGui::GetColorU32({1.0f, 0.84f, 0.47f, 1.0f});

    ImFont* font = g_overlay.esp_font;
    float font_size = g_settings.esp_font_atlas_size;

    if (font) {
        ImU32 shadow = IM_COL32(0, 0, 0, 230);
        auto draw_shadowed = [&](float fs, const char* txt, ImVec2 pos, ImU32 col) {
            ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0.f, txt);
            ImVec2 p(pos.x - ts.x * 0.5f, pos.y);
            draw->AddText(font, fs, {p.x - 1, p.y - 1}, shadow, txt);
            draw->AddText(font, fs, {p.x + 1, p.y - 1}, shadow, txt);
            draw->AddText(font, fs, {p.x - 1, p.y + 1}, shadow, txt);
            draw->AddText(font, fs, {p.x + 1, p.y + 1}, shadow, txt);
            draw->AddText(font, fs, p, col, txt);
        };

        draw_shadowed(font_size, "PLANTED C4", {screen.x, screen.y - font_size - 4.f}, text_color);

        char site_label[32]; snprintf(site_label, sizeof(site_label), "[%s]", (c4.bomb_site == 0) ? "A" : "B");
        draw_shadowed(font_size, site_label, {screen.x, screen.y + 2.f}, text_color);

        if (c4.being_defused) {
            float remaining = c4.defuse_end_time - get_cur_time();
            if (remaining < 0.f || remaining > 10.f) remaining = 0.f;
            char buf[64]; snprintf(buf, sizeof(buf), "DEFUSING (%.1fs)", remaining);
            draw_shadowed(font_size, buf, {screen.x, screen.y + font_size + 6.f}, defuse_color);
        }
    }
}

static void draw_bomb_timer(const PlantedC4State& c4)
{
    if (!g_settings.show_bomb_timer || !g_settings.master_switch)
        return;

    const float window_w = 260.f;

    // Resolve sentinel position
    {
        float bx = g_settings.bomb_x;
        float by = g_settings.bomb_y;
        if (bx < 0) { bx = 10.f; g_settings.bomb_x = bx; }
        if (by < 0) { by = 200.f; g_settings.bomb_y = by; }
    }

    ImGui::SetNextWindowPos({g_settings.bomb_x, g_settings.bomb_y}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints({window_w, 0}, {window_w, 600});
    ImGui::SetNextWindowBgAlpha(0.88f);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.f, 0.f});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0.f, 0.f});

    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.04f, 0.05f, 0.08f, 0.88f));

    ImGui::Begin("##bomb_timer", nullptr,
        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 w_origin = ImGui::GetWindowPos();
    ImVec2 w_size = ImGui::GetWindowSize();
    ImVec2 w_max = w_origin + w_size;

    // ── Accent top glow bar ──
    dl->AddRectFilled(w_origin, {w_max.x, w_origin.y + 2.f},
        IM_COL32(0, 220, 200, 160));
    dl->AddRectFilled({w_origin.x, w_origin.y + 2.f}, {w_max.x, w_origin.y + 4.f},
        IM_COL32(0, 220, 200, 60));

    // ── Header ──
    const float header_h = 36.f;
    ImFont* title_font = fonts::bold();
    ImFont* icon_font = fonts::icon();

    // Bomb icon
    if (icon_font) {
        dl->AddText(icon_font, 14.f,
            {w_origin.x + 12.f, w_origin.y + header_h * 0.5f - 7.f},
            IM_COL32(220, 180, 80, 220), icons::target);
    }

    ImFont* bf = g_overlay.spec_font ? g_overlay.spec_font : fonts::regular();
    if (bf) {
        const char* title_str = c4.valid ? "BOMB TIMER" : "BOMB TIMER";
        float title_fs = 12.f;
        ImVec2 ts = bf->CalcTextSizeA(title_fs, FLT_MAX, 0.f, title_str);
        float title_x = icon_font ? 32.f : 14.f;
        dl->AddText(bf, title_fs,
            {w_origin.x + title_x, w_origin.y + header_h * 0.5f - ts.y * 0.5f},
            IM_COL32(220, 223, 230, 230), title_str);
    }

    // ── Header separator ──
    float sep_y = w_origin.y + header_h;
    dl->AddRectFilled({w_origin.x + 10.f, sep_y}, {w_max.x - 10.f, sep_y + 1.f},
        IM_COL32(36, 38, 52, 120));

    // ── Content ──
    ImGui::SetCursorPos({12.f, header_h + 10.f});

    if (c4.valid) {
        float cur_time = 0.f;
        if (g_offsets.client.dwGlobalVars) {
            uintptr_t gv = g_memory->read<uintptr_t>(
                g_memory->get_client_base() + g_offsets.client.dwGlobalVars);
            if (gv) cur_time = g_memory->read<float>(gv + 0x30);
        }
        float remaining = c4.c4_blow_time - cur_time;
        if (remaining < 0.f) remaining = 0.f;
        if (remaining > 40.f) remaining = 40.f;
        float progress = remaining / 40.f;

        const char* site = (c4.bomb_site == 0) ? "A" : "B";
        char site_label[32];
        snprintf(site_label, sizeof(site_label), "Bomb on %s", site);

        // Site label
        ImVec2 sl_size = bf->CalcTextSizeA(13.f, FLT_MAX, 0.f, site_label);
        ImGui::SetCursorPosX((window_w - sl_size.x) * 0.5f - 6.f);
        ImGui::PushFont(bf);
        ImGui::TextDisabled("%s", site_label);
        ImGui::PopFont();

        // Timer text (big, bold)
        char timer_buf[32];
        snprintf(timer_buf, sizeof(timer_buf), "%.2f", remaining);
        ImVec2 timer_size = ImGui::CalcTextSize(timer_buf);
        ImGui::SetCursorPosX((window_w - timer_size.x) * 0.5f - 6.f);

        ImU32 timer_col;
        if (c4.being_defused && remaining > 5.f)
            timer_col = IM_COL32(32, 200, 190, 235);
        else if (remaining <= 10.f)
            timer_col = IM_COL32(230, 60, 70, 235);
        else
            timer_col = IM_COL32(220, 223, 230, 235);
        ImGui::TextColored(ImColor(timer_col), "%s", timer_buf);

        // Progress bar
        ImGui::Dummy({0.f, 6.f});
        ImVec2 pos = ImGui::GetCursorScreenPos();
        float w = window_w - 24.f;
        float bar_h = 10.f;
        float bar_round = 5.f;

        ImU32 bg_bar = IM_COL32(22, 24, 36, 200);
        ImU32 fill_bar;
        if (c4.being_defused && remaining > 5.f)
            fill_bar = IM_COL32(32, 200, 190, 230);
        else if (remaining <= 10.f)
            fill_bar = IM_COL32(230, 60, 70, 230);
        else
            fill_bar = IM_COL32(0, 220, 200, 200);

        dl->AddRectFilled(pos, {pos.x + w, pos.y + bar_h}, bg_bar, bar_round);
        if (progress > 0.f)
            dl->AddRectFilled(pos, {pos.x + w * progress, pos.y + bar_h}, fill_bar, bar_round);
        ImGui::Dummy({0.f, bar_h + 4.f});

        // Defusing status
        if (c4.being_defused) {
            float defuse_remaining = c4.defuse_end_time - get_cur_time();
            if (defuse_remaining < 0.f || defuse_remaining > 10.f) defuse_remaining = 0.f;
            char def_buf[64];
            snprintf(def_buf, sizeof(def_buf), "Defusing: %.2f s", defuse_remaining);
            ImVec2 def_size = ImGui::CalcTextSize(def_buf);
            ImGui::SetCursorPosX((window_w - def_size.x) * 0.5f - 6.f);
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.125f, 0.78f, 0.75f, 0.95f));
            ImGui::Text("%s", def_buf);
            ImGui::PopStyleColor();
        }
    } else {
        // "C4 not planted" state
        ImGui::Dummy({0.f, 6.f});
        if (bf) {
            const char* idle_str = "C4 not planted";
            float idle_fs = 14.f;
            ImVec2 is = bf->CalcTextSizeA(idle_fs, FLT_MAX, 0.f, idle_str);
            float ix = (window_w - is.x) * 0.5f - 6.f;
            dl->AddText(bf, idle_fs, {w_origin.x + ix, w_origin.y + header_h + 20.f},
                IM_COL32(140, 144, 158, 180), idle_str);
        }
        ImGui::Dummy({0.f, 30.f});
    }

    // ── Bottom spacer ──
    ImGui::Dummy({0.f, 6.f});

    // Save draggable position
    {
        ImVec2 wp = ImGui::GetWindowPos();
        g_settings.bomb_x = wp.x;
        g_settings.bomb_y = wp.y;
    }

    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(4);
}

// -----------------------------------------------------------------------
// Dropped C4 (on ground, not planted)
// -----------------------------------------------------------------------
struct DroppedC4State {
    uintptr_t entity = 0;
    Vec3  world_pos{};
    bool  valid = false;
};

static DroppedC4State read_dropped_c4(bool bomb_planted = false)
{
    DroppedC4State state{};
    uintptr_t client = g_memory->get_client_base();
    if (!client || !g_offsets.client.dwWeaponC4) return state;

    // Don't show dropped C4 while C4 is planted
    if (bomb_planted) return state;

    uintptr_t c4_ptr = g_memory->read<uintptr_t>(client + g_offsets.client.dwWeaponC4);
    if (!c4_ptr) return state;

    uintptr_t c4_entity = g_memory->read<uintptr_t>(c4_ptr);
    if (!c4_entity) return state;

    // Verify it's still a C4 weapon
    uint16_t def_index = g_memory->read<uint16_t>(
        c4_entity + g_offsets.C_EconEntity.m_AttributeManager
               + g_offsets.C_AttributeContainer.m_Item
               + g_offsets.C_EconItemView.m_iItemDefinitionIndex);
    if (def_index != 49) return state;

    uintptr_t scene = g_memory->read<uintptr_t>(c4_entity + g_offsets.C_BaseEntity.m_pGameSceneNode);
    if (!scene) return state;

    state.world_pos = g_memory->read<Vec3>(scene + g_offsets.CGameSceneNode.m_vecAbsOrigin);
    if (state.world_pos.x == 0.f && state.world_pos.y == 0.f && state.world_pos.z == 0.f)
        return state;

    state.entity = c4_entity;
    state.valid = true;
    return state;
}

static void draw_dropped_c4_esp(ImDrawList* draw, const DroppedC4State& c4, int sw, int sh, const Matrix4x4& vm)
{
    if (!g_settings.c4_esp_enabled || !g_settings.master_switch) return;

    ImVec2 screen;
    if (!w2s(c4.world_pos, vm, sw, sh, screen))
        return;

    ImFont* font = g_overlay.esp_font;
    float font_size = g_settings.esp_font_atlas_size;

    if (font) {
        ImU32 col = IM_COL32(255, 165, 0, 230);
        ImU32 shadow = IM_COL32(0, 0, 0, 230);
        ImVec2 ts = font->CalcTextSizeA(font_size, FLT_MAX, 0.f, "DROPPED C4");
        float lx = screen.x - ts.x * 0.5f;
        float ly = screen.y - ts.y - 4.f;
        draw->AddText(font, font_size, {lx - 1, ly - 1}, shadow, "DROPPED C4");
        draw->AddText(font, font_size, {lx + 1, ly - 1}, shadow, "DROPPED C4");
        draw->AddText(font, font_size, {lx - 1, ly + 1}, shadow, "DROPPED C4");
        draw->AddText(font, font_size, {lx + 1, ly + 1}, shadow, "DROPPED C4");
        draw->AddText(font, font_size, {lx, ly}, col, "DROPPED C4");
    }
}
