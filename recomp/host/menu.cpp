// SPDX-License-Identifier: GPL-2.0-or-later
#include "menu.hpp"
#include "debug_objects.hpp"
#include "debug_warp.hpp"
#include "debug_flags.hpp"
#include "kernel.hpp"
#include "paths.hpp"
#include "platform_sdl.hpp"
#include "rondo_scenes.hpp"
#include "saves.hpp"
#include "settings.hpp"
#include "yakumo_video.hpp"
#include "gpu/vulkan_renderer.hpp"
#include "platform/utf8_path.hpp"

#include <SDL3/SDL.h>
#include "imgui.h"
#include "backends/imgui_impl_sdl3.h"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace aljibaxc {
namespace fs = std::filesystem;

namespace {
// What a folder dialog chose, handed over from SDL's callback (which may run
// on another thread) to the menu's loop.
struct DialogResult {
    std::mutex lock;
    bool pending = false;     // a dialog is open
    bool done = false;
    std::string path;         // empty: cancelled
    int action = 0;           // 1 import, 2 export
};
DialogResult g_dialog;

// Debug mode: the Flags tab (debug_flags.cpp). Each flag is a small button with its
// value; click to change it (0/1, or 0/1/2). Yellow: the game changed it in the last
// 10 seconds (hover for how long ago).
void flags_tab() {
    const std::vector<FlagGroupView> groups = debug_flags_view();
    if (groups.empty()) { ImGui::TextDisabled("No file in use."); return; }
    ImGui::TextDisabled("Click to change. Yellow: changed by the game in the last 10 s. Saved when the game saves.");
    ImGui::BeginChild("flags", ImVec2(0, 240));
    for (int g = 0; g < int(groups.size()); g++) {
        const FlagGroupView &v = groups[g];
        int set = 0;
        for (int x : v.values) set += x != 0;
        char head[96];
        std::snprintf(head, sizeof head, "%s  (%d of %zu set)###g%d", v.name, set, v.values.size(), g);
        const bool open = ImGui::CollapsingHeader(head, g == 3 ? ImGuiTreeNodeFlags_DefaultOpen : 0);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", v.help);
        if (!open) continue;
        for (int i = 0; i < int(v.values.size()); i++) {
            if (i % 8) ImGui::SameLine();
            const bool recent = v.changed_ago[i] < 600u;
            if (recent) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.75f, 0.6f, 0.1f, 1.0f));
            else if (v.values[i]) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.45f, 0.75f, 1.0f));
            else ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.25f, 0.25f, 0.28f, 1.0f));
            char b[32];
            std::snprintf(b, sizeof b, "%2d:%d##f%d_%d", i, v.values[i], g, i);
            if (ImGui::Button(b)) debug_flags_set(g, i, v.values[i] >= v.max_value ? 0 : v.values[i] + 1);
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) {
                if (v.changed_ago[i] == ~0u) ImGui::SetTooltip("%s %d = %d (not changed by the game since loading)", v.name, i, v.values[i]);
                else ImGui::SetTooltip("%s %d = %d, changed by the game %.1f s ago", v.name, i, v.values[i], double(v.changed_ago[i]) / 60.0);
            }
        }
    }
    ImGui::EndChild();
}

void SDLCALL on_folder(void *, const char *const *list, int) {
    std::lock_guard<std::mutex> guard(g_dialog.lock);
    g_dialog.path = (list && list[0]) ? list[0] : "";
    g_dialog.done = true;
}

const char *const kWindowModes[] = {"Windowed", "Borderless fullscreen", "Fullscreen"};
}  // namespace

struct SettingsMenu::Impl {
    YakumoVideo *video = nullptr;
    SdlPlatform *sdl = nullptr;
    aljibaxc::core::gpu::VulkanRenderer *renderer = nullptr;
    SDL_Window *window = nullptr;
    fs::path ms_dir;
    bool ready = false;
    ImGuiStyle base_style;
    float applied_scale = 0.0f;
    // Saves page
    std::vector<saves::SaveInfo> save_list;
    std::vector<std::string> save_status;
    bool open = false, quit = false;
    int select_tab = -1;   // a page to show first (ALJIBAXC_MENU_TAB=0..2, for previews)
    // Debug overlay
    bool overlay_shown = false;
    std::uint32_t selected = 0;     // the selected object's actor (or task when it has none)
    bool list_all = false;          // the list shows objects off screen too
    bool show_actors = true, show_2d = true, show_3d = true;   // what is labelled
    bool show_wide = false;         // draws as wide as the screen (backgrounds, fades)
    bool show_boxes = true;         // the game's hit boxes: attack (red) and hurt (blue)
    std::uint32_t selected_draw_key = 0;

