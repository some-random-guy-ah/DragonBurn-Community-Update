#pragma once
#include <imgui.h>
#include <vector>
#include <string>
#include <cstdint>
#include "memory/memory_syscall.h"
#include "offsets.h"
#include "settings.h"
#include "entity_utils.h"
#include "overlay.h"
#include "helpers/fonts.h"
#include "helpers/icons.h"
#include "theme/colors.h"

class SpectatorList {
public:
    std::vector<std::string> spectators;

    void update(uintptr_t entity_list, uintptr_t local_pawn, uintptr_t local_controller) {
        spectators.clear();
        if (!entity_list || !local_pawn) return;

        uint32_t local_handle_player = 0;
        uint32_t local_handle_pawn = 0;
        if (local_controller) {
            local_handle_player = g_memory->read<uint32_t>(
                local_controller + g_offsets.CCSPlayerController.m_hPlayerPawn);
            local_handle_pawn = g_memory->read<uint32_t>(
                local_controller + g_offsets.CCSPlayerController.m_hPawn);
        }

        uintptr_t first_page = g_memory->read<uintptr_t>(
            entity_list + EntityList::PAGE_HEADER);
        if (!first_page) return;

        for (int i = 1; i < EntityList::MAX_PLAYERS; i++) {
            uintptr_t controller = g_memory->read<uintptr_t>(
                first_page + EntityList::ENTRY_STRIDE * (i & EntityList::INDEX_MASK));
            if (!controller || controller == local_controller) continue;

            char name[128]{};
            read_player_name(controller, name, sizeof(name));
            if (!name[0]) continue;

            uint32_t pawn_handle = get_pawn_handle(controller);
            if (!pawn_handle) continue;

            uintptr_t pawn = EntityList::resolve_handle(entity_list, pawn_handle);
            if (!pawn || pawn == local_pawn) continue;

            int health = g_memory->read<int>(pawn + g_offsets.C_BaseEntity.m_iHealth);
            int team = g_memory->read<int>(pawn + g_offsets.C_BaseEntity.m_iTeamNum);
            if (health > 0 && team != 1) continue;

            uintptr_t obs_svc = g_memory->read<uintptr_t>(
                pawn + g_offsets.C_BasePlayerPawn.m_pObserverServices);
            if (!obs_svc) continue;

            uint32_t obs_target = g_memory->read<uint32_t>(
                obs_svc + g_offsets.CPlayer_ObserverServices.m_hObserverTarget);
            if (!obs_target || obs_target == 0xFFFFFFFF) continue;

            bool match = false;
            if (local_handle_pawn && obs_target == local_handle_pawn) match = true;
            if (!match && local_handle_player && obs_target == local_handle_player) match = true;
            if (!match) {
                uintptr_t resolved = EntityList::resolve_handle(entity_list, obs_target);
                if (resolved == local_pawn) match = true;
            }

            if (match) {
                bool dup = false;
                for (const auto& s : spectators)
                    if (s == name) { dup = true; break; }
                if (!dup) spectators.push_back(name);
            }
        }
    }

