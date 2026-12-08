// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "leaf.hpp"

#include <fmt/format.h>

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstring>
#include <numbers>
#include <optional>
#include <utility>

namespace irt::leaf {

namespace {

/// Elementary functions with only + - * / and sqrt, correctly rounded by IEEE
/// 754: the math libraries differ in the last bit between platforms, and one
/// bit on a position can change the nearest neighbours of a cell. The
/// generator is also built without FMA contraction.
namespace portable {

// Cody-Waite splits: k * hi is exact for the arguments of the leaf.
constexpr double ln2_hi  = 6.93147180369123816490e-01;
constexpr double ln2_lo  = 1.90821492927058770002e-10;
constexpr double pio2_hi = 1.57079632673412561417e+00;
constexpr double pio2_lo = 6.07710050650619224932e-11;

/// Taylor series of sin and cos on [-π/4, π/4]: the first neglected terms are
/// below 2e-17.
double sin_kernel(const double r) noexcept
{
    const double z = r * r;
    return r *
           (1.0 +
            z * (-1.0 / 6.0 +
                 z * (1.0 / 120.0 +
                      z * (-1.0 / 5040.0 +
                           z * (1.0 / 362880.0 +
                                z * (-1.0 / 39916800.0 +
                                     z * (1.0 / 6227020800.0 +
                                          z * (-1.0 / 1307674368000.0))))))));
}

double cos_kernel(const double r) noexcept
{
    const double z = r * r;
    return 1.0 +
           z *
             (-1.0 / 2.0 +
              z * (1.0 / 24.0 +
                   z * (-1.0 / 720.0 +
                        z * (1.0 / 40320.0 +
                             z * (-1.0 / 3628800.0 +
                                  z * (1.0 / 479001600.0 +
                                       z * (-1.0 / 87178291200.0 +
                                            z * (1.0 / 20922789888000.0))))))));
}

/// The quadrant of @a x and its remainder in [-π/4, π/4].
std::pair<i64, double> reduce(const double x) noexcept
{
    const double k = std::floor(x * (2.0 / std::numbers::pi) + 0.5);
    return { static_cast<i64>(k), (x - k * pio2_hi) - k * pio2_lo };
}

double sin(const double x) noexcept
{
    const auto [k, r] = reduce(x);
    switch (k & 3) {
    case 0:
        return sin_kernel(r);
    case 1:
        return cos_kernel(r);
    case 2:
        return -sin_kernel(r);
    default:
        return -cos_kernel(r);
    }
}

double cos(const double x) noexcept
{
    const auto [k, r] = reduce(x);
    switch (k & 3) {
    case 0:
        return cos_kernel(r);
    case 1:
        return -sin_kernel(r);
    case 2:
        return -cos_kernel(r);
    default:
        return sin_kernel(r);
    }
}

/// @a x > 0. log(m) = 2 atanh(s) with s = (m - 1) / (m + 1), |s| < 0.172.
double log(const double x) noexcept
{
    int    e = 0;
    double m = std::frexp(x, &e);
    if (m < std::numbers::sqrt2 / 2.0) {
        m *= 2.0;
        --e;
    }

    const double s = (m - 1.0) / (m + 1.0);
    const double z = s * s;
    double       p = 1.0 / 25.0;
    for (int n = 11; n >= 0; --n)
        p = 1.0 / (2 * n + 1) + z * p;

    return e * ln2_hi + (e * ln2_lo + 2.0 * s * p);
}

/// Taylor series on [-ln 2 / 2, ln 2 / 2]: the first neglected term is below
/// 5e-18.
double exp(const double x) noexcept
{
    const double k = std::floor(x / std::numbers::ln2 + 0.5);
    const double r = (x - k * ln2_hi) - k * ln2_lo;
    double       p = 1.0;
    for (int n = 13; n >= 1; --n)
        p = 1.0 + r * p / n;

    return std::ldexp(p, static_cast<int>(k));
}

/// @a x >= 0.
double pow(const double x, const double y) noexcept
{
    return x <= 0.0 ? 0.0 : exp(y * log(x));
}

/// @a x > 0, with a Newton step on the exp-log estimate.
double cbrt(const double x) noexcept
{
    const double y = exp(log(x) / 3.0);
    return y - (y * y * y - x) / (3.0 * y * y);
}

/// The products of two floats are exact in double.
float hypot(const float x, const float y) noexcept
{
    const double dx = x, dy = y;
    return static_cast<float>(std::sqrt(dx * dx + dy * dy));
}

} // namespace portable

/// xoshiro256** with a splitmix64 seeding. Own implementation (no
/// std::*_distribution) so that a seed gives the same random numbers with
/// every standard library.
class random_engine
{
public:
    explicit constexpr random_engine(u64 seed) noexcept
    {
        for (auto& v : m_s)
            v = splitmix64(seed);
    }

    constexpr u64 next() noexcept
    {
        const u64 result = std::rotl(m_s[1] * 5u, 7) * 9u;
        const u64 t      = m_s[1] << 17;
        m_s[2] ^= m_s[0];
        m_s[3] ^= m_s[1];
        m_s[1] ^= m_s[2];
        m_s[0] ^= m_s[3];
        m_s[2] ^= t;
        m_s[3] = std::rotl(m_s[3], 45);
        return result;
    }

    /// Uniform in [0, 1).
    constexpr float uniform() noexcept
    {
        return static_cast<float>(next() >> 40) * 0x1.0p-24f;
    }

    constexpr float uniform(const float a, const float b) noexcept
    {
        return a + (b - a) * uniform();
    }

    /// Uniform in [0, n).
    constexpr u32 below(const u32 n) noexcept
    {
        return static_cast<u32>(((next() >> 32) * static_cast<u64>(n)) >> 32);
    }

private:
    static constexpr u64 splitmix64(u64& x) noexcept
    {
        u64 z = (x += 0x9e3779b97f4a7c15ull);
        z     = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z     = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }

    std::array<u64, 4> m_s{};
};

blade make_blade(const parameters& p) noexcept
{
    blade b;
    b.exp_a = static_cast<float>(portable::log(0.5) /
                                 portable::log(p.widest_position));
    b.exp_b = p.roundness;

    // ∫₀¹ sin(π·u^a)^b du by the midpoint rule.
    constexpr int n        = 4096;
    double        integral = 0.0;
    for (int i = 0; i < n; ++i) {
        const double u = (i + 0.5) / n;
        integral += portable::pow(
          portable::sin(std::numbers::pi * portable::pow(u, b.exp_a)), b.exp_b);
    }
    integral /= n;

    const double area = static_cast<double>(p.leaf_area_mm2) * 1.0e6;
    const double w    = std::sqrt(area / (p.length_width_ratio * integral));
    b.width           = static_cast<float>(w);
    b.length          = static_cast<float>(w * p.length_width_ratio);

    return b;
}

/// Static uniform grid of points (CSR layout) for radius queries.
class point_grid
{
public:
    template<typename Position>
    void build(const u32   n,
               const float min_x,
               const float min_y,
               const float max_x,
               const float max_y,
               const float cell,
               Position&&  position) noexcept
    {
        m_x0  = min_x;
        m_y0  = min_y;
        m_inv = 1.f / cell;
        m_nx  = std::max(
          1, static_cast<i32>(std::ceil((max_x - min_x) * m_inv)) + 1);
        m_ny = std::max(
          1, static_cast<i32>(std::ceil((max_y - min_y) * m_inv)) + 1);

        m_start.assign(static_cast<std::size_t>(m_nx) * m_ny + 1u, 0u);
        for (u32 i = 0; i < n; ++i) {
            const point2 pt = position(i);
            ++m_start[index(pt.x, pt.y) + 1u];
        }

        for (std::size_t i = 1; i < m_start.size(); ++i)
            m_start[i] += m_start[i - 1];

        vector<u32> fill(m_start.begin(), m_start.end());
        m_items.resize(n);
        for (u32 i = 0; i < n; ++i) {
            const point2 pt                    = position(i);
            m_items[fill[index(pt.x, pt.y)]++] = i;
        }
    }