    void draw_objects() {
        const std::vector<DebugObject> objs = debug_objects_snapshot();
        int gx = 0, gy = 0, gw = 0, gh = 0;
        const ImGuiIO &io = ImGui::GetIO();
        const float sx = io.DisplayFramebufferScale.x > 0 ? io.DisplayFramebufferScale.x : 1.0f;
        const float sy = io.DisplayFramebufferScale.y > 0 ? io.DisplayFramebufferScale.y : 1.0f;
        auto id_of = [](const DebugObject &o) { return o.actor ? o.actor : o.task; };
        const std::vector<DebugDraw> draws = debug_draws_snapshot();
        auto draw_key = [](const DebugDraw &d) { return (d.two_d ? 0x80000000u : 0u) | (std::uint32_t(d.id) << 20) | (d.texture & 0xFFFFFu); };
        if (renderer->game_rect(gx, gy, gw, gh)) {
            ImDrawList *dl = ImGui::GetForegroundDrawList();
            auto to_x = [&](float px) { return (float(gx) + px * float(gw) / 480.0f) / sx; };
            auto to_y = [&](float py) { return (float(gy) + py * float(gh) / 272.0f) / sy; };
            for (const DebugDraw &d : draws) {
                if (d.two_d ? !show_2d : !show_3d) continue;
                if (!show_wide && d.x1 - d.x0 >= 470.0f) continue;
                const bool sel = draw_key(d) == selected_draw_key;
                const ImU32 col = sel ? IM_COL32(255, 80, 80, 255) : d.two_d ? IM_COL32(80, 220, 255, 170) : IM_COL32(140, 255, 120, 170);
                const ImVec2 a(to_x(d.x0), to_y(d.y0)), b(to_x(d.x1), to_y(d.y1));
                dl->AddRect(a, b, col, 0.0f, 0, sel ? 2.0f : 1.0f);
                char label[48];
                if (d.two_d) std::snprintf(label, sizeof label, "S%d", d.id);
                else std::snprintf(label, sizeof label, "M%d w%d", d.id, d.world);
                dl->AddText(ImVec2(a.x + 2, a.y + 1), IM_COL32(0, 0, 0, 200), label);
                dl->AddText(ImVec2(a.x + 1, a.y), col | IM_COL32(0, 0, 0, 255), label);
            }
            if (show_boxes)
                for (const DebugBox &bx : debug_boxes_snapshot()) {
                    const ImU32 col = bx.attack ? IM_COL32(255, 60, 60, 255) : IM_COL32(70, 140, 255, 255);
                    ImVec2 q[4];
                    for (int k = 0; k < 4; k++) q[k] = ImVec2(to_x(bx.corner[k][0]), to_y(bx.corner[k][1]));
                    dl->AddQuadFilled(q[0], q[1], q[2], q[3], (col & 0x00FFFFFFu) | IM_COL32(0, 0, 0, 40));
                    dl->AddQuad(q[0], q[1], q[2], q[3], col, 1.5f);
                    if (bx.attack && bx.damage) {
                        char dmg[16]; std::snprintf(dmg, sizeof dmg, "%u", bx.damage);
                        dl->AddText(ImVec2(q[0].x + 2, q[0].y + 1), col, dmg);
                    }
                }
            for (const DebugObject &o : objs) {
                if (!show_actors || !o.on_screen) continue;
                const float x = (float(gx) + o.screen[0] * float(gw) / 480.0f) / sx;
                const float y = (float(gy) + o.screen[1] * float(gh) / 272.0f) / sy;
                const bool sel = id_of(o) == selected;
                const ImU32 col = sel ? IM_COL32(255, 80, 80, 255) : IM_COL32(255, 230, 60, 255);
                dl->AddLine(ImVec2(x - 6, y), ImVec2(x + 6, y), col, 2.0f);
                dl->AddLine(ImVec2(x, y - 6), ImVec2(x, y + 6), col, 2.0f);
                char label[64];
                std::snprintf(label, sizeof label, "%s %05X", o.name.empty() ? "?" : o.name.c_str(), unsigned(id_of(o) & 0xFFFFFu));
                dl->AddText(ImVec2(x + 7, y - ImGui::GetFontSize() - 1), IM_COL32(0, 0, 0, 200), label);
                dl->AddText(ImVec2(x + 6, y - ImGui::GetFontSize() - 2), col, label);
            }
        }
        ImGui::SetNextWindowPos(ImVec2(10, 10), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(520, 360), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowBgAlpha(0.75f);
        if (ImGui::Begin("Objects (F4 hides)")) {
            ImGui::Checkbox("Actors", &show_actors); ImGui::SameLine();
            ImGui::Checkbox("2D (S)", &show_2d); ImGui::SameLine();
            ImGui::Checkbox("3D (M)", &show_3d); ImGui::SameLine();
            ImGui::Checkbox("Backgrounds", &show_wide); ImGui::SameLine();
            ImGui::Checkbox("Hit boxes", &show_boxes); ImGui::SameLine();
            ImGui::Text("vblank %u", kernel().vcount());
            if (ImGui::BeginTabBar("tabs")) {
            if (ImGui::BeginTabItem("Actors")) {
            ImGui::Checkbox("Off screen too", &list_all);
            ImGui::SameLine();
            ImGui::Text("%zu objects", objs.size());
            if (ImGui::BeginTable("objs", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable, ImVec2(0, 200))) {
                ImGui::TableSetupColumn("Name"); ImGui::TableSetupColumn("Actor"); ImGui::TableSetupColumn("Task");
                ImGui::TableSetupColumn("Update"); ImGui::TableSetupColumn("Screen");
                ImGui::TableHeadersRow();
                for (const DebugObject &o : objs) {
                    if (!list_all && !o.on_screen) continue;
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    char row[48];
                    std::snprintf(row, sizeof row, "%s##%08X%08X", o.name.empty() ? "?" : o.name.c_str(), o.task, o.actor);
                    if (ImGui::Selectable(row, id_of(o) == selected, ImGuiSelectableFlags_SpanAllColumns)) selected = id_of(o);
                    ImGui::TableNextColumn(); ImGui::Text("%08X", o.actor);
                    ImGui::TableNextColumn(); ImGui::Text("%08X", o.task);
                    ImGui::TableNextColumn(); ImGui::Text("%06X", o.update);
                    ImGui::TableNextColumn();
                    if (o.on_screen) ImGui::Text("%.0f, %.0f", double(o.screen[0]), double(o.screen[1])); else ImGui::TextDisabled("-");
                }
                ImGui::EndTable();
            }
            for (const DebugObject &o : objs)
                if (id_of(o) == selected) {
                    ImGui::Separator();
                    ImGui::Text("%s  task %08X (type %06X, update %06X)", o.name.c_str(), o.task, o.vtable, o.update);
                    ImGui::Text("actor %08X  model %08X", o.actor, o.model);
                    ImGui::Text("world %.1f %.1f %.1f  screen %.1f %.1f", double(o.world[0]), double(o.world[1]), double(o.world[2]), double(o.screen[0]), double(o.screen[1]));
                    break;
                }
            ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Flags")) { flags_tab(); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Draws")) {
                ImGui::TextDisabled("S: 2D sprites, M: 3D models (w: world matrix place), in drawing order");
                if (ImGui::BeginTable("draws", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable, ImVec2(0, 220))) {
                    ImGui::TableSetupColumn("ID"); ImGui::TableSetupColumn("Texture"); ImGui::TableSetupColumn("World");
                    ImGui::TableSetupColumn("Prims"); ImGui::TableSetupColumn("Rect");
                    ImGui::TableHeadersRow();
                    for (const DebugDraw &d : draws) {
                        if (d.two_d ? !show_2d : !show_3d) continue;
                        if (!show_wide && d.x1 - d.x0 >= 470.0f) continue;
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        char row[32];
                        std::snprintf(row, sizeof row, "%c%d##d%08X", d.two_d ? 'S' : 'M', d.id, draw_key(d));
                        if (ImGui::Selectable(row, draw_key(d) == selected_draw_key, ImGuiSelectableFlags_SpanAllColumns)) selected_draw_key = draw_key(d);
                        ImGui::TableNextColumn(); ImGui::Text("%08X", d.texture);
                        ImGui::TableNextColumn(); if (d.world >= 0) ImGui::Text("%d", d.world); else ImGui::TextDisabled("-");
                        ImGui::TableNextColumn(); ImGui::Text("%u (%u v)", d.prims, d.vertices);
                        ImGui::TableNextColumn(); ImGui::Text("%.0f,%.0f %.0fx%.0f", double(d.x0), double(d.y0), double(d.x1 - d.x0), double(d.y1 - d.y0));
                    }
                    ImGui::EndTable();
                }
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
            }
        }
        ImGui::End();
    }

    void refresh_saves() { save_list = saves::list(ms_dir); }

    void scale_to_window() {
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window, &w, &h);
        const float scale = std::clamp(float(h) / 720.0f, 1.0f, 3.0f);
        if (std::abs(scale - applied_scale) < 0.01f) return;
        applied_scale = scale;
        ImGuiStyle &style = ImGui::GetStyle();
        style = base_style;
        style.ScaleAllSizes(scale);
        style.FontScaleDpi = scale;
    }

