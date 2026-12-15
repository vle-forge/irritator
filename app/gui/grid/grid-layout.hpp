// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#ifndef ORG_VLEPROJECT_IRRITATOR_APP_GRID_LAYOUT_2026
#define ORG_VLEPROJECT_IRRITATOR_APP_GRID_LAYOUT_2026

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>

namespace irt {

/**
 * The place of the cells of a grid component on the screen. The odd rows of a
 * hexagonal grid are shifted half a cell to the east and two rows overlap a
 * quarter of a cell, so that the pointy-top hexagons fit together.
 */
struct grid_layout {
    struct point {
        float x;
        float y;
    };

    struct cell {
        int row;
        int col;
    };

    point origin; ///< The top-left corner of the cell (0, 0).
    point size;   ///< The size of a cell: the box of a hexagon.
    point gap;    ///< The space between two cells.
    int   rows    = 0;
    int   cols    = 0;
    bool  hexagon = false;

    constexpr float step_x() const noexcept { return size.x + gap.x; }

    constexpr float step_y() const noexcept
    {
        return (hexagon ? size.y * 0.75f : size.y) + gap.y;
    }

    constexpr float shift(const int row) const noexcept
    {
        return hexagon and (row & 1) ? step_x() * 0.5f : 0.f;
    }

    constexpr point top_left(const int row, const int col) const noexcept
    {
        return { origin.x + static_cast<float>(col) * step_x() + shift(row),
                 origin.y + static_cast<float>(row) * step_y() };
    }

    /// The size of the whole grid.
    constexpr point extent() const noexcept
    {
        if (rows <= 0 or cols <= 0)
            return { 0.f, 0.f };

        const auto shifted = hexagon and rows > 1 ? step_x() * 0.5f : 0.f;

        return { static_cast<float>(cols - 1) * step_x() + size.x + shifted,
                 static_cast<float>(rows - 1) * step_y() + size.y };
    }

    /// The hexagon in the box of the cell, clockwise from its top.
    constexpr std::array<point, 6> hexagon_of(const int row,
                                              const int col) const noexcept
    {
        const auto p  = top_left(row, col);
        const auto cx = p.x + size.x * 0.5f;

        return { { { cx, p.y },
                   { p.x + size.x, p.y + size.y * 0.25f },
                   { p.x + size.x, p.y + size.y * 0.75f },
                   { cx, p.y + size.y },
                   { p.x, p.y + size.y * 0.75f },
                   { p.x, p.y + size.y * 0.25f } } };
    }

    /// @return The cell under @a p, nothing in a gap or outside the grid.
    std::optional<cell> cell_at(const point p) const noexcept
    {
        if (step_x() <= 0.f or step_y() <= 0.f)
            return std::nullopt;

        // Two rows of hexagons overlap: the point belongs to the nearest
        // center, the Voronoi cell of a hexagonal tiling.
        const auto last_row = static_cast<int>(
          std::floor((p.y - origin.y) / step_y()));

        std::optional<cell> found;
        auto                nearest = std::numeric_limits<float>::infinity();

        for (int row = hexagon ? last_row - 1 : last_row; row <= last_row;
             ++row) {
            if (row < 0 or row >= rows)
                continue;

            const auto col = static_cast<int>(
              std::floor((p.x - origin.x - shift(row)) / step_x()));
            if (col < 0 or col >= cols)
                continue;

            const auto tl = top_left(row, col);
            if (p.x < tl.x or p.x >= tl.x + size.x or p.y < tl.y or
                p.y >= tl.y + size.y)
                continue;

            const auto dx = p.x - (tl.x + size.x * 0.5f);
            const auto dy = p.y - (tl.y + size.y * 0.5f);
            if (const auto d = dx * dx + dy * dy; d < nearest) {
                nearest = d;
                found   = cell{ row, col };
            }
        }

        return found;
    }
};

/// The zoom and the place of the grid in its canvas.
struct grid_view {
    static constexpr float zoom_min = 0.01f;
    static constexpr float zoom_max = 10.f;

    float              zoom      = 1.f;
    grid_layout::point scrolling = { 0.f, 0.f }; ///< The grid origin.
    bool               fit_requested = true;

    /// Zooms by @a wheel notches around @a mouse, a point of the canvas: the
    /// point under the mouse stays in place. A @a fast zoom doubles the zoom
    /// per notch, as in the node editors.
    void zoom_around(const float              wheel,
                     const grid_layout::point mouse,
                     const bool               fast = false) noexcept
    {
        const auto old = zoom;
        zoom = std::clamp(zoom * std::pow(fast ? 2.f : 1.1f, wheel), zoom_min,
                          zoom_max);

        const auto ratio = zoom / old;
        scrolling.x      = mouse.x - (mouse.x - scrolling.x) * ratio;
        scrolling.y      = mouse.y - (mouse.y - scrolling.y) * ratio;
    }

    /// Centers a grid of @a extent at zoom 1 in a @a canvas, with a margin.
    void fit(const grid_layout::point canvas,
             const grid_layout::point extent) noexcept
    {
        fit_requested = false;
        if (extent.x <= 0.f or extent.y <= 0.f)
            return;

        zoom = std::clamp(std::min(canvas.x / extent.x, canvas.y / extent.y) *
                            0.9f,
                          zoom_min, zoom_max);
        scrolling = { (canvas.x - extent.x * zoom) * 0.5f,
                      (canvas.y - extent.y * zoom) * 0.5f };
    }
};

} // namespace irt

#endif
