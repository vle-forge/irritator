// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "grid-layout.hpp"

#include <boost/ut.hpp>

static irt::grid_layout make_layout(const bool hexagon) noexcept
{
    return irt::grid_layout{ .origin  = { 10.f, 20.f },
                             .size    = { 40.f, 40.f },
                             .gap     = { 4.f, 4.f },
                             .rows    = 4,
                             .cols    = 5,
                             .hexagon = hexagon };
}

static irt::grid_layout::point center(const irt::grid_layout& l,
                                      const int               row,
                                      const int               col) noexcept
{
    const auto p = l.top_left(row, col);
    return { p.x + l.size.x * 0.5f, p.y + l.size.y * 0.5f };
}

int main()
{
    using namespace boost::ut;

    "the center of every cell is in this cell"_test = [] {
        for (const auto hexagon : { false, true }) {
            const auto l = make_layout(hexagon);

            for (int row = 0; row < l.rows; ++row) {
                for (int col = 0; col < l.cols; ++col) {
                    const auto c = l.cell_at(center(l, row, col));
                    expect(fatal(c.has_value()));
                    expect(eq(c->row, row) and eq(c->col, col));
                }
            }
        }
    };

    "the gaps and the outside are in no cell"_test = [] {
        const auto l = make_layout(false);
        expect(not l.cell_at({ 10.f + 42.f, 30.f }).has_value());
        expect(not l.cell_at({ 0.f, 0.f }).has_value());
        expect(not l.cell_at({ 10.f + 5.f * 44.f, 30.f }).has_value());
    };

    "the odd rows of hexagons are shifted half a cell"_test = [] {
        const auto l = make_layout(true);
        expect(eq(l.top_left(1, 0).x - l.top_left(0, 0).x, 22.f));
        expect(eq(l.top_left(2, 0).x, l.top_left(0, 0).x));
        expect(eq(l.top_left(1, 0).y - l.top_left(0, 0).y, 34.f));

        // The bottom corner of the cell (0, 1) lies in the overlap of rows 0
        // and 1: it belongs to the nearest center.
        const auto h = l.hexagon_of(0, 1);
        const auto c = l.cell_at({ h[3].x, h[3].y - 1.f });
        expect(fatal(c.has_value()));
        expect(eq(c->row, 0) and eq(c->col, 1));

        // Between two hexagons of the row 0, below their sides: the row 1.
        const auto between = l.cell_at(
          { l.top_left(1, 0).x + 20.f, 20.f + 38.f });
        expect(fatal(between.has_value()));
        expect(eq(between->row, 1) and eq(between->col, 0));
    };
}
