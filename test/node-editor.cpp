// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "node-editor.hpp"
#include "node-editor-geometry.hpp"
#include "projection-3d.hpp"

#include <boost/ut.hpp>

#include <imgui.h>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <optional>
#include <span>
#include <string_view>

struct v2 {
    float x = 0.f;
    float y = 0.f;
};

using rect_v2   = irt::node_editor::rect<v2>;
using camera_v2 = irt::node_editor::camera<v2>;

/// A grid of nodes, each linked to its right, bottom and bottom-right
/// neighbours, as the cells of a leaf with their ports.
struct bench_graph {
    struct link {
        irt::u32 out_node;
        irt::u32 out_port;
        irt::u32 in_node;
        irt::u32 in_port;
    };

    irt::vector<ImVec2> positions;
    irt::vector<link>   links;

    explicit bench_graph(const irt::u32 n) noexcept
    {
        const auto columns = static_cast<irt::u32>(
          std::ceil(std::sqrt(static_cast<double>(n))));

        positions.reserve(n);
        for (irt::u32 i = 0; i != n; ++i)
            positions.emplace_back(static_cast<float>(i % columns) * 300.f,
                                   static_cast<float>(i / columns) * 200.f);

        links.reserve(3u * n);
        for (irt::u32 i = 0; i != n; ++i) {
            if ((i + 1u) % columns != 0u and i + 1u < n)
                links.push_back(link{ i, 0u, i + 1u, 0u });
            if (i + columns < n)
                links.push_back(link{ i, 1u, i + columns, 1u });
            if ((i + 1u) % columns != 0u and i + columns + 1u < n)
                links.push_back(link{ i, 0u, i + columns + 1u, 2u });
        }
    }

    irt::u32 node_count() const noexcept
    {
        return static_cast<irt::u32>(positions.size());
    }

    ImVec2& position(const irt::u32 node) noexcept { return positions[node]; }

    std::string_view title(const irt::u32 /*node*/) const noexcept
    {
        return "qss3_integrator";
    }

    irt::u32 input_count(const irt::u32 /*node*/) const noexcept { return 3u; }
    irt::u32 output_count(const irt::u32 /*node*/) const noexcept { return 2u; }

    std::string_view input_name(const irt::u32 /*node*/,
                                const irt::u32 /*port*/) const noexcept
    {
        return "x";
    }

    std::string_view output_name(const irt::u32 /*node*/,
                                 const irt::u32 /*port*/) const noexcept
    {
        return "y";
    }

    void content(const irt::u32 /*node*/) const noexcept {}

    irt::u32 link_count() const noexcept
    {
        return static_cast<irt::u32>(links.size());
    }

    template<typename Fn>
    void for_each_link(Fn&& fn) const noexcept
    {
        for (const auto& l : links)
            fn(l.out_node, l.out_port, l.in_node, l.in_port);
    }
};

/// Two compact nodes far apart and their straight link.
struct two_nodes {
    ImVec2 positions[2] = { ImVec2(0.f, 0.f), ImVec2(1000.f, 0.f) };

    irt::u32 node_count() const noexcept { return 2u; }
    ImVec2&  position(const irt::u32 node) noexcept { return positions[node]; }
    std::optional<float> compact_size(const irt::u32 /*node*/) const noexcept
    {
        return 10.f;
    }
    std::string_view title(const irt::u32 /*node*/) const noexcept
    {
        return "n";
    }
    irt::u32 input_count(const irt::u32 /*node*/) const noexcept { return 0u; }
    irt::u32 output_count(const irt::u32 /*node*/) const noexcept { return 0u; }
    std::string_view input_name(const irt::u32 /*node*/,
                                const irt::u32 /*port*/) const noexcept
    {
        return {};
    }
    std::string_view output_name(const irt::u32 /*node*/,
                                 const irt::u32 /*port*/) const noexcept
    {
        return {};
    }
    void     content(const irt::u32 /*node*/) const noexcept {}
    irt::u32 link_count() const noexcept { return 1u; }

    template<typename Fn>
    void for_each_link(Fn&& fn) const noexcept
    {
        fn(0u, 0u, 1u, 0u);
    }
};

struct frame_result {
    double milliseconds = 0.0;
    int    vertices     = 0;
};

