// Copyright (c) 2020 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "internal.hpp"

#include <imgui_internal.h>
#include <implot.h>

namespace irt {

bool FilterInput(const char*               hint,
                 small_string<64>&         filter,
                 const ImGuiInputTextFlags flags) noexcept
{
    auto typed = filter;
    if (not ImGui::InputTextWithHint("##filter", hint, typed.begin(),
                                     static_cast<size_t>(typed.capacity()),
                                     flags))
        return false;

    filter.assign(std::string_view(typed.c_str()));
    return true;
}

void HelpMarker(const char* desc) noexcept
{
    try {
        ImGui::TextDisabled("(?)");
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 35.0f);
            ImGui::TextUnformatted(desc);
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    } catch (const std::exception& /*e*/) {
    }
}

bool is_fit_key_pressed() noexcept
{
    return not ImGui::GetIO().WantTextInput and
           ImGui::IsKeyPressed(ImGuiKey_F, false);
}

ImPlotContext* create_implot_context() noexcept
{
    auto* previous = ImPlot::GetCurrentContext();
    auto* ctx      = ImPlot::CreateContext();

    ImPlot::SetCurrentContext(ctx);
    auto& map        = ImPlot::GetInputMap();
    map.Pan          = ImGuiMouseButton_Middle;
    map.Fit          = ImGuiMouseButton_Left;
    map.Select       = ImGuiMouseButton_Left;
    map.SelectCancel = ImGuiMouseButton_Right;
    map.Menu         = ImGuiMouseButton_Right;

    if (previous)
        ImPlot::SetCurrentContext(previous);

    return ctx;
}

// The plots do not nest: the plot under construction is the last begun.
static ImGuiID current_plot_id = 0;

bool begin_plot(const char* title, const ImVec2& size, const int flags) noexcept
{
    current_plot_id = ImGui::GetID(title);

    // The key is read inside the plot, the fit asked before the next one.
    auto* storage = ImGui::GetStateStorage();
    if (storage->GetBool(current_plot_id)) {
        storage->SetBool(current_plot_id, false);
        ImPlot::SetNextAxesToFit();
    }

    return ImPlot::BeginPlot(title, size, flags);
}

void end_plot() noexcept
{
    if (ImPlot::IsPlotHovered() and is_fit_key_pressed())
        ImGui::GetStateStorage()->SetBool(current_plot_id, true);

    ImPlot::EndPlot();
}

} // namespace irt

namespace ImGui {

bool CheckBoxTristate(const char* label, int* v_tristate) noexcept
{
    bool ret;
    if (*v_tristate == -1) {
        ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, true);
        bool b = false;
        ret    = ImGui::Checkbox(label, &b);
        if (ret)
            *v_tristate = 1;
        ImGui::PopItemFlag();
    } else {
        bool b = (*v_tristate != 0);
        ret    = ImGui::Checkbox(label, &b);
        if (ret)
            *v_tristate = (int)b;
    }
    return ret;
}

} // namespace ImGui
