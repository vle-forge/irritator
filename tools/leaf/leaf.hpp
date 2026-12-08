// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#ifndef ORG_VLEPROJECT_IRRITATOR_TOOLS_LEAF_2026
#define ORG_VLEPROJECT_IRRITATOR_TOOLS_LEAF_2026

#include <irritator/container.hpp>
#include <irritator/error.hpp>
#include <irritator/file.hpp>

#include <array>
#include <cstddef>
#include <cstdio>
#include <limits>
#include <span>
#include <string_view>

namespace irt {
class hierarchical_state_machine;
}

/** The 3D cell graph of an Arabidopsis thaliana rosette leaf: one node per
 * cell, one undirected edge per cell-cell contact, written as a dot file
 * readable by the dot parser of irritator.
 *
 * All lengths are in micrometres: x across the blade (midvein at x = 0), y from
 * the base to the tip, z from the abaxial (lower) to the adaxial (upper) face.
 * The tissue layers, bottom to top, are the abaxial epidermis, the spongy
 * mesophyll (n layers), the palisade mesophyll and the adaxial epidermis. The
 * veins lie at the palisade / spongy boundary: xylem toward the adaxial side,
 * phloem toward the abaxial side, wrapped in a bundle sheath. */
namespace irt::leaf {

inline constexpr u32 none           = std::numeric_limits<u32>::max();
inline constexpr u8  vascular_layer = 255;

enum class cell_type : u8 {
    epidermis,     ///< pavement cell (adaxial or abaxial face)
    stomata,       ///< stomatal complex (guard cell pair), one node
    palisade,      ///< palisade mesophyll (columnar)
    spongy,        ///< spongy mesophyll (lobed, porous)
    bundle_sheath, ///< parenchyma sheath wrapping each vein
    xylem,         ///< adaxial half of the vascular bundle
    phloem         ///< abaxial half of the vascular bundle
};

inline constexpr std::size_t cell_type_count = 7;

inline constexpr std::array<std::string_view, cell_type_count> cell_type_names{
    "epidermis",     "stomata", "palisade", "spongy",
    "bundle_sheath", "xylem",   "phloem"
};

enum class cell_shape : u8 {
    lobed_tabular,     ///< jigsaw pavement cell
    elongated_tabular, ///< pavement cell above a major vein
    guard_cell_pair,   ///< kidney shaped stomatal complex
    column,            ///< palisade cell
    lobed_spheroid,    ///< spongy cell
    cylinder           ///< vascular and bundle sheath cells
};

inline constexpr std::size_t cell_shape_count = 6;

inline constexpr std::array<std::string_view, cell_shape_count>
  cell_shape_names{ "lobed_tabular", "elongated_tabular", "guard_cell_pair",
                    "column",        "lobed_spheroid",    "cylinder" };

constexpr std::size_t ordinal(const cell_type t) noexcept
{
    return static_cast<std::size_t>(t);
}

constexpr std::size_t ordinal(const cell_shape s) noexcept
{
    return static_cast<std::size_t>(s);
}

struct vec3 {
    float x = 0.f;
    float y = 0.f;
    float z = 0.f;
};

struct point2 {
    float x = 0.f;
    float y = 0.f;
};

struct cell {
    vec3       pos;               ///< centre (µm)
    vec3       size;              ///< extents (µm), size.x along axis
    vec3       axis;              ///< unit main axis
    float      volume     = 0.f;  ///< µm³
    u32        group      = none; ///< tissue layer or vein path index
    cell_type  type       = cell_type::epidermis;
    cell_shape shape      = cell_shape::lobed_tabular;
    u8         layer      = 0; ///< tissue layer, vascular_layer for veins
    u8         vein_order = 0; ///< 0 non vascular, 1 midvein, 2, 3 minor
};

/// The radius of the sphere of the same volume (µm). Irritator reads it in
/// the @c area attribute and uses it as the half-size of the node.
float equivalent_radius(const cell& c) noexcept;

struct edge {
    u32 a = 0; ///< always a < b
    u32 b = 0;

    friend constexpr bool operator==(const edge&,
                                     const edge&) noexcept = default;
};

struct vein_path {
    u32   first_point = 0;
    u32   point_count = 0;
    u32   start_host  = none; ///< path of the first point, none if free
    u32   end_host    = none; ///< path of the last point, none if free
    float length      = 0.f;  ///< µm
    u8    order       = 1;    ///< 1 midvein, 2 secondary, 3 minor
};

struct vein_order_parameters {
    float radius;           ///< outer radius, bundle sheath included (µm)
    float cell_length;      ///< xylem / phloem cell length (µm)
    u32   xylem_strands;    ///< cells in the adaxial half cross-section
    u32   phloem_strands;   ///< cells in the abaxial half cross-section
    u32   sheath_cells;     ///< bundle sheath cells per ring
    float sheath_length;    ///< bundle sheath cell length (µm)
    float sheath_thickness; ///< bundle sheath layer thickness (µm)
};

/// The default values target a mature rosette leaf 6 (21 days after
/// initiation): 121 mm², ~3 mm of vein per mm², ~760 000 cells (Tolleter et
/// al. 2024, Quantitative Plant Biology, compiled from Wuyts et al. 2010,
/// 2012). The layer thicknesses, spacings and stomatal densities are orders
/// of magnitude to calibrate against images.
struct parameters {
    u64 seed = 42;

    // Blade outline.
    float leaf_area_mm2      = 121.f;
    float length_width_ratio = 1.6f;
    float widest_position    = 0.55f; ///< relative position along the blade
    float roundness          = 0.75f; ///< < 1 gives fuller base and tip