/// One frame of ImGui without a window: the time until the draw lists are
/// ready for the GPU.
static frame_result draw_frame(irt::node_editor::editor& ed,
                               bench_graph&              g) noexcept
{
    auto& io     = ImGui::GetIO();
    io.DeltaTime = 1.f / 60.f;

    const auto start = std::chrono::steady_clock::now();
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.f, 0.f));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("bench", nullptr, ImGuiWindowFlags_NoDecoration);
    (void)ed.show("graph", g);
    ImGui::End();
    ImGui::Render();
    const auto end = std::chrono::steady_clock::now();

    return { std::chrono::duration<double, std::milli>(end - start).count(),
             ImGui::GetDrawData()->TotalVtxCount };
}

int main()
{
    using namespace boost::ut;
    using namespace irt::node_editor;

    "geometry: rectangles"_test = [] {
        const auto a = make_rect(v2{ 10.f, 10.f }, v2{ 0.f, 0.f });
        expect(eq(a.min.x, 0.f) and eq(a.max.y, 10.f));

        expect(contains(a, v2{ 5.f, 5.f }));
        expect(not contains(a, v2{ 11.f, 5.f }));

        expect(overlaps(a, rect_v2{ v2{ 9.f, 9.f }, v2{ 20.f, 20.f } }));
        expect(not overlaps(a, rect_v2{ v2{ 11.f, 0.f }, v2{ 20.f, 5.f } }));
    };

    "geometry: the link bezier"_test = [] {
        const auto b = make_link_bezier(v2{ 0.f, 0.f }, v2{ 100.f, 50.f },
                                        25.f);

        expect(eq(point_at(b, 0.f).x, 0.f));
        expect(eq(point_at(b, 1.f).x, 100.f) and eq(point_at(b, 1.f).y, 50.f));

        // The tangents leave and enter the nodes horizontally.
        expect(eq(b.p1.y, 0.f) and eq(b.p2.y, 50.f));

        const auto box = bounds(b);
        for (auto i = 0; i <= 10; ++i)
            expect(contains(box, point_at(b, static_cast<float>(i) / 10.f)));

        expect(lt(distance_to(b, point_at(b, 0.5f)), 0.5f));
        expect(gt(distance_to(b, v2{ 0.f, 100.f }), 40.f));
    };

    "geometry: the segment distance"_test = [] {
        expect(
          eq(distance_to_segment(v2{ 5.f, 3.f }, v2{}, v2{ 10.f, 0.f }), 3.f));
        expect(
          eq(distance_to_segment(v2{ -4.f, 3.f }, v2{}, v2{ 10.f, 0.f }), 5.f));
        expect(eq(distance_to_segment(v2{ 3.f, 4.f }, v2{}, v2{}), 5.f));
    };

    "geometry: the camera"_test = [] {
        auto cam = camera_v2{ .scrolling = v2{ 20.f, 10.f }, .zoom = 0.5f };
        const auto origin = v2{ 100.f, 100.f };

        const auto s = cam.to_screen(origin, v2{ 40.f, 40.f });
        expect(eq(s.x, 140.f) and eq(s.y, 130.f));

        const auto w = cam.to_world(origin, s);
        expect(eq(w.x, 40.f) and eq(w.y, 40.f));

        // The world point under the mouse stays under it while zooming.
        const auto mouse  = v2{ 250.f, 180.f };
        const auto before = cam.to_world(origin, mouse);
        cam.zoom_at(origin, mouse, 1.f);
        const auto after = cam.to_world(origin, mouse);

        expect(eq(cam.zoom, 1.f));
        expect(lt(std::abs(before.x - after.x), 1e-4f));
        expect(lt(std::abs(before.y - after.y), 1e-4f));
    };
    "layout: the separated values"_test = [] {
        expect(eq(count_separated(std::span<const float>{}, 1.f), 0u));

        const std::array<float, 7> values{
            0.f, 0.5f, 0.9f, 1.f, 1.2f, 5.f, 5.5f
        };
        // Kept: 0, 1 (1 - 0 >= 1), 5.
        expect(eq(count_separated(values, 1.f), 3u));
        expect(eq(count_separated(values, 0.f), 7u));
        expect(eq(count_separated(values, 10.f), 1u));
    };

    "layout: the grid"_test = [] {
        expect(eq(grid_columns(0u), 1u));
        expect(eq(grid_columns(1u), 1u));
        expect(eq(grid_columns(4u), 2u));
        expect(eq(grid_columns(5u), 3u));

        const auto p = grid_position(4u, 3u, v2{ 10.f, 20.f });
        expect(eq(p.x, 10.f) and eq(p.y, 20.f));
    };

    "layout: two linked nodes reach the ideal distance"_test = [] {
        std::array<v2, 2> centers{ v2{ 0.f, 0.f }, v2{ 1000.f, 0.f } };
        std::array<v2, 2> moves{};
        const auto        edges = [](auto&& fn) { fn(0u, 1u); };

        for (int i = 0; i < 200; ++i)
            force_directed_step(std::span<v2>(centers), std::span<v2>(moves),
                                edges, 100.f, 50.f * (1.f - i / 200.f));

        const auto d = std::abs(centers[1].x - centers[0].x);
        expect(lt(std::abs(d - 100.f), 1.f)) << d;
    };

    "layout: superposed nodes are separated"_test = [] {
        std::array<v2, 3> centers{};
        std::array<v2, 3> moves{};
        const auto        edges = [](auto&& /*fn*/) {};

        for (int i = 0; i < 50; ++i)
            force_directed_step(std::span<v2>(centers), std::span<v2>(moves),
                                edges, 100.f, 10.f);

        for (std::size_t a = 0; a < 3; ++a)
            for (std::size_t b = a + 1; b < 3; ++b) {
                const auto dx = centers[a].x - centers[b].x;
                const auto dy = centers[a].y - centers[b].y;
                expect(gt(std::sqrt(dx * dx + dy * dy), 50.f));
            }
    };

    "editor: the cost of a frame"_test = [] {
        // IRT_NODE_EDITOR_NODES=1250000 measures a leaf of 12 mm2.
        auto n = 20000u;
        if (const auto* env = std::getenv("IRT_NODE_EDITOR_NODES"))
            n = static_cast<irt::u32>(std::strtoul(env, nullptr, 10));

        IMGUI_CHECKVERSION();
        auto* ctx      = ImGui::CreateContext();
        auto& io       = ImGui::GetIO();
        io.IniFilename = nullptr;
        // On Apple, ImGui swaps Ctrl and Cmd: the test sends the Ctrl of the
        // other systems.
        io.ConfigMacOSXBehaviors = false;
        io.DisplaySize = ImVec2(1920.f, 1080.f);
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures |
                           ImGuiBackendFlags_RendererHasVtxOffset;
        io.Fonts->AddFontDefault();

        bench_graph              g(n);
        irt::node_editor::editor ed;
        ed.read_only = true;
        ed.min_zoom  = 0.001f;

        const auto all          = draw_frame(ed, g);
        const auto again        = draw_frame(ed, g);
        const auto again_hidden = ed.links_hidden();
        ed.look_at(g.positions[n / 2u], 1.f);
        const auto zoomed = draw_frame(ed, g);
        expect(not ed.links_hidden());

        std::printf("node editor, %u nodes, %zu links: all %.1f ms then %.1f "
                    "ms (%d vertices), zoom 1 %.1f ms (%d vertices)\n",
                    n, static_cast<std::size_t>(g.links.size()),
                    all.milliseconds, again.milliseconds, again.vertices,
                    zoomed.milliseconds, zoomed.vertices);

        // The whole graph: one rectangle by pixel cell at most and no link.
        expect(gt(again.vertices, 0));
        expect(lt(again.vertices, 4 * 641 * 361 + 50000)) << again.vertices;
        expect(n < 20000u or again_hidden);

        // The fit shows the whole graph, even under the smallest zoom.
        {
            irt::node_editor::editor fit;
            fit.min_zoom = 0.5f;
            (void)draw_frame(fit, g);
            const auto top_left     = fit.to_world(ImVec2(0.f, 0.f));
            const auto bottom_right = fit.to_world(io.DisplaySize);
            expect(le(top_left.x, 0.f) and le(top_left.y, 0.f));
            expect(ge(bottom_right.x, g.positions[n - 1u].x));
            expect(ge(bottom_right.y, g.positions[n - 1u].y));
        }

        // The wheel over the canvas zooms without scrolling the window.
        {
            irt::node_editor::editor zoom;
            zoom.min_zoom = 0.5f;
            auto scroll   = -1.f;

            const auto frame = [&]() noexcept {
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(0.f, 0.f));
                ImGui::SetNextWindowSize(io.DisplaySize);
                ImGui::Begin("scrolled", nullptr,
                             ImGuiWindowFlags_NoDecoration);
                if (ImGui::BeginChild("canvas", ImVec2(0.f, 600.f)))
                    (void)zoom.show("graph", g);
                ImGui::EndChild();
                ImGui::Dummy(ImVec2(10.f, 5000.f));
                scroll = ImGui::GetScrollY();
                ImGui::End();
                ImGui::Render();
            };

            // Zoomed in first: the wheel down then zooms out and would
            // scroll the window down.
            io.AddMousePosEvent(400.f, 300.f);
            frame();
            frame();
            io.AddMouseWheelEvent(0.f, 1.f);
            frame();
            frame();
            const auto before = zoom.to_world(ImVec2(0.f, 0.f));
            io.AddMouseWheelEvent(0.f, -1.f);
            frame();
            frame();
            expect(eq(scroll, 0.f));
            expect(neq(zoom.to_world(ImVec2(0.f, 0.f)).x, before.x));
        }

        // The index of a read-only graph draws the same nodes and links as
        // the walk of the whole graph.
        {
            irt::node_editor::editor indexed;
            irt::node_editor::editor linear;
            indexed.read_only = true;
            linear.read_only  = false;

            const ImVec2 targets[] = { g.positions[n / 2u], g.positions[0],
                                       g.positions[n - 1u],
                                       ImVec2(-5000.f, -5000.f) };
            for (const auto zoom : { 1.f, 0.3f, 0.05f }) {
                for (const auto t : targets) {
                    indexed.look_at(t, zoom);
                    linear.look_at(t, zoom);
                    const auto a = draw_frame(indexed, g);
                    const auto b = draw_frame(linear, g);
                    expect(eq(a.vertices, b.vertices))
                      << "zoom" << zoom << "at" << t.x << t.y;
                }
            }

            indexed.look_at(g.positions[n / 2u], 1.f);
            linear.look_at(g.positions[n / 2u], 1.f);
            const auto a = draw_frame(indexed, g);
            const auto b = draw_frame(linear, g);
            std::printf("zoom 1: %.1f ms with the index, %.1f ms without\n",
                        a.milliseconds, b.milliseconds);
        }

        // From afar, the cells of the index draw the tiny nodes as the walk of
        // the whole graph: exactly while an index cell is wider than a pixel
        // cell, then with fewer rectangles. The selected nodes stay drawn.
        {
            irt::node_editor::editor indexed;
            irt::node_editor::editor linear;
            indexed.read_only        = true;
            indexed.overview_texture = false;
            indexed.min_zoom         = 0.001f;
            linear.min_zoom          = 0.001f;

            const auto compare = [&](const float zoom) noexcept {
                indexed.look_at(g.positions[n / 2u], zoom);
                linear.look_at(g.positions[n / 2u], zoom);
                (void)draw_frame(indexed, g);
                (void)draw_frame(linear, g);
                return std::pair{ draw_frame(indexed, g).vertices,
                                  draw_frame(linear, g).vertices };
            };

            // Under the default size, an index cell spans about five pixels at
            // the zoom 0.01.
            const auto exact = n == 20000u;

            const auto [near_a, near_b] = compare(0.01f);
            expect(exact ? near_a == near_b : near_a <= near_b)
              << near_a << near_b;

            const auto [far_a, far_b] = compare(0.003f);
            expect(gt(far_a, 0) and le(far_a, far_b));

            for (irt::u32 i = 0; i < n; i += 2u) {
                indexed.select(i);
                linear.select(i);
            }

            const auto [sel_a, sel_b] = compare(0.01f);
            expect(exact ? sel_a == sel_b : sel_a <= sel_b) << sel_a << sel_b;
            expect(gt(sel_a, near_a));

            const auto [all_a, all_b] = compare(0.003f);
            expect(gt(all_a, far_a) and le(all_a, all_b));

            indexed.clear_selection();
            linear.clear_selection();

            // A still view replays its rectangles until the nodes move: half
            // of the nodes gather on one point.
            (void)compare(0.01f);
            const auto saved = g.positions;
            for (irt::u32 i = 0; i < n / 2u; ++i)
                g.positions[i] = g.positions[n / 2u];
            indexed.positions_changed();
            const auto [moved_a, moved_b] = compare(0.01f);
            expect(lt(moved_b, near_b));

            irt::node_editor::editor fresh;
            fresh.read_only        = true;
            fresh.overview_texture = false;
            fresh.min_zoom  = 0.001f;
            fresh.look_at(g.positions[n / 2u], 0.01f);
            (void)draw_frame(fresh, g);
            expect(eq(moved_a, draw_frame(fresh, g).vertices));
            g.positions = saved;
            indexed.positions_changed();

            // The texture of the overview holds one pixel by rectangle, in
            // the color of the rectangle.
            {
                irt::node_editor::editor textured;
                textured.read_only = true;
                textured.min_zoom  = 0.001f;
                textured.look_at(g.positions[n / 2u], 0.01f);
                indexed.look_at(g.positions[n / 2u], 0.01f);
                (void)draw_frame(textured, g);
                (void)draw_frame(indexed, g);
                const auto with    = draw_frame(textured, g).vertices;
                const auto without = draw_frame(indexed, g).vertices;

                const auto* tex = textured.overview();
                expect(tex != nullptr);
                if (tex != nullptr) {
                    const auto* px = static_cast<const ImU32*>(
                      const_cast<ImTextureData*>(tex)->GetPixels());
                    const auto pixels = tex->Width * tex->Height;
                    auto       filled = 0;
                    for (int i = 0; i != pixels; ++i)
                        if (px[i] != 0u)
                            ++filled;

                    // The image costs one rectangle.
                    expect(gt(filled, 0));
                    expect(eq(4 * (filled - 1), without - with))
                      << filled << without << with;
                }

                for (irt::u32 i = 0; i < n; ++i)
                    textured.select(i);
                (void)draw_frame(textured, g);
                const auto selected = ImGui::GetColorU32(ImGuiCol_ButtonActive);
                if (tex = textured.overview(); tex != nullptr) {
                    const auto* px = static_cast<const ImU32*>(
                      const_cast<ImTextureData*>(tex)->GetPixels());
                    auto all_selected = true;
                    for (int i = 0, e = tex->Width * tex->Height; i != e; ++i)
                        if (px[i] != 0u and px[i] != selected)
                            all_selected = false;
                    expect(all_selected);
                }
            }

            indexed.request_fit();
            linear.request_fit();
            (void)draw_frame(indexed, g);
            (void)draw_frame(linear, g);
            const auto a = draw_frame(indexed, g);
            const auto b = draw_frame(linear, g);
            std::printf("whole graph: %.1f ms with the index, %.1f ms "
                        "without\n",
                        a.milliseconds, b.milliseconds);
        }

        // During a move, the stale index is not used: the moved graph is
        // drawn as without index, during and after the move.
        {
            irt::node_editor::editor indexed;
            irt::node_editor::editor linear;
            indexed.indexed = true;
            indexed.look_at(g.positions[n / 2u], 1.f);
            linear.look_at(g.positions[n / 2u], 1.f);
            (void)draw_frame(indexed, g);
            (void)draw_frame(linear, g);

            const auto shift = [&](const float dx) noexcept {
                for (auto& p : g.positions)
                    p.x += dx;
            };

            for (int frame = 0; frame != 3; ++frame) {
                shift(150.f);
                indexed.positions_moving();
                const auto a = draw_frame(indexed, g);
                const auto b = draw_frame(linear, g);
                expect(eq(a.vertices, b.vertices)) << "frame" << frame;
            }

            indexed.positions_changed();
            const auto a = draw_frame(indexed, g);
            const auto b = draw_frame(linear, g);
            expect(eq(a.vertices, b.vertices));
            shift(-450.f);
        }

        // A link hovered before the links are hidden does not keep the
        // background from the right click of the caller.
        {
            two_nodes                t;
            irt::node_editor::editor ed;

            const auto frame = [&]() noexcept {
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(0.f, 0.f));
                ImGui::SetNextWindowSize(io.DisplaySize);
                ImGui::Begin("two", nullptr, ImGuiWindowFlags_NoDecoration);
                (void)ed.show("graph", t);
                ImGui::End();
                ImGui::Render();
            };

            ed.look_at(ImVec2(505.f, 5.f), 1.f);
            // The hover of the canvas starts after a few frames.
            io.AddMousePosEvent(io.DisplaySize.x / 2.f,
                                io.DisplaySize.y / 2.f + 200.f);
            for (int i = 0; i != 3; ++i)
                frame();
            expect(ed.is_background_hovered());

            io.AddMousePosEvent(io.DisplaySize.x / 2.f, io.DisplaySize.y / 2.f);
            frame();
            frame();
            expect(not ed.is_background_hovered());

            ed.max_visible_links = 0u;
            frame();
            frame();
            expect(ed.links_hidden());
            expect(ed.is_background_hovered());
        }

        // A wheel tick zooms by 10 %, and Ctrl doubles the zoom.
        {
            irt::node_editor::editor wheel;
            wheel.min_zoom = 0.5f;
            (void)draw_frame(wheel, g);
            const auto world_width = [&]() {
                return wheel.to_world(io.DisplaySize).x -
                       wheel.to_world(ImVec2(0.f, 0.f)).x;
            };

            io.AddMousePosEvent(io.DisplaySize.x / 2.f, io.DisplaySize.y / 2.f);
            (void)draw_frame(wheel, g);
            const auto fit_width = world_width();

            io.AddMouseWheelEvent(0.f, 1.f);
            (void)draw_frame(wheel, g);
            const auto tick_width = world_width();
            expect(lt(std::abs(fit_width / tick_width - 1.1f), 1e-3f));

            io.AddKeyEvent(ImGuiMod_Ctrl, true);
            io.AddMouseWheelEvent(0.f, 1.f);
            (void)draw_frame(wheel, g);
            io.AddKeyEvent(ImGuiMod_Ctrl, false);
            (void)draw_frame(wheel, g);
            expect(lt(std::abs(tick_width / world_width() - 2.f), 1e-3f));
        }

        // At zoom 1, the cost depends on the visible nodes only.
        expect(gt(zoomed.vertices, 0));
        expect(lt(zoomed.vertices, 200000)) << zoomed.vertices;

        ImGui::DestroyContext(ctx);
    };

    "projection: null angles keep the points"_test = [] {
        irt::projection_3d p;
        p.update_matrices({ 0.f, 0.f, 0.f }, { 1.f, 2.f, 3.f });

        const auto r = p.compute(4.f, -5.f, 6.f);
        expect(eq(r[0], 4.f) and eq(r[1], -5.f) and eq(r[2], 6.f));
    };

    "projection: a quarter turn around y"_test = [] {
        irt::projection_3d p;
        p.update_matrices({ 0.f, std::numbers::pi_v<float> / 2.f, 0.f },
                          { 1.f, 2.f, 3.f });

        const auto r = p.compute(2.f, 2.f, 3.f);
        expect(lt(std::abs(r[0] - 1.f), 1e-5f));
        expect(lt(std::abs(r[1] - 2.f), 1e-5f));
        expect(lt(std::abs(r[2] - 2.f), 1e-5f));
    };

    "projection: the inverse returns the point"_test = [] {
        irt::projection_3d p;
        p.update_matrices({ 0.3f, -1.2f, 2.5f }, { 1.f, 2.f, 3.f });

        const auto r = p.compute(4.f, -2.f, 7.f);
        const auto q = p.inverse(r[0], r[1], r[2]);
        expect(lt(std::abs(q[0] - 4.f), 1e-5f));
        expect(lt(std::abs(q[1] + 2.f), 1e-5f));
        expect(lt(std::abs(q[2] - 7.f), 1e-5f));
    };

    "projection: the rotation keeps the distances"_test = [] {
        irt::projection_3d p;
        p.update_matrices({ 0.3f, -1.2f, 2.5f }, { 1.f, 2.f, 3.f });

        const auto c = p.compute(1.f, 2.f, 3.f);
        expect(lt(std::abs(c[0] - 1.f), 1e-5f));
        expect(lt(std::abs(c[1] - 2.f), 1e-5f));
        expect(lt(std::abs(c[2] - 3.f), 1e-5f));

        const auto r  = p.compute(4.f, -2.f, 3.f);
        const auto dx = r[0] - 1.f;
        const auto dy = r[1] - 2.f;
        const auto dz = r[2] - 3.f;
        expect(
          lt(std::abs(std::sqrt(dx * dx + dy * dy + dz * dz) - 5.f), 1e-4f));
    };
}
