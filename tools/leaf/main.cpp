// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "leaf.hpp"

#include <irritator/core.hpp>
#include <irritator/format.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

namespace {

using namespace std::literals::string_view_literals;

constexpr std::string_view usage =
  R"(irritator-leaf - cell graph of an Arabidopsis thaliana leaf for irritator

Usage: irritator-leaf [options]
       irritator-leaf components DIRECTORY [leaf options]

Output
  -o, --output FILE          .dot file (default: leaf.dot, `-` for stdout)
  --csv FILE                 per-cell geometry table (Unreal Engine meshes)
  --graph-name NAME          dot graph identifier (default: leaf)
  --class TYPE=NAME          component name of a cell type, repeatable.
                             Types: epidermis stomata palisade spongy
                             bundle_sheath xylem phloem
  --class-prefix STR         prepended to the class, e.g. "reg:dir:"
  --class-suffix STR         appended to the class (default: .irt)
  --minimal                  only class, pos and area (attributes read by
                             irritator)
  --unit um|mm               unit of lengths in the outputs (default: um)

Leaf (defaults: rosette leaf 6, ~121 mm2, ~760 000 cells)
  --seed N                   random seed (default: 42)
  --area MM2                 blade area in mm2 (default: 121)
  --ratio R                  length / width ratio (default: 1.6)
  --spongy-layers N          spongy mesophyll layers (default: 3)
  --epidermis-spacing UM     distance between pavement cells (default: 40)
  --palisade-spacing UM      distance between palisade cells (default: 30)
  --spongy-spacing UM        distance between spongy cells (default: 55)
  --stomata-adaxial D        stomata per mm2 on the upper face (default: 120)
  --stomata-abaxial D        stomata per mm2 on the lower face (default: 150)
  --airspace F               fraction of spongy sites left empty (default: 0.15)
  --no-cavity                no substomatal cavity under abaxial stomata
  --vein-density D           mm of vein per mm2 (default: 3.06)
  --secondary-pairs N        pairs of secondary veins (default: 5)
  --free-ending P            probability of a freely ending veinlet (0.25)

Components
  components DIRECTORY       writes in DIRECTORY/leaf the cells, a leaf
                             attacked near the phloem and its project for the
                             graphical interface. The leaf options apply, from
                             a leaf of 0.5 mm2 with a thin midvein and 2 pairs
                             of secondary veins
  --full-leaf                with components: the leaf options apply from the
                             defaults above (rosette leaf 6)

  -h, --help                 this message
)";

bool parse_number(const std::string_view s, irt::u32& out) noexcept
{
    const auto r = std::from_chars(s.data(), s.data() + s.size(), out);
    return r.ec == std::errc{} and r.ptr == s.data() + s.size();
}

bool parse_number(const std::string_view s, irt::u64& out) noexcept
{
    const auto r = std::from_chars(s.data(), s.data() + s.size(), out);
    return r.ec == std::errc{} and r.ptr == s.data() + s.size();
}

// The libc++ of Apple has no std::from_chars for the floating points.
bool parse_number(const std::string_view s, float& out) noexcept
{
    std::array<char, 64> buffer{};
    if (s.empty() or s.size() >= buffer.size())
        return false;

    std::memcpy(buffer.data(), s.data(), s.size());
    char* end = nullptr;
    out       = std::strtof(buffer.data(), &end);
    return end == buffer.data() + s.size();
}

std::optional<std::size_t> find_type(const std::string_view name) noexcept
{
    for (std::size_t i = 0; i < irt::leaf::cell_type_count; ++i)
        if (irt::leaf::cell_type_names[i] == name)
            return i;
    return std::nullopt;
}

struct options {
    irt::leaf::parameters     params;
    irt::leaf::output_options output;
    std::string_view          dot_file = "leaf.dot";
    std::string_view          csv_file;
};

