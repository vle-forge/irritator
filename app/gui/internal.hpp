// Copyright (c) 2020 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#ifndef ORG_VLEPROJECT_IRRITATOR_APP_INTERNAL_2020
#define ORG_VLEPROJECT_IRRITATOR_APP_INTERNAL_2020

#include <irritator/core.hpp>
#include <irritator/ext.hpp>
#include <irritator/format.hpp>
#include <irritator/io.hpp>

#include <imgui.h>

#include "grid/grid-layout.hpp"

struct ImPlotContext;

namespace irt {

constexpr static inline i32 simulation_task_number = 64;

constexpr inline float saturate(const float v) noexcept
{
    return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
}

constexpr inline u8 float_to_u8_sat(const float v) noexcept
{
    return static_cast<u8>(saturate(v) * 255.0f + 0.5f);
}

constexpr ImU32 to_ImU32(const std::span<const float, 4> in) noexcept
{
    ImU32 out = float_to_u8_sat(in[0]) << IM_COL32_R_SHIFT;
    out |= float_to_u8_sat(in[1]) << IM_COL32_G_SHIFT;
    out |= float_to_u8_sat(in[2]) << IM_COL32_B_SHIFT;
    out |= float_to_u8_sat(in[3]) << IM_COL32_A_SHIFT;

    return out;
}

constexpr ImVec4 to_ImVec4(const std::span<const float, 4> in) noexcept
{
    return ImVec4(in[0], in[1], in[2], in[3]);
}

//! Helper to display a little (?) mark which shows a tooltip when hovered.
//! In your own code you may want to display an actual icon if you are using
//! a merged icon fonts (see docs/FONTS.md)
void HelpMarker(const char* desc) noexcept;

/// The search field of a list, changed at each key.
bool FilterInput(const char*         hint,
                 small_string<64>&   filter,
                 ImGuiInputTextFlags flags = 0) noexcept;

/// The navigation shared by every canvas: node editors, grids and plots.
inline constexpr const char*
  canvas_navigation_help = "Middle button drag: moves the view. Wheel: zooms "
                           "at the mouse (Ctrl: "
                           "faster). F or double click on the background: fits "
                           "the view. Right "
                           "click: menu.";

/// The F key fits the hovered canvas, unless a text is typed.
bool is_fit_key_pressed() noexcept;

/// Creates an ImPlot context whose mouse follows the other canvases: the
/// middle button moves, a left drag zooms a box, a left double click fits and
/// a right click opens the menu.
ImPlotContext* create_implot_context() noexcept;

/// ImPlot::BeginPlot and ImPlot::EndPlot with the F key that fits the hovered
/// plot.
bool begin_plot(const char*   title,
                const ImVec2& size  = ImVec2(-1, 0),
                int           flags = 0) noexcept;
void end_plot() noexcept;

/// The navigation of a grid canvas, as in the node editors: the middle
/// button moves, the wheel zooms, F or a double click on the background fits
/// the grid of @a extent at zoom 1.
void update_grid_view(grid_view&               view,
                      const ImVec2             canvas_p0,
                      const ImVec2             canvas_size,
                      const grid_layout::point extent,
                      const bool               is_hovered,
                      const bool               is_active,
                      const bool               background_hovered) noexcept;

/// The background lines of a grid canvas, moving with the grid.
void draw_grid_background(ImDrawList&      draw_list,
                          const grid_view& view,
                          const ImVec2     canvas_p0,
                          const ImVec2     canvas_p1,
                          const ImU32      color) noexcept;

/// Draws a cell of a grid component, a hexagon for a hexagonal grid.
void draw_grid_cell(ImDrawList&        draw_list,
                    const grid_layout& layout,
                    int                row,
                    int                col,
                    ImU32              color) noexcept;

inline int portable_filename_dirname_callback(
  ImGuiInputTextCallbackData* data) noexcept
{
    ImWchar c = data->EventChar;

    if (data->BufTextLen <= 1 &&
        ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
         (c >= '0' && c <= '9') || c == '_'))
        return 0;

    return ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')
             ? 0
             : 1;
}

} // namespace irt