    /// Calls fn(item) for every item stored in the cells covering the square
    /// [x - r, x + r] × [y - r, y + r]. The caller filters on the distance.
    template<typename Fn>
    void for_each(const float x,
                  const float y,
                  const float r,
                  Fn&&        fn) const noexcept
    {
        const i32 ix0 = clamp_x(x - r), ix1 = clamp_x(x + r);
        const i32 iy0 = clamp_y(y - r), iy1 = clamp_y(y + r);

        for (i32 iy = iy0; iy <= iy1; ++iy)
            for (i32 ix = ix0; ix <= ix1; ++ix) {
                const auto c = static_cast<std::size_t>(iy) * m_nx + ix;
                for (u32 k = m_start[c]; k < m_start[c + 1]; ++k)
                    fn(m_items[k]);
            }
    }

private:
    i32 clamp_x(const float x) const noexcept
    {
        return std::clamp(static_cast<i32>(std::floor((x - m_x0) * m_inv)), 0,
                          m_nx - 1);
    }

    i32 clamp_y(const float y) const noexcept
    {
        return std::clamp(static_cast<i32>(std::floor((y - m_y0) * m_inv)), 0,
                          m_ny - 1);
    }

    std::size_t index(const float x, const float y) const noexcept
    {
        return static_cast<std::size_t>(clamp_y(y)) * m_nx + clamp_x(x);
    }

    vector<u32> m_start;
    vector<u32> m_items;
    float       m_x0  = 0.f;
    float       m_y0  = 0.f;
    float       m_inv = 1.f;
    i32         m_nx  = 1;
    i32         m_ny  = 1;
};

/// Dynamic uniform grid of segments (linked lists per cell), used while the
/// venation is grown.
class segment_grid
{
public:
    void init(const float min_x,
              const float min_y,
              const float max_x,
              const float max_y,
              const float cell) noexcept
    {
        m_x0  = min_x;
        m_y0  = min_y;
        m_inv = 1.f / cell;
        m_nx  = std::max(
          1, static_cast<i32>(std::ceil((max_x - min_x) * m_inv)) + 1);
        m_ny = std::max(
          1, static_cast<i32>(std::ceil((max_y - min_y) * m_inv)) + 1);
        m_head.assign(static_cast<std::size_t>(m_nx) * m_ny, none);
        m_entries.clear();
    }

    void insert(const u32 segment, const point2 a, const point2 b) noexcept
    {
        const i32 ix0 = clamp_x(std::min(a.x, b.x)),
                  ix1 = clamp_x(std::max(a.x, b.x));
        const i32 iy0 = clamp_y(std::min(a.y, b.y)),
                  iy1 = clamp_y(std::max(a.y, b.y));

        for (i32 iy = iy0; iy <= iy1; ++iy)
            for (i32 ix = ix0; ix <= ix1; ++ix) {
                const auto c = static_cast<std::size_t>(iy) * m_nx + ix;
                m_entries.push_back({ segment, m_head[c] });
                m_head[c] = static_cast<u32>(m_entries.size() - 1u);
            }
    }

    /// Calls fn(segment) for segments registered near the square of half-side
    /// r. A segment can be reported more than once.
    template<typename Fn>
    void for_each(const float x,
                  const float y,
                  const float r,
                  Fn&&        fn) const noexcept
    {
        const i32 ix0 = clamp_x(x - r), ix1 = clamp_x(x + r);
        const i32 iy0 = clamp_y(y - r), iy1 = clamp_y(y + r);

        for (i32 iy = iy0; iy <= iy1; ++iy)
            for (i32 ix = ix0; ix <= ix1; ++ix)
                for (u32 e = m_head[static_cast<std::size_t>(iy) * m_nx + ix];
                     e != none; e = m_entries[e].next)
                    fn(m_entries[e].segment);
    }

private:
    struct entry {
        u32 segment;
        u32 next;
    };

    i32 clamp_x(const float x) const noexcept
    {
        return std::clamp(static_cast<i32>(std::floor((x - m_x0) * m_inv)), 0,
                          m_nx - 1);
    }

    i32 clamp_y(const float y) const noexcept
    {
        return std::clamp(static_cast<i32>(std::floor((y - m_y0) * m_inv)), 0,
                          m_ny - 1);
    }

    vector<u32>   m_head;
    vector<entry> m_entries;
    float         m_x0  = 0.f;
    float         m_y0  = 0.f;
    float         m_inv = 1.f;
    i32           m_nx  = 1;
    i32           m_ny  = 1;
};

struct closest_point {
    float distance = std::numeric_limits<float>::infinity();
    float x        = 0.f;
    float y        = 0.f;
    float tx       = 1.f; ///< unit tangent of the segment
    float ty       = 0.f;
    u32   segment  = none;
};

closest_point closest_on_segment(const float  px,
                                 const float  py,
                                 const point2 a,
                                 const point2 b) noexcept
{
    const float dx  = b.x - a.x;
    const float dy  = b.y - a.y;
    const float len = portable::hypot(dx, dy);

    closest_point c;
    float         t = 0.f;
    if (len > 0.f) {
        t = std::clamp(((px - a.x) * dx + (py - a.y) * dy) / (len * len), 0.f,
                       1.f);
        c.tx = dx / len;
        c.ty = dy / len;
    }

    c.x        = a.x + t * dx;
    c.y        = a.y + t * dy;
    c.distance = portable::hypot(px - c.x, py - c.y);
    return c;
}

/// True if [a, b] crosses [c, d] away from the ends of [a, b] (the ends of
/// a new vein lie on existing veins on purpose).
bool segments_cross(const point2 a,
                    const point2 b,
                    const point2 c,
                    const point2 d) noexcept
{
    const float rx = b.x - a.x, ry = b.y - a.y;
    const float sx = d.x - c.x, sy = d.y - c.y;
    const float denom = rx * sy - ry * sx;
    if (std::abs(denom) < 1e-6f)
        return false;

    const float qx = c.x - a.x, qy = c.y - a.y;
    const float t = (qx * sy - qy * sx) / denom;
    const float u = (qx * ry - qy * rx) / denom;
    const float e = 2.f / std::max(portable::hypot(rx, ry), 1e-3f);

    return t > e and t < 1.f - e and u >= 0.f and u <= 1.f;
}

/// Keeps the k nearest candidates (k ≤ 8).
struct nearest_set {
    static constexpr u32 capacity = 8;

    std::array<float, capacity> distance2{};
    std::array<u32, capacity>   id{};
    u32                         size = 0;
    u32                         k    = 1;

    explicit constexpr nearest_set(const u32 k_) noexcept
      : k{ std::clamp<u32>(k_, 1u, capacity) }
    {}

    constexpr void push(const float d2, const u32 i) noexcept
    {
        if (size == k and d2 >= distance2[size - 1u])
            return;

        u32 pos = size < k ? size++ : k - 1u;
        while (pos > 0 and distance2[pos - 1u] > d2) {
            distance2[pos] = distance2[pos - 1u];
            id[pos]        = id[pos - 1u];
            --pos;
        }
        distance2[pos] = d2;
        id[pos]        = i;
    }
};

/// Writes text through a fixed buffer with std::to_chars (no iostream, no
/// locale): fast and independent of the platform locale.
class buffered_writer
{
public:
    explicit buffered_writer(std::FILE* f) noexcept
      : m_file{ f }
    {}

    buffered_writer(const buffered_writer&)            = delete;
    buffered_writer& operator=(const buffered_writer&) = delete;

    ~buffered_writer() noexcept { flush(); }

    void put(const std::string_view s) noexcept
    {
        if (s.size() > m_buffer.size() - m_size)
            flush();

        if (s.size() > m_buffer.size()) {
            if (std::fwrite(s.data(), 1, s.size(), m_file) != s.size())
                m_ok = false;
            return;
        }

        std::memcpy(m_buffer.data() + m_size, s.data(), s.size());
        m_size += s.size();
    }