    void open_folder_dialog(int action) {
        {
            std::lock_guard<std::mutex> guard(g_dialog.lock);
            if (g_dialog.pending) return;
            g_dialog.pending = true; g_dialog.done = false; g_dialog.path.clear(); g_dialog.action = action;
        }
        SDL_ShowOpenFolderDialog(on_folder, nullptr, window, nullptr, false);
    }

    void poll_dialog() {
        std::string path; int action = 0;
        {
            std::lock_guard<std::mutex> guard(g_dialog.lock);
            if (!g_dialog.pending || !g_dialog.done) return;
            g_dialog.pending = false;
            path = g_dialog.path; action = g_dialog.action;
        }
        if (path.empty()) return;                              // cancelled
        const fs::path chosen = aljibaxc::core::path_from_utf8(path);
        saves::Result r = action == 1 ? saves::import_saves(chosen, ms_dir, app_dir() / "save-backups")
                                      : saves::export_saves(ms_dir, chosen);
        save_status = r.lines;
        if (action == 2 && r.ok) save_status.insert(save_status.begin(), "Exported to " + aljibaxc::core::path_to_utf8(r.location));
        for (const auto &l : save_status) std::fprintf(stderr, "[saves] %s\n", l.c_str());
        refresh_saves();
    }

    static void help(const char *text) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        ImGui::TextWrapped("%s", text);
        ImGui::PopStyleColor();
    }

    bool combo(const char *label, int &value, const char *const *items, int count) {
        int v = std::clamp(value, 0, count - 1);
        const bool changed = ImGui::Combo(label, &v, items, count);
        if (changed) value = v;
        return changed;
    }

    void page_display() {
        Settings &st = settings();
        ImGui::SeparatorText("Window");
        if (combo("Window mode", st.window_mode, kWindowModes, 3)) { sdl->apply_display_settings(); save_settings(); }
        ImGui::BeginDisabled(st.window_mode != 0);
        int scale = st.window_scale;
        if (ImGui::SliderInt("Window size", &scale, 0, 8, scale == 0 ? "screen" : "%dx")) { st.window_scale = scale; sdl->apply_display_settings(); save_settings(); }
        ImGui::EndDisabled();
        help("Alt+Enter switches between windowed and borderless fullscreen at any time.");

        ImGui::SeparatorText("Frame rate");
        int rate = st.framerate == 60 ? 1 : 0;
        if (ImGui::RadioButton("30 fps (original)", &rate, 0)) { st.framerate = 30; save_settings(); }
        ImGui::SameLine();
        if (ImGui::RadioButton("60 fps", &rate, 1)) { st.framerate = 60; save_settings(); }
        help("At 60 fps the game is drawn after both of its logic steps: every frame is the game's own, with "
             "characters' poses smoothed in between. F10 switches 30 / 60 in play.");
    }

    void page_graphics() {
        Settings &st = settings();
        ImGui::SeparatorText("Picture");
        static const char *const resolutions[] = {"The window's size (native)", "1x  480x272 (PSP)", "2x  960x544", "3x  1440x816",
                                                  "4x  1920x1088", "5x  2400x1360", "6x  2880x1632", "7x  3360x1904", "8x  3840x2176"};
        if (combo("Render resolution", st.gpu_res, resolutions, 9)) { video->apply_settings(); save_settings(); }
        static const char *const aspects[] = {"Original (black bars)", "Stretch to the window"};
        if (combo("Aspect ratio", st.aspect, aspects, 2)) { video->apply_settings(); save_settings(); }
        static const char *const screen[] = {"Sharp (nearest)", "Smooth (bilinear)"};
        if (combo("Scaling to the window", st.screen_filter, screen, 2)) { video->apply_settings(); save_settings(); }

        ImGui::SeparatorText("Textures");
        static const char *const upscale[] = {"As they are", "MMPX (smoothed pixel art)"};
        if (combo("2D textures", st.upscale_2d, upscale, 2)) { video->apply_settings(); save_settings(); }
        help("MMPX redraws sprites and other 2D textures at twice or four times their size, at render resolutions of 2x and above. "
             "F3 shows the performance overlay.");
        static const char *const tex3d[] = {"Original", "Sharp"};
        if (combo("3D textures", st.sharp_3d, tex3d, 2)) { video->apply_settings(); save_settings(); }
    }

    void page_saves() {
        ImGui::SeparatorText("Saves on this memory stick");
        if (save_list.empty()) {
            ImGui::TextUnformatted("No saves yet.");
        } else if (ImGui::BeginTable("saves", 3, ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Folder", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableSetupColumn("Save");
            ImGui::TableSetupColumn("Saved", ImGuiTableColumnFlags_WidthFixed);
            ImGui::TableHeadersRow();
            for (const auto &s : save_list) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::TextUnformatted(s.folder.c_str());
                ImGui::TableNextColumn(); ImGui::TextWrapped("%s%s%s", s.title.c_str(), s.detail.empty() ? "" : " - ", s.detail.c_str());
                ImGui::TableNextColumn(); ImGui::TextUnformatted(s.modified.c_str());
            }
            ImGui::EndTable();
        }
        bool busy;
        { std::lock_guard<std::mutex> guard(g_dialog.lock); busy = g_dialog.pending; }
        ImGui::BeginDisabled(busy);
        if (ImGui::Button("Import saves...")) open_folder_dialog(1);
        ImGui::SameLine();
        if (ImGui::Button("Export saves...")) open_folder_dialog(2);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Open the saves folder")) {
            std::error_code ec;
            fs::create_directories(saves::savedata_dir(ms_dir), ec);
            std::string where = aljibaxc::core::path_to_utf8(fs::absolute(saves::savedata_dir(ms_dir), ec));
            std::replace(where.begin(), where.end(), '\\', '/');
            const std::string url = (where.rfind("/", 0) == 0 ? "file://" : "file:///") + where;
            SDL_OpenURL(url.c_str());
        }
        if (busy) ImGui::TextUnformatted("Choose a folder in the dialog...");
        for (const auto &line : save_status) ImGui::TextWrapped("%s", line.c_str());
        help("Import takes a save folder (ULES00841, ULUS10277), a SAVEDATA folder or a whole memory stick: saves from a PSP, from PPSSPP "
             "or from the internet, encrypted or decrypted. A save it replaces is kept in save-backups next to the game. "
             "Import before loading a game (at the title screen), since the game reads its save when you load. "
             "Export makes a PSP folder that goes to a memory stick's root or into PPSSPP's memstick folder.");
    }

    void draw() {
        const ImGuiViewport *vp = ImGui::GetMainViewport();
        ImGui::GetBackgroundDrawList()->AddRectFilled(vp->Pos, ImVec2(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y),
                                                      IM_COL32(0, 0, 0, 110));   // the paused game, dimmed
        const ImVec2 size(std::min(vp->Size.x * 0.9f, 980.0f * applied_scale), vp->Size.y * 0.85f);
        ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(size, ImGuiCond_Always);
        ImGui::SetNextWindowBgAlpha(0.94f);
        ImGui::Begin("AljibaXC - Settings", nullptr,
                     ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);
        const float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 2.0f;
        if (ImGui::BeginTabBar("pages")) {
            const auto flag = [&](int tab) { return select_tab == tab ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None; };
            if (ImGui::BeginTabItem("Display", nullptr, flag(0))) { ImGui::BeginChild("p", ImVec2(0, -footer)); page_display(); ImGui::EndChild(); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Graphics", nullptr, flag(1))) { ImGui::BeginChild("p", ImVec2(0, -footer)); page_graphics(); ImGui::EndChild(); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Saves", nullptr, flag(2))) { ImGui::BeginChild("p", ImVec2(0, -footer)); page_saves(); ImGui::EndChild(); ImGui::EndTabItem(); }
            ImGui::EndTabBar();
            select_tab = -1;
        }
        ImGui::Separator();
        if (ImGui::Button("Resume")) open = false;
        ImGui::SameLine();
        if (ImGui::Button("Restore defaults")) ImGui::OpenPopup("Restore defaults?");
        ImGui::SameLine();
        if (ImGui::Button("Quit game")) ImGui::OpenPopup("Quit the game?");
        if (ImGui::BeginPopupModal("Restore defaults?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("Put every setting back to its default?");
            if (ImGui::Button("Restore")) {
                restore_default_settings();
                sdl->apply_display_settings();
                video->apply_settings();
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        if (ImGui::BeginPopupModal("Quit the game?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("Progress since your last save will be lost.");
            if (ImGui::Button("Quit")) { quit = true; open = false; ImGui::CloseCurrentPopup(); }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::End();
    }
};

SettingsMenu::SettingsMenu() : impl_(std::make_unique<Impl>()) {}
SettingsMenu::~SettingsMenu() { shutdown(); }

bool SettingsMenu::init(YakumoVideo &video, SdlPlatform &sdl, fs::path ms_dir) {
    Impl &m = *impl_;
    m.video = &video; m.sdl = &sdl; m.renderer = video.renderer(); m.window = video.window(); m.ms_dir = std::move(ms_dir);
    if (!m.renderer || !m.window) return false;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;                                   // nothing written next to the game
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    ImGui::StyleColorsDark();
    ImGuiStyle &style = ImGui::GetStyle();
    style.WindowRounding = 6.0f; style.FrameRounding = 4.0f; style.TabRounding = 4.0f; style.GrabRounding = 4.0f;
    style.WindowPadding = ImVec2(14, 12); style.FramePadding = ImVec2(8, 5); style.ItemSpacing = ImVec2(10, 8);
    style.FontSizeBase = 17.0f;
    style.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.35f, 0.05f, 0.08f, 1.0f);   // Castlevania red
    style.Colors[ImGuiCol_Tab] = ImVec4(0.30f, 0.06f, 0.09f, 0.86f);
    style.Colors[ImGuiCol_TabSelected] = ImVec4(0.55f, 0.10f, 0.14f, 1.0f);
    style.Colors[ImGuiCol_TabHovered] = ImVec4(0.70f, 0.16f, 0.20f, 1.0f);
    style.Colors[ImGuiCol_Button] = ImVec4(0.42f, 0.08f, 0.12f, 0.80f);
    style.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.62f, 0.14f, 0.18f, 1.0f);
    style.Colors[ImGuiCol_ButtonActive] = ImVec4(0.75f, 0.20f, 0.22f, 1.0f);
    style.Colors[ImGuiCol_Header] = ImVec4(0.42f, 0.08f, 0.12f, 0.60f);
    style.Colors[ImGuiCol_HeaderHovered] = ImVec4(0.62f, 0.14f, 0.18f, 0.80f);
    style.Colors[ImGuiCol_FrameBg] = ImVec4(0.20f, 0.12f, 0.13f, 1.0f);
    style.Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.32f, 0.16f, 0.18f, 1.0f);
    style.Colors[ImGuiCol_SliderGrab] = ImVec4(0.75f, 0.20f, 0.22f, 1.0f);
    style.Colors[ImGuiCol_CheckMark] = ImVec4(0.90f, 0.35f, 0.35f, 1.0f);
    style.Colors[ImGuiCol_NavCursor] = ImVec4(0.95f, 0.75f, 0.30f, 1.0f);
    m.base_style = style;
    // A system font reads better than ImGui's pixel font at large sizes.
#ifdef _WIN32
    for (const char *path : {"C:\\Windows\\Fonts\\segoeui.ttf", "C:\\Windows\\Fonts\\arial.ttf"}) {
        std::error_code ec;
        if (fs::exists(path, ec) && io.Fonts->AddFontFromFileTTF(path)) break;
    }
#endif
    if (!ImGui_ImplSDL3_InitForVulkan(m.window)) { ImGui::DestroyContext(); return false; }
    std::string error;
    if (!m.renderer->initialize_ui(error)) {
        std::fprintf(stderr, "[menu] interface unavailable: %s\n", error.c_str());
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        return false;
    }
    m.ready = true;
    std::fprintf(stderr, "[menu] settings overlay ready (its shortcuts - Esc, F1, Back+Start, Guide - only with ALJIBAXC_OVERLAY=1)\n");
    return true;
}