namespace ImGui {

//        static int tristate = -1;
//        ImGui::CheckBoxTristate("Tristate", &tristate);
//        if (ImGui::SmallButton("reset to -1"))
//            tristate = -1;
bool CheckBoxTristate(const char* label, int* v_tristate) noexcept;

template<typename RealType>
bool InputReal(const char*         label,
               RealType*           v,
               RealType            step      = irt::zero,
               RealType            step_fast = irt::zero,
               const char*         format    = "%.6f",
               ImGuiInputTextFlags flags     = 0)
{
    static_assert(std::is_same_v<RealType, float> ||
                  std::is_same_v<RealType, double>);

    if constexpr (std::is_same_v<RealType, float>) {
        return InputFloat(label, v, step, step_fast, format, flags);
    } else {
        return InputDouble(label, v, step, step_fast, format, flags);
    }
}

/// Edits a date or a duration as a double.
inline bool InputTime(const char*         label,
                      irt::time*          v,
                      const char*         format = "%.6f",
                      ImGuiInputTextFlags flags  = 0)
{
    auto value = irt::time_domain::to_real(*v);
    if (not InputDouble(label, &value, 0.0, 0.0, format, flags))
        return false;

    *v = irt::time_domain::from_real(value);
    return true;
}

template<std::size_t Length>
bool InputSmallString(const char*                label,
                      irt::small_string<Length>& string,
                      ImGuiInputTextFlags        flags     = 0,
                      ImGuiInputTextCallback     callback  = nullptr,
                      void*                      user_data = nullptr)
{
    irt::small_string<Length> internal = string;

    const auto ret = ImGui::InputText(label, internal.begin(),
                                      static_cast<size_t>(internal.capacity()),
                                      flags, callback, user_data);

    if (ret) {
        const auto internal_length = std::strlen(internal.c_str());

        string.resize_and_overwrite(internal_length,
                                    [&](char* buf, std::size_t n) noexcept {
                                        std::strncpy(buf, internal.c_str(), n);
                                        return n;
                                    });
    }

    return ret;
}

template<std::size_t Length>
bool InputFilteredString(const char*                label,
                         irt::small_string<Length>& string,
                         ImGuiInputTextFlags        flags = 0)
{
    irt::small_string<Length> internal = string;

    flags |= ImGuiInputTextFlags_CallbackCharFilter |
             ImGuiInputTextFlags_EnterReturnsTrue;

    const auto ret = ImGui::InputText(
      label, internal.begin(), static_cast<size_t>(internal.capacity()), flags,
      irt::portable_filename_dirname_callback, nullptr);

    if (ret) {
        const auto internal_length = std::strlen(internal.c_str());

        string.resize_and_overwrite(internal_length,
                                    [&](char* buf, std::size_t n) noexcept {
                                        std::strncpy(buf, internal.c_str(), n);
                                        return n;
                                    });
    }

    return ret;
}

inline bool InputFilename(const char*         label,
                          irt::file_path_str& filename,
                          irt::file_type      type) noexcept
{
    ImGuiInputTextFlags flags = ImGuiInputTextFlags_CallbackCharFilter |
                                ImGuiInputTextFlags_EnterReturnsTrue;

    constexpr auto capacity = irt::file_path_str::capacity();
    auto           buffer   = irt::small_string<capacity>{};

    if (not ImGui::InputText(label, buffer.data(), buffer.capacity(), flags,
                             irt::portable_filename_dirname_callback, nullptr))
        return false;

    const auto buffer_len = std::strlen(buffer.c_str());
    if (buffer_len == 0 or buffer_len > irt::file_path_str::capacity())
        return false;

    irt::path internal(std::string_view{ std::data(buffer), buffer_len });

    internal.resize_and_overwrite(buffer_len,
                                  [&](char* buf, std::size_t n) noexcept {
                                      std::strncpy(buf, buffer.c_str(), n);
                                      return n;
                                  });

    const auto ext = internal.has_extension();
    if (ext != type)
        internal.replace_extension(type);

    if (internal.size() > filename.capacity())
        return false;

    filename = internal.sv();

    return true;
}

inline bool InputDirname(const char*              label,
                         irt::directory_path_str& dirname) noexcept
{
    ImGuiInputTextFlags flags = ImGuiInputTextFlags_CallbackCharFilter |
                                ImGuiInputTextFlags_EnterReturnsTrue;

    constexpr auto capacity = irt::directory_path_str::capacity();
    auto           buffer   = irt::small_string<capacity>{};

    if (not ImGui::InputText(label, buffer.data(), buffer.capacity(), flags,
                             irt::portable_filename_dirname_callback, nullptr))
        return false;

    const auto buffer_len = std::strlen(buffer.c_str());
    if (buffer_len == 0 or buffer_len > irt::directory_path_str::capacity())
        return false;

    irt::path internal(std::string_view{ std::data(buffer), buffer_len });

    internal.resize_and_overwrite(buffer_len,
                                  [&](char* buf, std::size_t n) noexcept {
                                      std::strncpy(buf, buffer.c_str(), n);
                                      return n;
                                  });

    if (internal.size() > dirname.capacity())
        return false;

    dirname = internal.sv();

    return true;
}

template<std::size_t Length>
bool InputSmallStringMultiline(const char*                label,
                               irt::small_string<Length>& string,
                               const ImVec2&              size  = ImVec2(0, 0),
                               ImGuiInputTextFlags        flags = 0,
                               ImGuiInputTextCallback     callback  = nullptr,
                               void*                      user_data = nullptr)
{
    auto buffer = string;

    if (not ImGui::InputTextMultiline(label, buffer.data(), buffer.capacity(),
                                      size, flags, callback, user_data))
        return false;

    string.resize_and_overwrite(std::strlen(buffer.c_str()),
                                [&](char* buf, std::size_t n) noexcept {
                                    std::strncpy(buf, buffer.c_str(), n);
                                    return n;
                                });

    return true;
}

template<typename... Args>
inline void TextFormat(fmt::format_string<Args...> fmt_str,
                       Args&&... args) noexcept
{
    thread_local ::irt::small_string<255> buffer;
    format(buffer, fmt_str, std::forward<Args>(args)...);

    ImGui::TextUnformatted(buffer.c_str());
}

template<typename... Args>
void TextFormatDisabled(fmt::format_string<Args...> fmt_str,
                        Args&&... args) noexcept
{
    thread_local ::irt::small_string<255> buffer;

    format(buffer, fmt_str, std::forward<Args>(args)...);

    ImGui::PushStyleColor(ImGuiCol_Text,
                          ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::TextUnformatted(buffer.c_str());
    ImGui::PopStyleColor();
}

template<typename... Args>
inline void LabelFormat(const char*                 label,
                        fmt::format_string<Args...> fmt_str,
                        Args&&... args) noexcept
{
    thread_local ::irt::small_string<255> buffer;

    format(buffer, fmt_str, std::forward<Args>(args)...);

    ImGui::LabelText(label, "%s", buffer.c_str());
}

inline auto SelectableWithHint(const char*          label,
                               const char*          hint,
                               bool*                p_selected,
                               ImGuiSelectableFlags flags = 0,
                               const ImVec2& size_arg = ImVec2(0, 0)) noexcept
  -> bool
{
    ::irt::debug::ensure(label);
    ::irt::debug::ensure(hint);

    bool ret = ImGui::Selectable(label, p_selected, flags, size_arg);

    ImGui::SameLine();

    const auto avail =
      ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(hint).x;
    const auto max_avail = std::max(0.f, avail);
    const auto pos       = ImGui::GetCursorPosX() + max_avail;

    ImGui::SetCursorPosX(pos);
    ImGui::TextDisabled("%s", hint);

    return ret;
}

inline auto TreeNodeExSelectableWithHint(const char*        label,
                                         const char*        hint,
                                         bool*              p_selected,
                                         ImGuiTreeNodeFlags flags = 0) noexcept
  -> bool
{
    ::irt::debug::ensure(label);
    ::irt::debug::ensure(hint);

    if (*p_selected)
        flags |= ImGuiTreeNodeFlags_Selected;

    bool ret = ImGui::TreeNodeEx(label, flags);

    if (ImGui::IsItemClicked())
        *p_selected = !*p_selected;

    ImGui::SameLine();

    const auto avail =
      ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(hint).x;
    const auto max_avail = std::max(0.f, avail);
    const auto pos       = ImGui::GetCursorPosX() + max_avail;

    ImGui::SetCursorPosX(pos);
    ImGui::TextDisabled("%s", hint);

    return ret;
}

inline auto ComputeButtonSize(int button_number) noexcept -> ImVec2
{
    const auto button        = button_number <= 1 ? 1 : button_number;
    const auto content_width = ImGui::GetContentRegionAvail().x;
    const auto item_spacing  = ImGui::GetStyle().ItemSpacing.x;
    const auto nb_space      = static_cast<float>(button) - 1.f;
    const auto button_width =
      (content_width - (nb_space * item_spacing)) / static_cast<float>(button);

    return ImVec2(button_width, 0.f);
}

inline auto DragFraction(const char* label, irt::fraction* f) noexcept
{
    int vec[2] = { f->numerator(), f->denominator() };

    if (ImGui::DragScalarN(label, ImGuiDataType_S32, &vec[0], 2)) {
        if (vec[0] > 0 and vec[1] > 0) {
            *f = irt::fraction{ vec[0], vec[1] };
            return true;
        }
    }

    return false;
}

} // namespace ImGui

#endif