    void put(const u64 v) noexcept
    {
        std::array<char, 24> tmp{};
        const auto r = std::to_chars(tmp.data(), tmp.data() + tmp.size(), v);
        put(std::string_view(tmp.data(),
                             static_cast<std::size_t>(r.ptr - tmp.data())));
    }

    // The libc++ of Apple has no std::to_chars for the floating points: fmt
    // gives the same correctly rounded digits.
    void put(const float v, const int precision) noexcept
    {
        std::array<char, 64> tmp{};
        const auto r = fmt::format_to_n(tmp.data(), tmp.size(), "{:.{}f}", v,
                                        precision);
        put(std::string_view(tmp.data(), std::min(r.size, tmp.size())));
    }

    void flush() noexcept
    {
        if (m_size > 0 and
            std::fwrite(m_buffer.data(), 1, m_size, m_file) != m_size)
            m_ok = false;
        m_size = 0;
    }

    bool ok() const noexcept { return m_ok and std::ferror(m_file) == 0; }

private:
    std::FILE*                 m_file;
    std::array<char, 1u << 16> m_buffer{};
    std::size_t                m_size = 0;
    bool                       m_ok   = true;
};

} // namespace

float equivalent_radius(const cell& c) noexcept
{
    return static_cast<float>(
      portable::cbrt(3.0 * c.volume / (4.0 * std::numbers::pi)));
}

float blade::half_width(const float y) const noexcept
{
    if (y <= 0.f or y >= length)
        return 0.f;

    const float u = y / length;
    return 0.5f * width *
           static_cast<float>(portable::pow(
             portable::sin(std::numbers::pi * portable::pow(u, exp_a)), exp_b));
}

bool blade::contains(const float x,
                     const float y,
                     const float margin) const noexcept
{
    return std::abs(x) + margin < half_width(y);
}

struct builder {
    explicit builder(leaf_graph& g) noexcept
      : m_cells(g.m_cells)
      , m_edges(g.m_edges)
      , m_paths(g.m_paths)
      , m_points(g.m_points)
      , m_blade(g.m_blade)
      , m_stats(g.m_stats)
    {}

    void generate(const parameters& p) noexcept
    {
        clear();
        m_blade = make_blade(p);

        const float n_spongy = static_cast<float>(p.spongy_layers);
        m_vein_z             = p.abaxial_epidermis_thickness +
                   n_spongy * p.spongy_layer_thickness;
        m_thickness = m_vein_z + p.palisade_thickness +
                      p.adaxial_epidermis_thickness;

        random_engine rng(p.seed);

        build_veins(p, rng);
        build_tissues(p, rng);
        build_vascular(p);
        connect(p);
        finalize(p);
    }

    struct segment {
        point2 a;
        point2 b;
        u32    path;
        u8     order;
    };

    struct junction {
        u32 cell;
        u32 host;
    };

    struct strand {
        float     u; ///< in-plane offset, normal to the vein
        float     v; ///< vertical offset
        cell_type type;
    };

    static bool valid(const parameters& p) noexcept
    {
        const auto positive = [](const float v) noexcept {
            return std::isfinite(v) and v > 0.f;
        };

        if (not(p.leaf_area_mm2 >= 0.01f and p.leaf_area_mm2 <= 1.0e4f))
            return false;
        if (not(p.length_width_ratio >= 0.3f and p.length_width_ratio <= 5.f))
            return false;
        if (not(p.widest_position > 0.05f and p.widest_position < 0.95f))
            return false;
        if (not(p.roundness > 0.05f and p.roundness <= 4.f))
            return false;
        if (not(positive(p.adaxial_epidermis_thickness) and
                positive(p.palisade_thickness) and
                positive(p.spongy_layer_thickness) and
                positive(p.abaxial_epidermis_thickness)))
            return false;
        if (p.spongy_layers < 1 or p.spongy_layers > 16)
            return false;
        if (not(p.epidermis_spacing >= 2.f and p.palisade_spacing >= 2.f and
                p.spongy_spacing >= 2.f))
            return false;
        if (not(p.jitter >= 0.f and p.jitter <= 0.45f))
            return false;
        if (not(p.adaxial_stomatal_density >= 0.f and
                p.abaxial_stomatal_density >= 0.f))
            return false;
        if (not(p.spongy_airspace >= 0.f and p.spongy_airspace <= 0.9f))
            return false;
        if (not(p.vein_length_density >= 0.f and p.vein_length_density <= 50.f))
            return false;
        if (p.secondary_pairs > 32)
            return false;
        if (not(p.free_ending_probability >= 0.f and
                p.free_ending_probability <= 1.f))
            return false;

        for (const auto& v : p.veins) {
            if (not(positive(v.radius) and positive(v.sheath_thickness) and
                    v.sheath_thickness < v.radius))
                return false;
            if (not(v.cell_length >= 1.f and v.sheath_length >= 1.f))
                return false;
            if (v.xylem_strands < 1 or v.phloem_strands < 1 or
                v.sheath_cells < 3)
                return false;
            if (v.xylem_strands + v.phloem_strands > 4096 or
                v.sheath_cells > 4096)
                return false;
        }

        return true;
    }

    void clear() noexcept
    {
        m_cells.clear();
        m_edges.clear();
        m_paths.clear();
        m_points.clear();
        m_segments.clear();
        m_layer_ranges.clear();
        m_junctions.clear();
        m_vein_length = 0.f;
        m_stats       = statistics{};
    }

    float blade_area_um2() const noexcept
    {
        return m_stats.blade_area_mm2 * 1.0e6f;
    }

    //
    // Venation
    //

    static float radius(const parameters& p, const u8 order) noexcept
    {
        return p.veins[static_cast<std::size_t>(order - 1u)].radius;
    }

    u32 add_path(const std::span<const point2> pts,
                 const u8                      order,
                 const u32                     start_host,
                 const u32                     end_host) noexcept
    {
        const auto id    = static_cast<u32>(m_paths.size());
        const auto first = static_cast<u32>(m_points.size());
        float      len   = 0.f;

        for (std::size_t i = 0; i < pts.size(); ++i) {
            m_points.push_back(pts[i]);
            if (i == 0)
                continue;

            const float l = portable::hypot(pts[i].x - pts[i - 1].x,
                                            pts[i].y - pts[i - 1].y);
            if (l <= 0.f)
                continue;

            len += l;
            const auto s = static_cast<u32>(m_segments.size());
            m_segments.push_back({ pts[i - 1], pts[i], id, order });
            m_segment_grid.insert(s, pts[i - 1], pts[i]);
        }

        m_paths.push_back({ first, static_cast<u32>(pts.size()), start_host,
                            end_host, len, order });
        m_vein_length += len;
        return id;
    }

    std::optional<closest_point> nearest_vein(const float x,
                                              const float y,
                                              const float r,
                                              const u8 max_order) const noexcept
    {
        std::optional<closest_point> best;
        m_segment_grid.for_each(x, y, r, [&](const u32 s) noexcept {
            const auto& seg = m_segments[s];
            if (seg.order > max_order)
                return;

            auto c = closest_on_segment(x, y, seg.a, seg.b);
            if (c.distance <= r and (not best or c.distance < best->distance)) {
                c.segment = s;
                best      = c;
            }
        });
        return best;
    }

    /// Nearest vein point within r in the cone of half-angle 60° around the
    /// unit direction (ux, uy).
    std::optional<closest_point> nearest_vein_ahead(
      const float x,
      const float y,
      const float ux,
      const float uy,
      const float r) const noexcept
    {
        std::optional<closest_point> best;
        m_segment_grid.for_each(x, y, r, [&](const u32 s) noexcept {
            const auto& seg = m_segments[s];
            auto        c   = closest_on_segment(x, y, seg.a, seg.b);
            if (c.distance <= 1.f or c.distance > r)
                return;

            const float cos = ((c.x - x) * ux + (c.y - y) * uy) / c.distance;
            if (cos >= 0.5f and (not best or c.distance < best->distance)) {
                c.segment = s;
                best      = c;
            }
        });
        return best;
    }