void SettingsMenu::overlay_frame(bool show) {
    Impl &m = *impl_;
    if (!m.ready) return;
    debug_objects_set_overlay(show);
    if (!show) {
        if (m.overlay_shown) m.renderer->set_ui_draw_data(nullptr);
        m.overlay_shown = false;
        return;
    }
    m.overlay_shown = true;
    m.scale_to_window();
    m.renderer->begin_ui_frame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    m.draw_objects();
    ImGui::Render();
    m.renderer->set_ui_draw_data(ImGui::GetDrawData());
}

// Debug mode, paused: the warp window (debug_warp.cpp). Stage (in Stage Select's
// order) and area, entrance 0; true when a warp was asked for.
// The stages' names as the game menu shows them (STAGE n), by the game's stage number
// (checked with the test harness: the record's stage set to each, the game menu read).
static const char *stage_name(int stage) {
    static const char *const names[] = {"0", "1", "2", "2'", "3", "3'", "4", "4'", "5", "5'", "6", "7", "8"};
    return stage >= 0 && stage < int(sizeof names / sizeof names[0]) ? names[stage] : "?";
}
// Paused, Rondo of Blood: its cutscenes, to play one (rondo_scenes.cpp). True when one was asked for.
static bool scene_window() {
    const std::vector<std::string> names = rondo_scene_names();
    if (names.empty()) return false;
    ImGui::SetNextWindowPos(ImVec2(8, ImGui::GetIO().DisplaySize.y - 8), ImGuiCond_Always, ImVec2(0, 1));
    ImGui::SetNextWindowBgAlpha(0.85f);
    ImGui::Begin("Cutscenes", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                           ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoCollapse);
    bool asked = false;
    for (int k = 0; k < int(names.size()); k++)
        if (ImGui::Button(names[std::size_t(k)].c_str(), ImVec2(200, 0))) { rondo_scene_request(k); asked = true; }
    if (const std::string status = rondo_scene_status(); !status.empty()) ImGui::TextUnformatted(status.c_str());
    ImGui::TextDisabled("Changes the stage reached in the save.");
    ImGui::End();
    return asked;
}

