// Copyright (c) 2023 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "application.hpp"

#include <irritator/helpers.hpp>
#include <irritator/modeling.hpp>

#include <algorithm>
#include <utility>

namespace irt {

void memory_observation_widget::show(memory_observer& mem,
                                     const project&   pj,
                                     const ImVec2&    size) noexcept
{
    ImGui::PushID(reinterpret_cast<void*>(&mem));

    if (ImGui::BeginChild("memory", size)) {
        mem.update(pj);

        const auto span = mem.get_values();

        if (span.size() == static_cast<sz>(mem.rows * mem.cols)) {
            ImPlot::PushColormap(mem.color_map);
            if (ImPlot::BeginPlot(mem.name.c_str(), ImVec2(-1, -1),
                                  ImPlotFlags_NoLegend |
                                    ImPlotFlags_NoMouseText |
                                    ImPlotFlags_Equal)) {
                ImPlot::SetupAxes(nullptr, nullptr,
                                  ImPlotAxisFlags_NoDecorations,
                                  ImPlotAxisFlags_NoDecorations);
                ImPlot::PlotHeatmap(mem.name.c_str(), span.data(), mem.rows,
                                    mem.cols, mem.scale_min, mem.scale_max,
                                    nullptr);
                ImPlot::EndPlot();
            }
            ImPlot::PopColormap();
        } else {
            ImGui::TextUnformatted("Starts the simulation to draw the memory.");
        }
    }

    ImGui::EndChild();
    ImGui::PopID();
}

/// The heatmap cannot skip a cell: the cells without observer are covered
/// with the neutral color, otherwise their zero takes a color of the range.
static void show_unobserved_cells(const grid_observer& grid) noexcept
{
    if (grid.rows <= 0 or grid.cols <= 0 or
        std::cmp_not_equal(grid.observers.size(), grid.rows * grid.cols))
        return;

    const auto rows    = static_cast<double>(grid.rows);
    const auto cols    = static_cast<double>(grid.cols);
    const auto neutral = ImGui::GetColorU32(ImGuiCol_TitleBg);
    auto*      draw    = ImPlot::GetPlotDrawList();

    ImPlot::PushPlotClipRect();
    for (sz i = 0, e = grid.observers.size(); i != e; ++i) {
        if (is_defined(grid.observers[i]))
            continue;

        // The heatmap draws the first row at the top.
        const auto r  = static_cast<double>(i % static_cast<sz>(grid.rows));
        const auto c  = static_cast<double>(i / static_cast<sz>(grid.rows));
        const auto p0 = ImPlot::PlotToPixels(c / cols, 1.0 - r / rows);
        const auto p1 = ImPlot::PlotToPixels((c + 1.0) / cols,
                                             1.0 - (r + 1.0) / rows);

        draw->AddRectFilled(ImVec2(std::min(p0.x, p1.x), std::min(p0.y, p1.y)),
                            ImVec2(std::max(p0.x, p1.x), std::max(p0.y, p1.y)),
                            neutral);
    }
    ImPlot::PopPlotClipRect();
}

void grid_observation_widget::show(grid_observer& grid,
                                   const project& pj,
                                   const ImVec2&  size) noexcept
{
    ImGui::PushID(reinterpret_cast<void*>(&grid));

    if (ImGui::BeginChild("grid")) {
        grid.update(pj);

        auto span = grid.get_values();

        if (not span.empty()) {
            ImPlot::PushColormap(grid.color_map);
            if (ImPlot::BeginPlot(grid.name.c_str(),
                                  size,
                                  ImPlotFlags_NoLegend |
                                    ImPlotFlags_NoMouseText)) {
                // ImPlot takes a null range as the range of the values: an
                // empty range keeps the colors of its minimum instead.
                auto [min, max] = grid.color_range();
                if (min == max)
                    max = min + 1.0;

                // The values follow grid_component::pos(): column by column.
                ImPlot::PlotHeatmap(
                  grid.name.c_str(), span.data(), grid.rows, grid.cols, min,
                  max, nullptr, ImPlotPoint(0, 0), ImPlotPoint(1, 1),
                  ImPlotSpec(ImPlotProp_Flags, ImPlotHeatmapFlags_ColMajor));

                show_unobserved_cells(grid);
                ImPlot::EndPlot();
            }
        }
    }

    ImGui::EndChild();
    ImGui::PopID();
}

} // namespace irt