    bool crosses_veins(const point2 a, const point2 b) const noexcept
    {
        const float cx = 0.5f * (a.x + b.x), cy = 0.5f * (a.y + b.y);
        const float r   = 0.5f * portable::hypot(b.x - a.x, b.y - a.y) + 1.f;
        bool        hit = false;
        m_segment_grid.for_each(cx, cy, r, [&](const u32 s) noexcept {
            if (not hit and
                segments_cross(a, b, m_segments[s].a, m_segments[s].b))
                hit = true;
        });
        return hit;
    }

    bool inside_vein_tube(const parameters& p,
                          const float       x,
                          const float       y,
                          const float       z,
                          const float       margin) const noexcept
    {
        const float dz = z - m_vein_z;
        const float r  = std::max({ p.veins[0].radius, p.veins[1].radius,
                                    p.veins[2].radius }) +
                        margin;
        bool hit = false;
        m_segment_grid.for_each(x, y, r, [&](const u32 s) noexcept {
            if (hit)
                return;
            const auto& seg = m_segments[s];
            const auto  c   = closest_on_segment(x, y, seg.a, seg.b);
            const float R   = radius(p, seg.order) + margin;
            if (c.distance * c.distance + dz * dz < R * R)
                hit = true;
        });
        return hit;
    }

    void build_veins(const parameters& p, random_engine& rng) noexcept
    {
        const float L = m_blade.length;
        const float W = m_blade.width;

        m_segment_grid.init(-0.5f * W - 500.f, -500.f, 0.5f * W + 500.f,
                            L + 500.f, 200.f);

        // The blade area is measured on the outline actually used.
        {
            constexpr int n    = 4096;
            double        area = 0.0;
            for (int i = 0; i < n; ++i)
                area += 2.0 * m_blade.half_width(
                                static_cast<float>((i + 0.5) / n) * L);
            m_stats.blade_area_mm2 = static_cast<float>(area * L / n * 1.0e-6);
        }

        vector<point2> pts;
        const auto     hw = [&](const float y) noexcept {
            return m_blade.half_width(y);
        };

        // Midvein (1°) from the base to near the tip.
        const float tip   = 0.97f * L;
        const auto  n_mid = std::max(2u,
                                     static_cast<u32>(std::ceil(tip / 200.f)));
        for (u32 k = 0; k <= n_mid; ++k)
            pts.push_back(
              { 0.f, tip * static_cast<float>(k) / static_cast<float>(n_mid) });
        const u32 midvein = add_path(pts, 1, none, none);

        // Secondary veins (2°), brochidodromous: each one leaves the midvein,
        // reaches the margin and loops up to join the next distal one.
        const u32  n     = p.secondary_pairs;
        const auto start = [&](const u32 i) noexcept {
            return n == 1 ? 0.3f * L
                          : L * (0.08f + 0.62f * static_cast<float>(i) /
                                           static_cast<float>(n - 1u));
        };
        const auto apex = [&](const u32 i) noexcept {
            return std::min(start(i) + 0.2f * L, 0.9f * L);
        };

        for (const float side : { -1.f, 1.f }) {
            const auto first = static_cast<u32>(m_paths.size());

            for (u32 i = 0; i < n; ++i) {
                pts.clear();

                const float  yi = start(i);
                const float  ya = apex(i);
                const point2 p0{ 0.f, yi };
                const point2 p1{ side * 0.6f * hw(yi + 0.05f * L),
                                 yi + 0.04f * L };
                const point2 p2{ side * 0.8f * hw(ya), ya };

                for (int k = 0; k <= 24; ++k) {
                    const float t = static_cast<float>(k) / 24.f;
                    const float a = (1.f - t) * (1.f - t),
                                b = 2.f * (1.f - t) * t, c = t * t;
                    pts.push_back({ a * p0.x + b * p1.x + c * p2.x,
                                    a * p0.y + b * p1.y + c * p2.y });
                }

                const bool  last  = i + 1u == n;
                const float y_end = last ? 0.93f * L : apex(i + 1u);
                for (float y = ya + 150.f; y < y_end; y += 150.f)
                    pts.push_back({ side * 0.8f * hw(y), y });

                pts.push_back({ side * 0.8f * hw(y_end), y_end });
                if (last)
                    pts.push_back({ 0.f, tip });

                add_path(pts, 2, midvein, last ? midvein : first + i + 1u);
            }
        }

        // Minor veins (3° and higher): dart throwing. A random point far from
        // every vein is linked to the nearest vein and, most of the time, to
        // the vein facing it, which closes an areole; otherwise it stays a
        // freely ending veinlet. Stops at the target vein length density.
        const float target = p.vein_length_density * m_stats.blade_area_mm2 *
                             1000.f;
        float rmin = 450.f;

        const auto jittered = [&](const point2 a, const point2 b) noexcept {
            const float dx = b.x - a.x, dy = b.y - a.y;
            const float j = rng.uniform(-0.15f, 0.15f);
            return point2{ 0.5f * (a.x + b.x) - dy * j,
                           0.5f * (a.y + b.y) + dx * j };
        };

        while (m_vein_length < target and rmin >= 60.f) {
            const auto trials = static_cast<u64>(
                                  blade_area_um2() /
                                  (std::numbers::pi_v<float> * rmin * rmin) *
                                  30.f) +
                                16u;

            for (u64 t = 0; t < trials and m_vein_length < target; ++t) {
                const float y = rng.uniform(0.02f * L, 0.98f * L);
                const float w = hw(y);
                const float x = rng.uniform(-w, w);
                if (not m_blade.contains(x, y, 40.f))
                    continue;

                const auto q1 = nearest_vein(x, y, 4.f * rmin, 3);
                if (not q1 or q1->distance < rmin)
                    continue;

                const point2 a{ q1->x, q1->y };
                const point2 pt{ x, y };
                const point2 m1 = jittered(a, pt);
                if (crosses_veins(a, m1) or crosses_veins(m1, pt))
                    continue;

                pts.clear();
                pts.push_back(a);
                pts.push_back(m1);
                pts.push_back(pt);

                u32 end_host = none;
                if (rng.uniform() >= p.free_ending_probability) {
                    const float ux = (x - a.x) / q1->distance;
                    const float uy = (y - a.y) / q1->distance;
                    if (const auto q2 = nearest_vein_ahead(x, y, ux, uy,
                                                           3.f * q1->distance);
                        q2) {
                        const point2 b{ q2->x, q2->y };
                        const point2 m2 = jittered(pt, b);
                        if (not crosses_veins(pt, m2) and
                            not crosses_veins(m2, b)) {
                            pts.push_back(m2);
                            pts.push_back(b);
                            end_host = m_segments[q2->segment].path;
                        }
                    }
                }

                add_path(pts, 3, m_segments[q1->segment].path, end_host);
            }

            rmin *= 0.85f;
        }

        m_stats.vein_paths     = static_cast<u32>(m_paths.size());
        m_stats.vein_length_mm = m_vein_length * 1.0e-3f;
    }

    //
    // Tissue layers
    //

    u32 add_cell(const cell& c) noexcept
    {
        const auto id = static_cast<u32>(m_cells.size());
        m_cells.push_back(c);
        return id;
    }

    void add_edge(u32 a, u32 b) noexcept
    {
        if (a == b or a == none or b == none)
            return;
        if (a > b)
            std::swap(a, b);
        m_edges.push_back({ a, b });
    }

    static vec3 planar_axis(random_engine& rng) noexcept
    {
        const float a = rng.uniform(0.f, std::numbers::pi_v<float>);
        return { static_cast<float>(portable::cos(a)),
                 static_cast<float>(portable::sin(a)), 0.f };
    }