    // Layer thicknesses (µm).
    float adaxial_epidermis_thickness = 14.f;
    float palisade_thickness          = 55.f;
    float spongy_layer_thickness      = 28.f;
    u32   spongy_layers               = 3;
    float abaxial_epidermis_thickness = 12.f;

    // In-plane distance between neighbour cell centres (µm).
    float epidermis_spacing = 40.f;
    float palisade_spacing  = 30.f;
    float spongy_spacing    = 55.f;
    float jitter            = 0.25f; ///< fraction of the spacing

    // Stomata: densities in mm⁻², one-cell spacing rule enforced. The random
    // placement with this rule saturates near 23 % of the epidermal sites
    // (~158 mm⁻² with a 40 µm spacing): reduce the spacing to go higher.
    float adaxial_stomatal_density = 120.f;
    float abaxial_stomatal_density = 150.f;
    bool  substomatal_cavity       = true;

    /// The fraction of spongy sites removed: the intercellular air spaces.
    float spongy_airspace = 0.15f;

    // Venation.
    float vein_length_density     = 3.06f; ///< mm of vein per mm² of blade
    u32   secondary_pairs         = 5;
    float free_ending_probability = 0.25f;

    std::array<vein_order_parameters, 3> veins{ {
      { 55.f, 20.f, 40, 50, 24, 40.f, 10.f }, // midvein
      { 25.f, 20.f, 10, 12, 12, 40.f, 8.f },  // secondary veins
      { 12.f, 20.f, 4, 6, 6, 40.f, 6.f },     // minor veins
    } };
};

struct statistics {
    std::array<u64, cell_type_count> cells_per_type{};
    u64                              cells                    = 0;
    u64                              edges                    = 0;
    u32                              components_before_repair = 0;
    u32                              repair_edges             = 0;
    u32                              vein_paths               = 0;
    std::array<u32, 2> stomata_target{}; ///< [0] abaxial, [1] adaxial
    std::array<u32, 2> stomata_placed{};
    float              blade_length   = 0.f; ///< µm
    float              blade_width    = 0.f; ///< µm
    float              blade_area_mm2 = 0.f;
    float              thickness      = 0.f; ///< µm
    float              vein_length_mm = 0.f;
};

/// The outline of an ovate or obovate blade: the half-width at y is
/// W/2 · sin(π·u^a)^b with u = y / L.
struct blade {
    float length = 0.f;
    float width  = 0.f;
    float exp_a  = 1.f;
    float exp_b  = 1.f;

    float half_width(float y) const noexcept;
    bool  contains(float x, float y, float margin) const noexcept;
};

class leaf_graph
{
public:
    /// Builds the whole leaf, again with other parameters if called again.
    /// The containers abort on an allocation failure.
    /// @return @c std::errc::invalid_argument for out of range parameters.
    status generate(const parameters& p) noexcept;

    std::span<const cell>      cells() const noexcept { return m_cells; }
    std::span<const edge>      edges() const noexcept { return m_edges; }
    std::span<const vein_path> vein_paths() const noexcept { return m_paths; }
    std::span<const point2>    vein_points() const noexcept { return m_points; }
    const statistics&          stats() const noexcept { return m_stats; }
    const blade&               leaf_blade() const noexcept { return m_blade; }

private:
    friend struct builder;

    vector<cell>      m_cells;
    vector<edge>      m_edges;
    vector<vein_path> m_paths;
    vector<point2>    m_points;
    blade             m_blade;
    statistics        m_stats;
};

struct output_options {
    std::string_view graph_name   = "leaf";
    std::string_view class_prefix = {};     ///< e.g. "reg:dir:" for irritator
    std::string_view class_suffix = ".irt"; ///< component file extension
    std::array<std::string_view, cell_type_count> class_names = cell_type_names;
    bool  geometry   = true; ///< shape, size, volume, axis, layer attributes
    float unit_scale = 1.f;  ///< multiplies lengths (µm): 0.001 for mm
};

/// Writes `strict graph <name> { ... }`. Irritator reads @c class (the
/// component path `reg:dir:file`), @c pos and @c area; the geometry attributes
/// are kept for Graphviz, Python or Unreal Engine and ignored by irritator.
status write_dot(const leaf_graph&     g,
                 file&                 out,
                 const output_options& opt) noexcept;

/// One line per cell, for the meshes of Unreal Engine or the analyses.
status write_csv(const leaf_graph&     g,
                 file&                 out,
                 const output_options& opt) noexcept;

/// The writers on a @c std::FILE*, for the standard output.
status write_dot(const leaf_graph&     g,
                 std::FILE*            out,
                 const output_options& opt) noexcept;
status write_csv(const leaf_graph&     g,
                 std::FILE*            out,
                 const output_options& opt) noexcept;

/// The automaton of a cell. Inputs: the up (+1) and down (-1) crossings of the
/// alert (port 0), defense (port 1) and death (port 2) thresholds. Outputs:
/// the emission level of the defense signal (port 0), the necrosis sent to the
/// neighbours (port 1) and the living factor of the damage (port 2). The alert
/// lasts constant 0, the defense stops with a down crossing of its threshold,
/// the death is final.
void fill_cell_automaton(hierarchical_state_machine& m) noexcept;

/// The leaf of the graphical interface: 0.5 mm², about 6 700 cells, a midvein
/// as thin as a secondary vein.
parameters interface_leaf_parameters() noexcept;

/// Writes in @a dir/leaf the components of the graphical interface: the cells
/// (signal of defense, damage and automaton of plant-pathogens-cont), an
/// attack, the leaf @a leaf of these cells attacked under the stomata nearest
/// to the phloem (leaf.irt and leaf.dot) and its project (leaf.pirt).
status generate(std::string_view  dir,
                const parameters& leaf = interface_leaf_parameters()) noexcept;

} // namespace irt::leaf

#endif