static bool warp_window() {
    static int stage = 1, area = 0;
    static bool keep_save = true;
    static std::string refused;
    const std::vector<WarpStage> stages = debug_warp_stages();
    if (stages.empty()) return false;
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(8, size.y - 8), ImGuiCond_Always, ImVec2(0, 1));
    ImGui::SetNextWindowBgAlpha(0.85f);
    ImGui::Begin("Warp", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                      ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoCollapse);
    const WarpStage *cur = nullptr;
    for (const WarpStage &w : stages) if (w.stage == stage) cur = &w;
    if (!cur) { cur = &stages.front(); stage = cur->stage; }
    char label[64];
    std::snprintf(label, sizeof label, "Stage %s", stage_name(cur->stage));
    ImGui::SetNextItemWidth(170);
    if (ImGui::BeginCombo("stage", label)) {
        for (const WarpStage &w : stages) {
            std::snprintf(label, sizeof label, "Stage %s  (areas %d-%d)", stage_name(w.stage), w.first_area, w.first_area + w.areas - 1);
            if (ImGui::Selectable(label, w.stage == stage)) { stage = w.stage; area = 0; }
        }
        ImGui::EndCombo();
    }
    if (area >= cur->areas) area = 0;
    std::snprintf(label, sizeof label, "%d of %d  (area %d)", area + 1, cur->areas, cur->first_area + area);
    ImGui::SetNextItemWidth(170);
    if (ImGui::BeginCombo("area", label)) {
        for (int a = 0; a < cur->areas; a++) {
            std::snprintf(label, sizeof label, "%d of %d  (area %d)", a + 1, cur->areas, cur->first_area + a);
            if (ImGui::Selectable(label, a == area)) area = a;
        }
        ImGui::EndCombo();
    }
    ImGui::Checkbox("keep save progress", &keep_save);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Stages reached and other progress go back to how they were once the warp is done.\n"
                          "The checkpoint becomes the new place either way.");
    const std::string why = debug_warp_unavailable();
    bool asked = false;
    ImGui::BeginDisabled(!why.empty());
    if (ImGui::Button("Go")) {
        refused = debug_warp_request(cur->first_area + area, keep_save);
        asked = refused.empty();
    }
    ImGui::EndDisabled();
    if (!why.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", why.c_str()); }
    if (!refused.empty()) ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "%s", refused.c_str());
    const std::string status = debug_warp_status();
    if (!status.empty()) ImGui::TextDisabled("last: %s", status.c_str());
    ImGui::End();
    return asked;
}