    /// Jittered hexagonal lattice clipped by the blade. make(x, y, cell&)
    /// returns false to leave the site empty (air space, vein, cavity).
    /// Lattice neighbours become edges.
    template<typename Make>
    void make_lattice(const u8       layer,
                      const float    spacing,
                      const float    jitter,
                      random_engine& rng,
                      Make&&         make) noexcept
    {
        const float dy    = spacing * std::numbers::sqrt3_v<float> * 0.5f;
        const float off_x = rng.uniform(0.f, spacing);
        const float off_y = rng.uniform(0.f, dy);
        const float x0    = -0.5f * m_blade.width - spacing + off_x;
        const float y0    = -spacing + off_y;
        const auto  nx    = static_cast<i32>(std::ceil(
                          (m_blade.width + 2.f * spacing) / spacing)) +
                        1;
        const auto ny = static_cast<i32>(
                          std::ceil((m_blade.length + 2.f * spacing) / dy)) +
                        1;

        vector<u32> map(static_cast<std::size_t>(nx) * ny, none);
        const auto  begin = static_cast<u32>(m_cells.size());

        for (i32 j = 0; j < ny; ++j)
            for (i32 i = 0; i < nx; ++i) {
                const float shift = (j & 1) ? 0.5f * spacing : 0.f;
                const float x = x0 + static_cast<float>(i) * spacing + shift +
                                rng.uniform(-jitter, jitter) * spacing;
                const float y = y0 + static_cast<float>(j) * dy +
                                rng.uniform(-jitter, jitter) * spacing;

                if (not m_blade.contains(x, y, 0.25f * spacing))
                    continue;

                cell c;
                c.layer = layer;
                c.group = layer;
                if (make(x, y, c))
                    map[static_cast<std::size_t>(j) * nx + i] = add_cell(c);
            }

        const auto at = [&](const i32 i, const i32 j) noexcept -> u32 {
            return (i < 0 or i >= nx or j < 0 or j >= ny)
                     ? none
                     : map[static_cast<std::size_t>(j) * nx + i];
        };

        for (i32 j = 0; j < ny; ++j)
            for (i32 i = 0; i < nx; ++i) {
                const u32 id = at(i, j);
                if (id == none)
                    continue;

                add_edge(id, at(i + 1, j));
                if (j & 1) {
                    add_edge(id, at(i, j + 1));
                    add_edge(id, at(i + 1, j + 1));
                } else {
                    add_edge(id, at(i - 1, j + 1));
                    add_edge(id, at(i, j + 1));
                }
            }

        m_layer_ranges[layer] = { begin, static_cast<u32>(m_cells.size()) };
    }

    void make_epidermis(const parameters& p,
                        const u8          layer,
                        const float       z0,
                        const float       thickness,
                        random_engine&    rng) noexcept
    {
        const float s    = p.epidermis_spacing;
        const float area = std::numbers::sqrt3_v<float> * 0.5f * s * s;

        make_lattice(
          layer, s, p.jitter, rng,
          [&](const float x, const float y, cell& c) noexcept {
              c.type   = cell_type::epidermis;
              c.pos    = { x, y, z0 + 0.5f * thickness };
              c.volume = area * thickness * 0.92f;

              // Elongated pavement cells, without stomata, above major veins.
              const auto v = nearest_vein(x, y, p.veins[0].radius + s, 2);
              if (v and v->distance <
                          radius(p, m_segments[v->segment].order) + 0.5f * s) {
                  c.shape = cell_shape::elongated_tabular;
                  c.axis  = { v->tx, v->ty, 0.f };
                  c.size  = { 1.8f * s, 0.6f * s, 0.9f * thickness };
              } else {
                  c.shape = cell_shape::lobed_tabular;
                  c.axis  = planar_axis(rng);
                  c.size  = { 1.05f * s, 1.05f * s, 0.9f * thickness };
              }
              return true;
          });
    }

    /// Random sequential placement with the one-cell spacing rule: no two
    /// stomata share a lattice edge.
    void place_stomata(const parameters& p,
                       const u8          layer,
                       const std::size_t first_edge,
                       const float       density,
                       const float       thickness,
                       const std::size_t face,
                       random_engine&    rng) noexcept
    {
        const auto [begin, end] = m_layer_ranges[layer];
        const u32  n            = end - begin;
        const auto target       = static_cast<u32>(
          std::lround(density * m_stats.blade_area_mm2));
        m_stats.stomata_target[face] = target;
        if (n == 0 or target == 0)
            return;

        // CSR adjacency of the layer from its lattice edges.
        vector<u32> start(n + 1u, 0u);
        for (std::size_t e = first_edge; e < m_edges.size(); ++e) {
            ++start[m_edges[e].a - begin + 1u];
            ++start[m_edges[e].b - begin + 1u];
        }
        for (u32 i = 1; i <= n; ++i)
            start[i] += start[i - 1u];

        vector<u32> fill(start.begin(), start.end());
        vector<u32> adjacency(start[n], 0u);
        for (std::size_t e = first_edge; e < m_edges.size(); ++e) {
            const u32 a = m_edges[e].a - begin, b = m_edges[e].b - begin;
            adjacency[fill[a]++] = b;
            adjacency[fill[b]++] = a;
        }

        vector<u32> order(n, 0u);
        for (u32 i = 0; i < n; ++i)
            order[i] = i;
        for (u32 i = n - 1u; i > 0; --i)
            std::swap(order[i], order[rng.below(i + 1u)]);

        u32 placed = 0;
        for (const u32 i : order) {
            if (placed == target)
                break;

            cell& c = m_cells[begin + i];
            if (c.shape == cell_shape::elongated_tabular)
                continue;

            bool free = true;
            for (u32 k = start[i]; k < start[i + 1u] and free; ++k)
                free = m_cells[begin + adjacency[k]].type != cell_type::stomata;
            if (not free)
                continue;

            c.type   = cell_type::stomata;
            c.shape  = cell_shape::guard_cell_pair;
            c.size   = { std::min(26.f, 0.9f * p.epidermis_spacing),
                         std::min(20.f, 0.7f * p.epidermis_spacing),
                         0.85f * thickness };
            c.volume = std::numbers::pi_v<float> / 6.f * c.size.x * c.size.y *
                       c.size.z;
            ++placed;
        }

        m_stats.stomata_placed[face] = placed;
    }

    void build_tissues(const parameters& p, random_engine& rng) noexcept
    {
        const u32  ns       = p.spongy_layers;
        const u8   abaxial  = 0;
        const auto palisade = static_cast<u8>(ns + 1u);
        const auto adaxial  = static_cast<u8>(ns + 2u);
        m_layer_ranges.assign(ns + 3u, { 0u, 0u });

        // Abaxial epidermis and its stomata.
        {
            const std::size_t first_edge = m_edges.size();
            make_epidermis(p, abaxial, 0.f, p.abaxial_epidermis_thickness, rng);
            place_stomata(p, abaxial, first_edge, p.abaxial_stomatal_density,
                          p.abaxial_epidermis_thickness, 0, rng);
        }

        // Positions of abaxial stomata, for the substomatal cavities.
        point_grid  stomata_grid;
        vector<u32> stomata;
        for (u32 i = m_layer_ranges[abaxial].first;
             i < m_layer_ranges[abaxial].second; ++i)
            if (m_cells[i].type == cell_type::stomata)
                stomata.push_back(i);
        stomata_grid.build(static_cast<u32>(stomata.size()),
                           -0.5f * m_blade.width, 0.f, 0.5f * m_blade.width,
                           m_blade.length, 100.f, [&](const u32 i) noexcept {
                               const auto& c = m_cells[stomata[i]];
                               return point2{ c.pos.x, c.pos.y };
                           });

        // Spongy mesophyll, bottom to top.
        const float ss = p.spongy_spacing;
        for (u32 k = 1; k <= ns; ++k) {
            const float z0 = p.abaxial_epidermis_thickness +
                             static_cast<float>(k - 1u) *
                               p.spongy_layer_thickness;
            const float th = p.spongy_layer_thickness;

            make_lattice(
              static_cast<u8>(k), ss, p.jitter, rng,
              [&](const float x, const float y, cell& c) noexcept {
                  const float z = z0 + th * rng.uniform(0.35f, 0.65f);
                  if (rng.uniform() < p.spongy_airspace)
                      return false;
                  if (inside_vein_tube(p, x, y, z, 0.2f * ss))
                      return false;

                  if (k == 1 and p.substomatal_cavity) {
                      bool        cavity = false;
                      const float r      = 0.45f * ss;
                      stomata_grid.for_each(x, y, r, [&](const u32 i) noexcept {
                          const auto& st = m_cells[stomata[i]];
                          if (portable::hypot(st.pos.x - x, st.pos.y - y) < r)
                              cavity = true;
                      });
                      if (cavity)
                          return false;
                  }

                  c.type   = cell_type::spongy;
                  c.shape  = cell_shape::lobed_spheroid;
                  c.pos    = { x, y, z };
                  c.axis   = planar_axis(rng);
                  c.size   = { ss * rng.uniform(0.75f, 0.95f),
                               ss * rng.uniform(0.65f, 0.9f),
                               th * rng.uniform(0.8f, 1.f) };
                  c.volume = std::numbers::pi_v<float> / 6.f * c.size.x *
                             c.size.y * c.size.z * 0.75f;
                  return true;
              });
        }

        // Palisade mesophyll: one layer of columns.
        {
            const float sp = p.palisade_spacing;
            const float z0 = m_vein_z;
            const float th = p.palisade_thickness;
            const float d  = 0.82f * sp;

            make_lattice(palisade, sp, p.jitter, rng,
                         [&](const float x, const float y, cell& c) noexcept {
                             const float z = z0 + 0.5f * th;
                             if (inside_vein_tube(p, x, y, z, 0.2f * sp))
                                 return false;

                             c.type   = cell_type::palisade;
                             c.shape  = cell_shape::column;
                             c.pos    = { x, y, z };
                             c.axis   = { 0.f, 0.f, 1.f };
                             c.size   = { 0.9f * th, d, d };
                             c.volume = std::numbers::pi_v<float> * 0.25f * d *
                                        d * 0.9f * th;
                             return true;
                         });
        }

        // Adaxial epidermis and its stomata.
        {
            const std::size_t first_edge = m_edges.size();
            make_epidermis(p, adaxial, m_vein_z + p.palisade_thickness,
                           p.adaxial_epidermis_thickness, rng);
            place_stomata(p, adaxial, first_edge, p.adaxial_stomatal_density,
                          p.adaxial_epidermis_thickness, 1, rng);
        }
    }