/// Returns 0 to run, 1 on error, 2 when the help was printed.
int parse(const std::span<const char*> args,
          options&                     o,
          const bool                   accept_full_leaf = false) noexcept
{
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];

        if (arg == "-h"sv or arg == "--help"sv) {
            fmt::print("{}", usage);
            return 2;
        }
        if (arg == "--minimal"sv) {
            o.output.geometry = false;
            continue;
        }
        if (arg == "--full-leaf"sv) {
            if (accept_full_leaf)
                continue;

            fmt::print(stderr,
                       "irritator-leaf: --full-leaf needs components\n");
            return 1;
        }
        if (arg == "--no-cavity"sv) {
            o.params.substomatal_cavity = false;
            continue;
        }

        if (i + 1 >= args.size()) {
            fmt::print(stderr, "irritator-leaf: missing value after {}\n", arg);
            return 1;
        }

        const std::string_view value = args[++i];
        auto&                  p     = o.params;
        bool                   ok    = true;

        if (arg == "-o"sv or arg == "--output"sv)
            o.dot_file = value;
        else if (arg == "--csv"sv)
            o.csv_file = value;
        else if (arg == "--graph-name"sv)
            o.output.graph_name = value;
        else if (arg == "--class-prefix"sv)
            o.output.class_prefix = value;
        else if (arg == "--class-suffix"sv)
            o.output.class_suffix = value;
        else if (arg == "--class"sv) {
            const auto eq   = value.find('=');
            const auto type = eq == std::string_view::npos
                                ? std::nullopt
                                : find_type(value.substr(0, eq));
            ok              = type.has_value();
            if (ok)
                o.output.class_names[*type] = value.substr(eq + 1);
        } else if (arg == "--unit"sv) {
            if (value == "um"sv)
                o.output.unit_scale = 1.f;
            else if (value == "mm"sv)
                o.output.unit_scale = 1.0e-3f;
            else
                ok = false;
        } else if (arg == "--seed"sv)
            ok = parse_number(value, p.seed);
        else if (arg == "--area"sv)
            ok = parse_number(value, p.leaf_area_mm2);
        else if (arg == "--ratio"sv)
            ok = parse_number(value, p.length_width_ratio);
        else if (arg == "--spongy-layers"sv)
            ok = parse_number(value, p.spongy_layers);
        else if (arg == "--epidermis-spacing"sv)
            ok = parse_number(value, p.epidermis_spacing);
        else if (arg == "--palisade-spacing"sv)
            ok = parse_number(value, p.palisade_spacing);
        else if (arg == "--spongy-spacing"sv)
            ok = parse_number(value, p.spongy_spacing);
        else if (arg == "--stomata-adaxial"sv)
            ok = parse_number(value, p.adaxial_stomatal_density);
        else if (arg == "--stomata-abaxial"sv)
            ok = parse_number(value, p.abaxial_stomatal_density);
        else if (arg == "--airspace"sv)
            ok = parse_number(value, p.spongy_airspace);
        else if (arg == "--vein-density"sv)
            ok = parse_number(value, p.vein_length_density);
        else if (arg == "--secondary-pairs"sv)
            ok = parse_number(value, p.secondary_pairs);
        else if (arg == "--free-ending"sv)
            ok = parse_number(value, p.free_ending_probability);
        else {
            fmt::print(stderr,
                       "irritator-leaf: unknown option {} (see --help)\n", arg);
            return 1;
        }

        if (not ok) {
            fmt::print(stderr, "irritator-leaf: bad value `{}' for {}\n", value,
                       arg);
            return 1;
        }
    }

    return 0;
}