// Debug mode, paused: the player's sub-weapon (debug_warp.cpp), by the pickups' codes
// (Richter's checked with the test harness: each given, its HUD icon read; Maria's read
// from the pickups in a memory dump).
static void subweapon_window() {
    static const char *const richter_names[] = {"none", "Dagger", "Axe", "Holy Water", "Cross", "Bible", "Stop Watch", "Key"};
    static const char *const maria_names[] = {"none", "Cardinal", "Cat", "Turtle", "Dragon", "Musical Notes", "Egg"};
    static int chosen[2] = {6, 1};                         // Richter's, Maria's
    const bool maria = debug_subweapon_maria();
    const char *const *names = maria ? maria_names : richter_names;
    const int count = maria ? int(std::size(maria_names)) : int(std::size(richter_names));
    int &code = chosen[maria ? 1 : 0];
    static std::string refused;
    const std::string why = debug_subweapon_unavailable();
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(size.x - 8, size.y - 8), ImGuiCond_Always, ImVec2(1, 1));
    ImGui::SetNextWindowBgAlpha(0.85f);
    ImGui::Begin(maria ? "Sub-weapon (Maria)###subweapon" : "Sub-weapon (Richter)###subweapon", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                                      ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoCollapse);
    ImGui::SetNextItemWidth(140);
    if (ImGui::BeginCombo("weapon", names[code])) {
        for (int i = 0; i < count; i++)
            if (ImGui::Selectable(names[i], i == code)) code = i;
        ImGui::EndCombo();
    }
    ImGui::BeginDisabled(!why.empty());
    if (ImGui::Button("Give")) refused = debug_subweapon_give(code);
    ImGui::EndDisabled();
    if (!why.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", why.c_str()); }
    else {
        const int held = debug_subweapon_held();
        if (held >= 0 && held < count) { ImGui::SameLine(); ImGui::TextDisabled("held: %s", names[held]); }
    }
    if (!refused.empty()) ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.4f, 1.0f), "%s", refused.c_str());
    ImGui::End();
}