    //
    // Vascular bundles
    //

    /// Vogel spiral in each half disk: xylem above, phloem below.
    static void make_strands(const vein_order_parameters& v,
                             vector<strand>&              out) noexcept
    {
        out.clear();
        const float r_in   = 0.92f * (v.radius - v.sheath_thickness);
        const float golden = std::numbers::pi_v<float> * (3.f - std::sqrt(5.f));

        const auto half = [&](const u32 n, const float sign,
                              const cell_type t) noexcept {
            for (u32 k = 0; k < n; ++k) {
                const float r = r_in *
                                std::sqrt((static_cast<float>(k) + 0.5f) /
                                          static_cast<float>(n));
                const float a = std::fmod(static_cast<float>(k) * golden,
                                          std::numbers::pi_v<float>);
                out.push_back({ r * static_cast<float>(portable::cos(a)),
                                sign * r * static_cast<float>(portable::sin(a)),
                                t });
            }
        };

        half(v.xylem_strands, 1.f, cell_type::xylem);
        half(v.phloem_strands, -1.f, cell_type::phloem);
    }

    /// Pairs of strands in contact: the 3 nearest neighbours of each strand.
    static void make_strand_pairs(const vector<strand>&        s,
                                  vector<std::pair<u32, u32>>& out) noexcept
    {
        out.clear();
        const auto n = static_cast<u32>(s.size());
        for (u32 i = 0; i < n; ++i) {
            nearest_set best(3);
            for (u32 j = 0; j < n; ++j)
                if (j != i) {
                    const float du = s[i].u - s[j].u, dv = s[i].v - s[j].v;
                    best.push(du * du + dv * dv, j);
                }
            for (u32 k = 0; k < best.size; ++k)
                out.push_back(
                  { std::min(i, best.id[k]), std::max(i, best.id[k]) });
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
    }

    void build_vascular(const parameters& p) noexcept
    {
        std::array<vector<strand>, 3>              strands;
        std::array<vector<std::pair<u32, u32>>, 3> pairs;
        for (std::size_t o = 0; o < 3; ++o) {
            make_strands(p.veins[o], strands[o]);
            make_strand_pairs(strands[o], pairs[o]);
        }

        vector<float> cumulative;
        vector<u32>   previous, current;

        for (u32 path_id = 0; path_id < m_paths.size(); ++path_id) {
            const auto& path = m_paths[path_id];
            const auto  o    = static_cast<std::size_t>(path.order - 1u);
            const auto& vp   = p.veins[o];
            const auto  pts  = std::span<const point2>(m_points).subspan(
              path.first_point, path.point_count);

            cumulative.assign(pts.size(), 0.f);
            for (std::size_t i = 1; i < pts.size(); ++i)
                cumulative[i] = cumulative[i - 1] +
                                portable::hypot(pts[i].x - pts[i - 1].x,
                                                pts[i].y - pts[i - 1].y);

            // Do not grow cells inside the host vein at a junction.
            const float skip0  = path.start_host != none
                                   ? radius(p, m_paths[path.start_host].order)
                                   : 0.f;
            const float skip1  = path.end_host != none
                                   ? radius(p, m_paths[path.end_host].order)
                                   : 0.f;
            const float usable = path.length - skip0 - skip1;
            if (usable <= 0.25f * vp.cell_length)
                continue;

            // Position and tangent at arc length s (s increases in each loop).
            std::size_t seg   = 1;
            const auto  frame = [&](const float s, point2& c,
                                   point2& t) noexcept {
                while (seg + 1 < pts.size() and cumulative[seg] < s)
                    ++seg;
                const float l = cumulative[seg] - cumulative[seg - 1];
                const float f = l > 0.f
                                   ? std::clamp((s - cumulative[seg - 1]) / l,
                                                0.f, 1.f)
                                   : 0.f;
                c = { pts[seg - 1].x + f * (pts[seg].x - pts[seg - 1].x),
                      pts[seg - 1].y + f * (pts[seg].y - pts[seg - 1].y) };
                t = l > 0.f ? point2{ (pts[seg].x - pts[seg - 1].x) / l,
                                      (pts[seg].y - pts[seg - 1].y) / l }
                             : point2{ 0.f, 1.f };
            };

            // Xylem and phloem strands.
            const auto& st   = strands[o];
            const auto  n_st = static_cast<u32>(st.size());
            const float r_in = vp.radius - vp.sheath_thickness;
            const float d = 0.9f * std::sqrt(std::numbers::pi_v<float> * r_in *
                                             r_in / static_cast<float>(n_st));
            const auto  steps = std::max(
              1u, static_cast<u32>(usable / vp.cell_length));
            const float step = usable / static_cast<float>(steps);

            previous.assign(n_st, none);
            current.assign(n_st, none);
            seg = 1;
            for (u32 k = 0; k < steps; ++k) {
                point2 c, t;
                frame(skip0 + (static_cast<float>(k) + 0.5f) * step, c, t);
                const point2 nrm{ -t.y, t.x };

                for (u32 j = 0; j < n_st; ++j) {
                    cell v;
                    v.type   = st[j].type;
                    v.shape  = cell_shape::cylinder;
                    v.pos    = { c.x + st[j].u * nrm.x, c.y + st[j].u * nrm.y,
                                 m_vein_z + st[j].v };
                    v.axis   = { t.x, t.y, 0.f };
                    v.size   = { 0.95f * step, d, d };
                    v.volume = std::numbers::pi_v<float> * 0.25f * d * d *
                               v.size.x;
                    v.group      = path_id;
                    v.layer      = vascular_layer;
                    v.vein_order = path.order;
                    current[j]   = add_cell(v);
                    add_edge(previous[j], current[j]);

                    if (k == 0 and path.start_host != none)
                        m_junctions.push_back({ current[j], path.start_host });
                    if (k + 1u == steps and path.end_host != none)
                        m_junctions.push_back({ current[j], path.end_host });
                }

                for (const auto& [a, b] : pairs[o])
                    add_edge(current[a], current[b]);

                std::swap(previous, current);
            }

            // Bundle sheath rings.
            const u32   n_bs     = vp.sheath_cells;
            const float rho      = vp.radius - 0.5f * vp.sheath_thickness;
            const auto  bs_steps = std::max(
              1u, static_cast<u32>(usable / vp.sheath_length));
            const float bs_step = usable / static_cast<float>(bs_steps);
            const float arc     = 2.f * std::numbers::pi_v<float> * rho /
                              static_cast<float>(n_bs);

            previous.assign(n_bs, none);
            current.assign(n_bs, none);
            seg = 1;
            for (u32 k = 0; k < bs_steps; ++k) {
                point2 c, t;
                frame(skip0 + (static_cast<float>(k) + 0.5f) * bs_step, c, t);
                const point2 nrm{ -t.y, t.x };

                for (u32 m = 0; m < n_bs; ++m) {
                    const float phi = 2.f * std::numbers::pi_v<float> *
                                      static_cast<float>(m) /
                                      static_cast<float>(n_bs);
                    const float u = rho *
                                    static_cast<float>(portable::cos(phi));
                    const float v = rho *
                                    static_cast<float>(portable::sin(phi));

                    cell b;
                    b.type  = cell_type::bundle_sheath;
                    b.shape = cell_shape::cylinder;
                    b.pos  = { c.x + u * nrm.x, c.y + u * nrm.y, m_vein_z + v };
                    b.axis = { t.x, t.y, 0.f };
                    b.size = { 0.95f * bs_step, 0.95f * arc,
                               0.95f * vp.sheath_thickness };
                    b.volume     = b.size.x * b.size.y * b.size.z * 0.85f;
                    b.group      = path_id;
                    b.layer      = vascular_layer;
                    b.vein_order = path.order;
                    current[m]   = add_cell(b);
                    add_edge(previous[m], current[m]);

                    if (k == 0 and path.start_host != none)
                        m_junctions.push_back({ current[m], path.start_host });
                    if (k + 1u == bs_steps and path.end_host != none)
                        m_junctions.push_back({ current[m], path.end_host });
                }

                for (u32 m = 0; m < n_bs; ++m)
                    add_edge(current[m], current[(m + 1u) % n_bs]);

                std::swap(previous, current);
            }
        }
    }

    //
    // Contacts between layers, around and between veins
    //

    template<typename Filter>
    nearest_set knn(const vec3  at,
                    const bool  use_z,
                    const float r,
                    const u32   k,
                    Filter&&    filter) const noexcept
    {
        nearest_set best(k);
        const float r2 = r * r;
        m_cell_grid.for_each(at.x, at.y, r, [&](const u32 i) noexcept {
            const auto& c  = m_cells[i];
            const float dx = c.pos.x - at.x, dy = c.pos.y - at.y;
            const float dz = use_z ? c.pos.z - at.z : 0.f;
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 <= r2 and filter(i, c))
                best.push(d2, i);
        });
        return best;
    }