    void draw(int screen_w) {
        if (!g_settings.draw_spectators || !g_settings.master_switch)
            return;

        float window_w = 260.0f;

        // Resolve sentinel
        float sx = g_settings.spec_x;
        float sy = g_settings.spec_y;
        if (sx < 0) {
            sx = (float)screen_w - window_w - 10.0f;
            g_settings.spec_x = sx;
        }

        ImGui::SetNextWindowPos({sx, sy}, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSizeConstraints({window_w, 0}, {window_w, 1000});
        ImGui::SetNextWindowBgAlpha(0.88f);

        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 8.f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.f, 0.f});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0.f, 0.f});

        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.04f, 0.05f, 0.08f, 0.88f));

        int flags = ImGuiWindowFlags_NoCollapse |
                    ImGuiWindowFlags_AlwaysAutoResize |
                    ImGuiWindowFlags_NoFocusOnAppearing |
                    ImGuiWindowFlags_NoNav |
                    ImGuiWindowFlags_NoResize |
                    ImGuiWindowFlags_NoTitleBar |
                    ImGuiWindowFlags_NoScrollbar;

        ImGui::Begin("##spectators", nullptr, flags);

        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 w_origin = ImGui::GetWindowPos();
        ImVec2 w_size = ImGui::GetWindowSize();
        ImVec2 w_max = w_origin + w_size;

        // ── Accent top glow bar ──
        dl->AddRectFilled(ImVec2(w_origin.x, w_origin.y), ImVec2(w_max.x, w_origin.y + 2.f),
            IM_COL32(0, 220, 200, 160));
        dl->AddRectFilled(ImVec2(w_origin.x, w_origin.y + 2.f), ImVec2(w_max.x, w_origin.y + 4.f),
            IM_COL32(0, 220, 200, 60));

        // ── Header ──
        const float header_h = 36.f;
        ImFont* title_font = fonts::bold();
        ImFont* icon_font = fonts::icon();

        // Icon
        if (icon_font) {
            dl->AddText(icon_font, 14.f,
                ImVec2(w_origin.x + 12.f, w_origin.y + header_h * 0.5f - 7.f),
                IM_COL32(0, 220, 200, 220), icons::target);
        }

        // "SPECTATORS" title
        ImFont* spec_f = g_overlay.spec_font ? g_overlay.spec_font : fonts::regular();
        if (spec_f) {
            const char* title_str = "SPECTATORS";
            float title_fs = 12.f;
            ImVec2 ts = spec_f->CalcTextSizeA(title_fs, FLT_MAX, 0.f, title_str);
            float title_x = icon_font ? 32.f : 14.f;
            dl->AddText(spec_f, title_fs,
                ImVec2(w_origin.x + title_x, w_origin.y + header_h * 0.5f - ts.y * 0.5f),
                IM_COL32(220, 223, 230, 230), title_str);

            // Count badge
            char count_s[8];
            snprintf(count_s, sizeof(count_s), "%zu", spectators.size());
            ImVec2 cs = spec_f->CalcTextSizeA(11.f, FLT_MAX, 0.f, count_s);
            float badge_w = cs.x + 12.f;
            float badge_h = 18.f;
            float badge_y = w_origin.y + header_h * 0.5f - badge_h * 0.5f;
            ImRect badge(ImVec2(w_max.x - badge_w - 10.f, badge_y),
                         ImVec2(w_max.x - 10.f, badge_y + badge_h));
            dl->AddRectFilled(badge.Min, badge.Max, IM_COL32(0, 220, 200, 30), 9.f);
            dl->AddRect(badge.Min, badge.Max, IM_COL32(0, 220, 200, 80), 9.f);
            dl->AddText(spec_f, 11.f,
                ImVec2(badge.GetCenter().x - cs.x * 0.5f, badge.GetCenter().y - cs.y * 0.5f),
                IM_COL32(0, 220, 200, 240), count_s);
        }

        // ── Header separator ──
        float sep_y = w_origin.y + header_h;
        dl->AddRectFilled(ImVec2(w_origin.x + 10.f, sep_y), ImVec2(w_max.x - 10.f, sep_y + 1.f),
            IM_COL32(36, 38, 52, 120));

        // ── Spectator rows ──
        ImGui::SetCursorPos(ImVec2(12.f, header_h + 8.f));

        if (spec_f) {
            float row_fs = 13.f;
            for (size_t i = 0; i < spectators.size(); ++i) {
                ImVec2 row_start = ImGui::GetCursorScreenPos();

                // Subtle alternating row bg
                if (i % 2 == 1) {
                    dl->AddRectFilled(
                        ImVec2(w_origin.x + 6.f, row_start.y - 1.f),
                        ImVec2(w_max.x - 6.f, row_start.y + 20.f),
                        IM_COL32(255, 255, 255, 6), 4.f);
                }

                // Accent dot
                dl->AddCircleFilled(ImVec2(w_origin.x + 16.f, row_start.y + 8.f), 2.5f,
                    IM_COL32(0, 220, 200, 180));

                // Player name
                dl->AddText(spec_f, row_fs,
                    ImVec2(w_origin.x + 26.f, row_start.y),
                    IM_COL32(220, 223, 230, 230), spectators[i].c_str());

                ImGui::Dummy(ImVec2(0.f, 20.f));
            }
        }

        // ── Bottom spacer ──
        ImGui::Dummy(ImVec2(0.f, 6.f));

        // Save draggable position
        {
            ImVec2 wp = ImGui::GetWindowPos();
            g_settings.spec_x = wp.x;
            g_settings.spec_y = wp.y;
        }

        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(4);
    }
};

inline SpectatorList g_spectators;