int SettingsMenu::debug_pause(const std::string &info, bool labels) {
    Impl &m = *impl_;
    if (!m.ready) return 0;
    const auto t0 = std::chrono::steady_clock::now();
    m.video->pause();
    debug_objects_set_overlay(labels);
    // F6 / Shift+F6 held: one step, then after kHoldDelay one every kHoldStep while
    // the key stays down (across calls: each step returns here for the next picture).
    using Clock = std::chrono::steady_clock;
    static Clock::time_point f6_down{}, f6_last{};
    constexpr auto kHoldDelay = std::chrono::milliseconds(350), kHoldStep = std::chrono::milliseconds(66);
    int result = -2;
    while (result == -2) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            ImGui_ImplSDL3_ProcessEvent(&e);
            m.video->handle_event(&e);
            m.sdl->device_event(&e);
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) result = -1;
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
                if (e.key.key == SDLK_F5) result = 0;
                else if (e.key.key == SDLK_F6) {
                    result = (e.key.mod & SDL_KMOD_SHIFT) ? 2 : 1;
                    f6_down = f6_last = Clock::now();
                }
                else if (e.key.key == SDLK_F4) labels = !labels;
            }
        }
        if (result == -2 && SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_F6]) {   // held
            const auto now = Clock::now();
            if (now - f6_down >= kHoldDelay && now - f6_last >= kHoldStep) {
                result = (SDL_GetModState() & SDL_KMOD_SHIFT) ? 2 : 1;
                f6_last = now;
            }
        }
        if (result != -2) break;
        if (SDL_GetWindowFlags(m.window) & SDL_WINDOW_MINIMIZED) { SDL_Delay(16); continue; }
        m.scale_to_window();
        m.renderer->begin_ui_frame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        if (labels) m.draw_objects();
        ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x * 0.5f, 8), ImGuiCond_Always, ImVec2(0.5f, 0));
        ImGui::SetNextWindowBgAlpha(0.8f);
        ImGui::Begin("##paused", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove |
                                                ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);
        ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "PAUSED  %s", info.c_str());
        ImGui::TextDisabled("F5 resume   F6 next picture   Shift+F6 next real frame (hold to repeat)   F4 labels");
        ImGui::End();
        if (warp_window()) result = 0;   // a warp was asked for: the game runs on to it
        if (scene_window()) result = 0;
        subweapon_window();
        ImGui::Render();
        m.renderer->set_ui_draw_data(ImGui::GetDrawData());
        const auto before = std::chrono::steady_clock::now();
        m.renderer->present_ui(true);
        const auto spent = std::chrono::steady_clock::now() - before;
        if (spent < std::chrono::milliseconds(4)) SDL_Delay(8);
    }
    m.renderer->set_ui_draw_data(nullptr);
    m.overlay_shown = false;
    const auto paused = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
    kernel().skip_real_time(std::uint64_t(paused));                // the game does not catch up the paused time
    m.video->pause();
    return result;
}