    /// Each cell of the finer layer touches its k nearest cells of the other
    /// layer; cells of the other layer left alone touch their nearest one.
    void connect_layers(const u8    fine,
                        const u8    coarse,
                        const float r,
                        const u32   k) noexcept
    {
        const auto [fb, fe] = m_layer_ranges[fine];
        const auto [cb, ce] = m_layer_ranges[coarse];
        if (fb == fe or cb == ce)
            return;

        vector<u8> linked(ce - cb, 0u);

        for (u32 i = fb; i < fe; ++i) {
            const auto best = knn(m_cells[i].pos, false, r, k,
                                  [&](const u32, const cell& c) noexcept {
                                      return c.layer == coarse;
                                  });
            for (u32 n = 0; n < best.size; ++n) {
                add_edge(i, best.id[n]);
                linked[best.id[n] - cb] = 1u;
            }
        }

        for (u32 i = cb; i < ce; ++i) {
            if (linked[i - cb])
                continue;
            const auto best = knn(m_cells[i].pos, false, 2.f * r, 1,
                                  [&](const u32, const cell& c) noexcept {
                                      return c.layer == fine;
                                  });
            if (best.size)
                add_edge(i, best.id[0]);
        }
    }

    float layer_spacing(const parameters& p, const u8 layer) const noexcept
    {
        const auto ns = p.spongy_layers;
        if (layer == 0 or layer == ns + 2u)
            return p.epidermis_spacing;
        if (layer == ns + 1u)
            return p.palisade_spacing;
        return p.spongy_spacing;
    }

    void connect(const parameters& p) noexcept
    {
        m_cell_grid.build(
          static_cast<u32>(m_cells.size()), -0.5f * m_blade.width - 100.f,
          -100.f, 0.5f * m_blade.width + 100.f, m_blade.length + 100.f, 30.f,
          [&](const u32 i) noexcept {
              return point2{ m_cells[i].pos.x, m_cells[i].pos.y };
          });

        // Stacked tissue layers.
        const auto ns = static_cast<u8>(p.spongy_layers);
        for (u8 lower = 0; lower <= ns + 1u; ++lower) {
            const auto  upper = static_cast<u8>(lower + 1u);
            const float sl    = layer_spacing(p, lower),
                        su    = layer_spacing(p, upper);

            if (sl == su)
                connect_layers(lower, upper, 0.75f * sl, 3);
            else if (sl < su)
                connect_layers(lower, upper, 0.6f * (sl + su), 2);
            else
                connect_layers(upper, lower, 0.6f * (sl + su), 2);
        }

        const auto is_vascular = [](const cell_type t) noexcept {
            return t == cell_type::xylem or t == cell_type::phloem;
        };

        // Bundle sheath: to the vascular cells it wraps and to the
        // surrounding mesophyll (or epidermis along the midvein).
        const float r_tissue = 0.6f *
                               std::max({ p.spongy_spacing, p.palisade_spacing,
                                          p.epidermis_spacing });
        for (u32 i = 0; i < m_cells.size(); ++i) {
            const auto& c = m_cells[i];
            if (c.type != cell_type::bundle_sheath)
                continue;

            const auto&
              vp = p.veins[static_cast<std::size_t>(c.vein_order - 1u)];
            const float r_in  = vp.radius + 0.6f * std::max(vp.cell_length,
                                                            vp.sheath_length);
            const auto  inner = knn(
              c.pos, true, r_in, 2, [&](const u32, const cell& o) noexcept {
                  return o.group == c.group and is_vascular(o.type);
              });
            for (u32 n = 0; n < inner.size; ++n)
                add_edge(i, inner.id[n]);

            const auto outer = knn(c.pos, true, vp.sheath_thickness + r_tissue,
                                   3, [&](const u32, const cell& o) noexcept {
                                       return o.layer != vascular_layer;
                                   });
            for (u32 n = 0; n < outer.size; ++n)
                add_edge(i, outer.id[n]);
        }

        // Vein junctions: the end cells of a vein touch the same cell type in
        // the host vein (xylem to xylem, phloem to phloem, sheath to sheath).
        for (const auto& [id, host] : m_junctions) {
            const auto& c = m_cells[id];
            const float r = radius(p, m_paths[host].order) +
                            radius(p, c.vein_order) + 40.f;

            auto best = knn(c.pos, true, r, 1,
                            [&](const u32, const cell& o) noexcept {
                                return o.group == host and o.type == c.type;
                            });
            if (best.size == 0)
                best = knn(c.pos, true, 1.5f * r, 1,
                           [&](const u32, const cell& o) noexcept {
                               return o.layer == vascular_layer and
                                      o.group != c.group and o.type == c.type;
                           });
            if (best.size)
                add_edge(id, best.id[0]);
        }
    }

    //
    // Deduplication, connectivity repair, statistics
    //

    void sort_edges() noexcept
    {
        std::sort(m_edges.begin(), m_edges.end(),
                  [](const edge& l, const edge& r) noexcept {
                      return l.a < r.a or (l.a == r.a and l.b < r.b);
                  });
        m_edges.erase(std::unique(m_edges.begin(), m_edges.end()),
                      m_edges.end());
    }

