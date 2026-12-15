// Copyright (c) 2023 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "application.hpp"
#include "grid/grid-layout.hpp"
#include "implot_internal.h"
#include "internal.hpp"

#include <irritator/helpers.hpp>
#include <irritator/modeling.hpp>

#include <algorithm>
#include <array>
#include <span>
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
            if (begin_plot(mem.name.c_str(), ImVec2(-1, -1),
                           ImPlotFlags_NoLegend | ImPlotFlags_NoMouseText |
                             ImPlotFlags_Equal)) {
                ImPlot::SetupAxes(nullptr, nullptr,
                                  ImPlotAxisFlags_NoDecorations,
                                  ImPlotAxisFlags_NoDecorations);
                ImPlot::PlotHeatmap(mem.name.c_str(), span.data(), mem.rows,
                                    mem.cols, mem.scale_min, mem.scale_max,
                                    nullptr);
                end_plot();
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

/// A regular hexagon of width 1 in plot units, the cell (0, 0) at the top.
static grid_layout make_hexagon_plot_layout(const grid_observer& grid) noexcept
{
    constexpr float height = 1.1547005f; // 2 / sqrt(3)

    const grid_layout l{ .origin  = { 0.f, 0.f },
                         .size    = { 1.f, height },
                         .gap     = { 0.f, 0.f },
                         .rows    = grid.rows,
                         .cols    = grid.cols,
                         .hexagon = true };

    return l;
}

/// ImPlot has no hexagonal heatmap: the cells are drawn in the plot with the
/// colors of the current colormap.
static void show_hexagon_cells(const grid_observer&  grid,
                               std::span<const real> values,
                               const real            min,
                               const real            max) noexcept
{
    const auto l      = make_hexagon_plot_layout(grid);
    const auto height = static_cast<double>(l.step_y()) * grid.rows +
                        static_cast<double>(l.size.y - l.step_y());

    const auto right = static_cast<double>(grid.cols) + 0.6;
    ImPlot::SetupAxesLimits(-0.1, right, -0.1, height + 0.1, ImPlotCond_Once);
    ImPlot::SetupFinish();

    // The hexagons are no plot item: the fit asked by F or a double click
    // needs the corners of the grid.
    if (ImPlot::FitThisFrame()) {
        ImPlot::FitPoint(ImPlotPoint(-0.1, -0.1));
        ImPlot::FitPoint(ImPlotPoint(right, height + 0.1));
    }

    const auto neutral = ImGui::GetColorU32(ImGuiCol_TitleBg);
    auto*      draw    = ImPlot::GetPlotDrawList();

    ImPlot::PushPlotClipRect();
    for (int col = 0; col < grid.cols; ++col) {
        for (int row = 0; row < grid.rows; ++row) {
            // The values follow grid_component::pos(): column by column.
            const auto i = static_cast<sz>(col) * static_cast<sz>(grid.rows) +
                           static_cast<sz>(row);

            const auto color = is_defined(grid.observers[i])
                                 ? ImGui::GetColorU32(ImPlot::SampleColormap(
                                     static_cast<float>(std::clamp(
                                       (values[i] - min) / (max - min), real(0),
                                       real(1)))))
                                 : neutral;

            // The first row is at the top of the plot.
            std::array<ImVec2, 6> points;
            const auto            hexagon = l.hexagon_of(row, col);
            for (std::size_t k = 0; k < points.size(); ++k)
                points[k] = ImPlot::PlotToPixels(hexagon[k].x,
                                                 height - hexagon[k].y);

            draw->AddConvexPolyFilled(points.data(),
                                      static_cast<int>(points.size()), color);
        }
    }
    ImPlot::PopPlotClipRect();
}

void grid_observation_widget::show(grid_observer& grid,
                                   const project& pj,
                                   const ImVec2&  size) noexcept
{
    ImGui::PushID(reinterpret_cast<void*>(&grid));

    if (ImGui::BeginChild("grid", size)) {
        grid.update(pj);

        auto span = grid.get_values();

        if (not span.empty()) {
            ImPlot::PushColormap(grid.color_map);
            if (begin_plot(
                  grid.name.c_str(), ImVec2(-1, -1),
                  ImPlotFlags_NoLegend | ImPlotFlags_NoMouseText |
                    (grid.hexagon ? ImPlotFlags_Equal : ImPlotFlags_None))) {
                // ImPlot takes a null range as the range of the values: an
                // empty range keeps the colors of its minimum instead.
                auto [min, max] = grid.color_range();
                if (min == max)
                    max = min + 1.0;

                if (grid.hexagon and
                    std::cmp_equal(span.size(), grid.rows * grid.cols) and
                    std::cmp_equal(grid.observers.size(), span.size())) {
                    show_hexagon_cells(grid, span, min, max);
                } else {
                    // The values follow grid_component::pos(): column by
                    // column.
                    ImPlot::PlotHeatmap(
                      grid.name.c_str(), span.data(), grid.rows, grid.cols, min,
                      max, nullptr, ImPlotPoint(0, 0), ImPlotPoint(1, 1),
                      ImPlotSpec(ImPlotProp_Flags,
                                 ImPlotHeatmapFlags_ColMajor));

                    show_unobserved_cells(grid);
                }
                end_plot();
            }
        }
    }

    ImGui::EndChild();
    ImGui::PopID();
}

} // namespace irt