void SettingsMenu::process_event(const void *event) {
    if (impl_->ready && impl_->overlay_shown) ImGui_ImplSDL3_ProcessEvent(static_cast<const SDL_Event *>(event));
}

void SettingsMenu::shutdown() {
    Impl &m = *impl_;
    if (!m.ready) return;
    m.renderer->shutdown_ui();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    m.ready = false;
}

bool SettingsMenu::run() {
    Impl &m = *impl_;
    if (!m.ready) return true;
    const auto t0 = std::chrono::steady_clock::now();
    m.video->pause();
    m.open = true; m.quit = false;
    m.save_status.clear();
    m.refresh_saves();
    if (const char *tab = std::getenv("ALJIBAXC_MENU_TAB")) m.select_tab = std::atoi(tab);
    std::fprintf(stderr, "[menu] opened (game paused)\n");
    while (m.open) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            ImGui_ImplSDL3_ProcessEvent(&e);
            m.video->handle_event(&e);
            m.sdl->device_event(&e);
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) { m.quit = true; m.open = false; }
            const bool popup = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && !popup && (e.key.key == SDLK_ESCAPE || e.key.key == SDLK_F1)) m.open = false;
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT)) {
                settings().window_mode = settings().window_mode == 0 ? 1 : 0;
                save_settings();
                m.sdl->apply_display_settings();
            }
            if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && !popup &&
                (e.gbutton.button == SDL_GAMEPAD_BUTTON_GUIDE || e.gbutton.button == SDL_GAMEPAD_BUTTON_START)) m.open = false;
        }
        m.poll_dialog();
        if (SDL_GetWindowFlags(m.window) & SDL_WINDOW_MINIMIZED) { SDL_Delay(16); continue; }
        m.scale_to_window();
        m.renderer->begin_ui_frame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        m.draw();
        ImGui::Render();
        m.renderer->set_ui_draw_data(ImGui::GetDrawData());
        const auto before = std::chrono::steady_clock::now();
        m.renderer->present_ui(true);
        // Presents wait for the display; without V-Sync, keep to about 120 a second.
        const auto spent = std::chrono::steady_clock::now() - before;
        if (spent < std::chrono::milliseconds(4)) SDL_Delay(8);
    }
    m.renderer->set_ui_draw_data(nullptr);
    m.renderer->present_ui(true);                                // the game's picture again, without the menu
    save_settings();
    m.sdl->hold_until_released();
    const auto paused = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
    kernel().skip_real_time(std::uint64_t(paused));
    m.video->pause();
    std::fprintf(stderr, "[menu] closed after %.1f s%s\n", double(paused) / 1e6, m.quit ? " (quit)" : "");
    return !m.quit;
}
}  // namespace aljibaxc