    void finalize(const parameters& p) noexcept
    {
        sort_edges();

        const auto n = static_cast<u32>(m_cells.size());

        vector<u32> start(n + 1u, 0u);
        for (const auto& e : m_edges) {
            ++start[e.a + 1u];
            ++start[e.b + 1u];
        }
        for (u32 i = 1; i <= n; ++i)
            start[i] += start[i - 1u];

        vector<u32> fill(start.begin(), start.end());
        vector<u32> adjacency(start[n], 0u);
        for (const auto& e : m_edges) {
            adjacency[fill[e.a]++] = e.b;
            adjacency[fill[e.b]++] = e.a;
        }

        // Connected components (breadth-first search).
        vector<u32> component(n, none);
        vector<u32> sizes;
        vector<u32> queue;
        queue.reserve(n);
        for (u32 s = 0; s < n; ++s) {
            if (component[s] != none)
                continue;

            const auto id = static_cast<u32>(sizes.size());
            sizes.push_back(0u);
            queue.clear();
            queue.push_back(s);
            component[s] = id;
            for (std::size_t h = 0; h < queue.size(); ++h) {
                const u32 u = queue[h];
                ++sizes[id];
                for (u32 k = start[u]; k < start[u + 1u]; ++k)
                    if (component[adjacency[k]] == none) {
                        component[adjacency[k]] = id;
                        queue.push_back(adjacency[k]);
                    }
            }
        }

        m_stats.components_before_repair = static_cast<u32>(sizes.size());

        // Link every small component to the main one through its closest cell.
        if (sizes.size() > 1) {
            const auto main = static_cast<u32>(
              std::max_element(sizes.begin(), sizes.end()) - sizes.begin());

            vector<u8> done(sizes.size(), 0u);
            done[main] = 1u;
            for (u32 i = 0; i < n; ++i) {
                if (done[component[i]])
                    continue;
                done[component[i]] = 1u;

                for (float r = 40.f; r < 1.0e5f; r *= 2.f) {
                    const auto best = knn(
                      m_cells[i].pos, true, r, 1,
                      [&](const u32 j, const cell&) noexcept {
                          return component[j] == main;
                      });
                    if (best.size) {
                        add_edge(i, best.id[0]);
                        ++m_stats.repair_edges;
                        break;
                    }
                }
            }
            sort_edges();
        }

        for (const auto& c : m_cells)
            ++m_stats.cells_per_type[ordinal(c.type)];

        m_stats.cells        = m_cells.size();
        m_stats.edges        = m_edges.size();
        m_stats.blade_length = m_blade.length;
        m_stats.blade_width  = m_blade.width;
        m_stats.thickness    = m_thickness;
        (void)p;
    }

    vector<cell>&               m_cells;
    vector<edge>&               m_edges;
    vector<vein_path>&          m_paths;
    vector<point2>&             m_points;
    blade&                      m_blade;
    statistics&                 m_stats;
    vector<segment>             m_segments;
    segment_grid                m_segment_grid;
    point_grid                  m_cell_grid;
    vector<std::pair<u32, u32>> m_layer_ranges;
    vector<junction>            m_junctions;
    float                       m_vein_z      = 0.f;
    float                       m_thickness   = 0.f;
    float                       m_vein_length = 0.f;
};

status leaf_graph::generate(const parameters& p) noexcept
{
    if (not builder::valid(p))
        return make_error(std::errc::invalid_argument);

    builder(*this).generate(p);
    return success();
}

/// Writes `strict graph <name> { ... }`. Irritator reads `class` (component
/// path `reg:dir:file`), `pos` and `area`; the geometry attributes are kept
/// for Graphviz, Python or Unreal Engine tools and ignored by Irritator.
status write_dot(const leaf_graph&     g,
                 std::FILE*            out,
                 const output_options& opt) noexcept
{
    if (out == nullptr)
        return make_error(std::errc::io_error);

    const float s         = opt.unit_scale;
    const int   precision = s < 0.01f ? 4 : 2;

    buffered_writer w(out);
    w.put("strict graph ");
    w.put(opt.graph_name);
    w.put(" {\n");

    const auto cells = g.cells();
    for (std::size_t i = 0; i < cells.size(); ++i) {
        const auto& c = cells[i];
        w.put("  ");
        w.put(static_cast<u64>(i));
        w.put(" [class=\"");
        w.put(opt.class_prefix);
        w.put(opt.class_names[ordinal(c.type)]);
        w.put(opt.class_suffix);
        w.put("\", pos=\"");
        w.put(c.pos.x * s, precision);
        w.put(",");
        w.put(c.pos.y * s, precision);
        w.put(",");
        w.put(c.pos.z * s, precision);
        w.put("\", area=\"");
        w.put(equivalent_radius(c) * s, precision);
        w.put("\"");

        if (opt.geometry) {
            w.put(", shape=\"");
            w.put(cell_shape_names[ordinal(c.shape)]);
            w.put("\", size=\"");
            w.put(c.size.x * s, precision);
            w.put(",");
            w.put(c.size.y * s, precision);
            w.put(",");
            w.put(c.size.z * s, precision);
            w.put("\", axis=\"");
            w.put(c.axis.x, 3);
            w.put(",");
            w.put(c.axis.y, 3);
            w.put(",");
            w.put(c.axis.z, 3);
            w.put("\", volume=\"");
            w.put(c.volume * s * s * s, s < 0.01f ? 9 : 1);
            w.put("\", layer=\"");
            w.put(static_cast<u64>(c.layer));
            w.put("\"");
        }
        w.put("];\n");
    }

    for (const auto& e : g.edges()) {
        w.put("  ");
        w.put(static_cast<u64>(e.a));
        w.put(" -- ");
        w.put(static_cast<u64>(e.b));
        w.put(";\n");
    }

    w.put("}\n");
    w.flush();

    return w.ok() ? success() : make_error(std::errc::io_error);
}

/// One line per cell, for mesh generation in Unreal Engine or analysis.
status write_csv(const leaf_graph&     g,
                 std::FILE*            out,
                 const output_options& opt) noexcept
{
    if (out == nullptr)
        return make_error(std::errc::io_error);

    const float s         = opt.unit_scale;
    const int   precision = s < 0.01f ? 4 : 2;

    buffered_writer w(out);
    w.put("id,type,x,y,z,size_x,size_y,size_z,axis_x,axis_y,axis_z,volume,"
          "radius,shape,layer,vein_order,group\n");

    const auto cells = g.cells();
    for (std::size_t i = 0; i < cells.size(); ++i) {
        const auto& c = cells[i];
        w.put(static_cast<u64>(i));
        w.put(",");
        w.put(cell_type_names[ordinal(c.type)]);
        for (const float v :
             { c.pos.x, c.pos.y, c.pos.z, c.size.x, c.size.y, c.size.z }) {
            w.put(",");
            w.put(v * s, precision);
        }
        for (const float v : { c.axis.x, c.axis.y, c.axis.z }) {
            w.put(",");
            w.put(v, 3);
        }
        w.put(",");
        w.put(c.volume * s * s * s, s < 0.01f ? 9 : 1);
        w.put(",");
        w.put(equivalent_radius(c) * s, precision);
        w.put(",");
        w.put(cell_shape_names[ordinal(c.shape)]);
        w.put(",");
        w.put(static_cast<u64>(c.layer));
        w.put(",");
        w.put(static_cast<u64>(c.vein_order));
        w.put(",");
        w.put(static_cast<u64>(c.group == none ? 0u : c.group));
        w.put("\n");
    }

    w.flush();
    return w.ok() ? success() : make_error(std::errc::io_error);
}

status write_dot(const leaf_graph&     g,
                 file&                 out,
                 const output_options& opt) noexcept
{
    return write_dot(g, out.to_file(), opt);
}

status write_csv(const leaf_graph&     g,
                 file&                 out,
                 const output_options& opt) noexcept
{
    return write_csv(g, out.to_file(), opt);
}

} // namespace irt::leaf