void print_statistics(const irt::leaf::statistics& s,
                      const double                 seconds) noexcept
{
    fmt::print(stderr,
               "blade: {:.2f} x {:.2f} mm, {:.1f} mm2, {:.0f} um thick, {} "
               "vein paths, {:.1f} mm of vein ({:.2f} mm/mm2)\n",
               s.blade_length * 1e-3, s.blade_width * 1e-3, s.blade_area_mm2,
               s.thickness, s.vein_paths, s.vein_length_mm,
               s.vein_length_mm / s.blade_area_mm2);

    for (std::size_t t = 0; t < irt::leaf::cell_type_count; ++t)
        fmt::print(stderr, "  {:<14} {:>9}\n", irt::leaf::cell_type_names[t],
                   s.cells_per_type[t]);

    fmt::print(stderr,
               "cells: {}, edges: {}, mean degree: {:.2f}\n"
               "stomata placed / requested: abaxial {} / {}, adaxial {} / {}\n"
               "components before repair: {} ({} repair edges)\n"
               "generation: {:.2f} s\n",
               s.cells, s.edges,
               s.cells ? 2.0 * static_cast<double>(s.edges) /
                           static_cast<double>(s.cells)
                       : 0.0,
               s.stomata_placed[0], s.stomata_target[0], s.stomata_placed[1],
               s.stomata_target[1], s.components_before_repair, s.repair_edges,
               seconds);

    for (std::size_t f = 0; f < 2; ++f)
        if (s.stomata_placed[f] < s.stomata_target[f])
            fmt::print(stderr,
                       "warning: {} face saturated with the one-cell spacing "
                       "rule, reduce --epidermis-spacing or the stomatal "
                       "density\n",
                       f == 0 ? "abaxial" : "adaxial");
}

/// Writes with @a writer in the file @a path, or on the standard output for
/// `-`.
template<typename Writer>
bool write(const std::string_view path, Writer&& writer) noexcept
{
    if (path == "-"sv) {
        const auto st = writer(stdout);
        std::fflush(stdout);
        if (st)
            return true;
    } else if (auto f = irt::file::open(
                 irt::path(path),
                 irt::file_mode(irt::file_open_options::write))) {
        if (writer(f->to_file()) and f->close())
            return true;
    } else {
        fmt::print(stderr, "irritator-leaf: cannot open {}\n", path);
        return false;
    }

    fmt::print(stderr, "irritator-leaf: cannot write {}\n", path);
    return false;
}

int generate_leaf(const options& o) noexcept
{
    const auto t0 = std::chrono::steady_clock::now();

    irt::leaf::leaf_graph g;
    if (not g.generate(o.params)) {
        fmt::print(stderr, "irritator-leaf: invalid parameters\n");
        return 1;
    }

    const auto t1 = std::chrono::steady_clock::now();
    print_statistics(g.stats(), std::chrono::duration<double>(t1 - t0).count());

    if (not write(o.dot_file, [&](std::FILE* f) noexcept {
            return irt::leaf::write_dot(g, f, o.output);
        }))
        return 1;

    if (not o.csv_file.empty() and
        not write(o.csv_file, [&](std::FILE* f) noexcept {
            return irt::leaf::write_csv(g, f, o.output);
        }))
        return 1;

    const auto t2 = std::chrono::steady_clock::now();
    fmt::print(stderr, "output: {:.2f} s\n",
               std::chrono::duration<double>(t2 - t1).count());

    return 0;
}

} // namespace

int main(int argc, const char* argv[])
{
    const auto args = std::span<const char*>(argv,
                                             static_cast<std::size_t>(argc));

    options o;

    if (args.size() >= 3 and args[1] == "components"sv) {
        const auto leaf_options = args.subspan(3);
        const bool full_leaf    = std::ranges::any_of(
          leaf_options, [](const char* a) { return a == "--full-leaf"sv; });

        // The options apply on top of the base leaf, whatever their order.
        if (not full_leaf)
            o.params = irt::leaf::interface_leaf_parameters();

        if (const int r = parse(leaf_options, o, full_leaf); r != 0)
            return r == 2 ? 0 : 1;

        if (irt::leaf::generate(args[2], o.params))
            return 0;

        fmt::print(stderr, "irritator-leaf: cannot write the components\n");
        return 1;
    }

    if (const int r = parse(args.subspan(1), o); r != 0)
        return r == 2 ? 0 : 1;

    return generate_leaf(o);
}
