// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "stats.hpp"
#include "dama.hpp"

#include <irritator/format.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <system_error>

namespace irt::dama {

/* * * * * * * * *
 *
 * Statistics
 *
 * * * * * * * * */

mean_sd compute_mean_sd(std::span<const double> values) noexcept
{
    mean_sd r;
    double  sum = 0.0;
    for (const auto v : values)
        if (not std::isnan(v)) {
            sum += v;
            ++r.n;
        }

    if (r.n == 0) {
        r.mean = std::numeric_limits<double>::quiet_NaN();
        r.sd   = std::numeric_limits<double>::quiet_NaN();
        return r;
    }

    r.mean = sum / static_cast<double>(r.n);
    if (r.n < 2) {
        r.sd = std::numeric_limits<double>::quiet_NaN();
        return r;
    }

    double sq = 0.0;
    for (const auto v : values)
        if (not std::isnan(v))
            sq += (v - r.mean) * (v - r.mean);
    r.sd = std::sqrt(sq / static_cast<double>(r.n - 1));
    return r;
}

/// The continued fraction of Lentz converges quickly for
/// x < (a + 1) / (a + b + 2): the symmetry I_x(a, b) = 1 - I_{1-x}(b, a)
/// covers the other side.
double incomplete_beta(const double a, const double b, const double x) noexcept
{
    if (x <= 0.0)
        return 0.0;
    if (x >= 1.0)
        return 1.0;

    if (x > (a + 1.0) / (a + b + 2.0))
        return 1.0 - incomplete_beta(b, a, 1.0 - x);

    const auto front = std::exp(std::lgamma(a + b) - std::lgamma(a) -
                                std::lgamma(b) + a * std::log(x) +
                                b * std::log1p(-x));

    constexpr double tiny = 1e-300;
    double           f = 1.0, c = 1.0, d = 0.0;
    for (int i = 0; i <= 400; ++i) {
        const int m         = i / 2;
        double    numerator = 0.0;
        if (i == 0)
            numerator = 1.0;
        else if (i % 2 == 0)
            numerator = (m * (b - m) * x) /
                        ((a + 2.0 * m - 1.0) * (a + 2.0 * m));
        else
            numerator = -((a + m) * (a + b + m) * x) /
                        ((a + 2.0 * m) * (a + 2.0 * m + 1.0));

        d = 1.0 + numerator * d;
        d = std::abs(d) < tiny ? tiny : d;
        d = 1.0 / d;
        c = 1.0 + numerator / c;
        c = std::abs(c) < tiny ? tiny : c;

        const auto cd = c * d;
        f *= cd;
        if (std::abs(1.0 - cd) < 1e-14)
            break;
    }

    return front * (f - 1.0) / a;
}

/// P(|T| > |t|) = I_x(df / 2, 1 / 2) with x = df / (df + t^2).
double t_sf(const double t, const double df) noexcept
{
    const auto two_sided = incomplete_beta(df / 2.0, 0.5, df / (df + t * t));
    return t >= 0.0 ? two_sided / 2.0 : 1.0 - two_sided / 2.0;
}

double t_quantile(const double p, const double df) noexcept
{
    if (p == 0.5)
        return 0.0;
    if (p < 0.5)
        return -t_quantile(1.0 - p, df);

    const auto target = 1.0 - p;
    double     lo = 0.0, hi = 1.0;
    while (t_sf(hi, df) > target and hi < 1e300)
        hi *= 2.0;

    for (int i = 0; i < 200; ++i) {
        const auto mid                     = (lo + hi) / 2.0;
        (t_sf(mid, df) > target ? lo : hi) = mid;
    }

    return (lo + hi) / 2.0;
}

double half_width_95(const mean_sd& s) noexcept
{
    if (s.n < 2)
        return std::numeric_limits<double>::quiet_NaN();

    const auto n = static_cast<double>(s.n);
    return t_quantile(0.975, n - 1.0) * s.sd / std::sqrt(n);
}

/// The terms are summed in log space: C(100, 5) / 2^100 underflows the
/// direct product of the factorials.
double sign_test(const int better, const int nz) noexcept
{
    if (nz <= 0)
        return 1.0;

    const auto k  = std::min(better, nz - better);
    const auto n  = static_cast<double>(nz);
    const auto lt = [n](const int i) {
        return std::lgamma(n + 1.0) - std::lgamma(i + 1.0) -
               std::lgamma(n - i + 1.0) - n * std::log(2.0);
    };

    const auto max = lt(k);
    double     sum = 0.0;
    for (int i = 0; i <= k; ++i)
        sum += std::exp(lt(i) - max);

    return std::min(1.0, std::exp(std::log(2.0) + max + std::log(sum)));
}

void holm(std::span<const double> p, std::span<double> adjusted) noexcept
{
    debug::ensure(p.size() == adjusted.size());

    vector<std::size_t> order(p.size(), 0u);
    for (std::size_t i = 0; i < order.size(); ++i)
        order[i] = i;
    std::sort(order.begin(), order.end(), [&](const auto a, const auto b) {
        return p[a] < p[b] or (p[a] == p[b] and a < b);
    });

    const auto m       = static_cast<double>(p.size());
    double     running = 0.0;
    for (std::size_t r = 0; r < order.size(); ++r) {
        const auto v       = std::min(1.0,
                                      (m - static_cast<double>(r)) * p[order[r]]);
        running            = std::max(running, v);
        adjusted[order[r]] = running;
    }
}

double quantile(std::span<const double> sorted, const double p) noexcept
{
    if (sorted.empty())
        return std::numeric_limits<double>::quiet_NaN();

    const auto h  = p * static_cast<double>(sorted.size() - 1u);
    const auto lo = static_cast<std::size_t>(std::floor(h));
    const auto hi = std::min(lo + 1u, sorted.size() - 1u);
    return sorted[lo] +
           (h - static_cast<double>(lo)) * (sorted[hi] - sorted[lo]);
}

wilcoxon_result wilcoxon(std::span<const double> d) noexcept
{
    vector<double> a(static_cast<int>(d.size()), reserve_tag);
    for (const auto v : d)
        if (v != 0.0 and not std::isnan(v))
            a.emplace_back(v);

    wilcoxon_result r;
    r.n = static_cast<std::size_t>(a.size());
    if (r.n == 0u)
        return r;

    std::sort(a.begin(), a.end(), [](const auto x, const auto y) {
        return std::abs(x) < std::abs(y);
    });

    double ties = 0.0;
    for (std::size_t i = 0; i < r.n;) {
        auto j = i + 1u;
        while (j < r.n and std::abs(a[j]) == std::abs(a[i]))
            ++j;

        const auto t    = static_cast<double>(j - i);
        const auto rank = static_cast<double>(i + j + 1u) / 2.0;
        for (auto k = i; k < j; ++k)
            if (a[k] > 0.0)
                r.w_plus += rank;
        ties += t * t * t - t;
        i = j;
    }

    const auto n    = static_cast<double>(r.n);
    const auto mean = n * (n + 1.0) / 4.0;
    const auto var  = n * (n + 1.0) * (2.0 * n + 1.0) / 24.0 - ties / 48.0;
    if (var <= 0.0)
        return r;

    r.z = (r.w_plus - mean) / std::sqrt(var);
    r.p = std::min(1.0, std::erfc(std::abs(r.z) / std::sqrt(2.0)));
    return r;
}

namespace {

u64 splitmix64(u64& state) noexcept
{
    auto z = (state += 0x9E3779B97F4A7C15ull);
    z      = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z      = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

} // namespace

interval bootstrap_mean_95(std::span<const double> d,
                           const int               resamples,
                           const u64               seed) noexcept
{
    constexpr auto nan = std::numeric_limits<double>::quiet_NaN();
    if (d.empty() or resamples <= 1)
        return interval{ nan, nan };

    vector<double> means(resamples, reserve_tag);
    u64            state = seed;
    const auto     n     = static_cast<u64>(d.size());

    // The modulo bias, n / 2^64, is far below the resampling noise.
    for (int b = 0; b < resamples; ++b) {
        double sum = 0.0;
        for (u64 i = 0; i < n; ++i)
            sum += d[static_cast<std::size_t>(splitmix64(state) % n)];
        means.emplace_back(sum / static_cast<double>(n));
    }

    std::sort(means.begin(), means.end());
    return interval{ quantile(means, 0.025), quantile(means, 0.975) };
}

interval wilson_95(const double proportion, const double n) noexcept
{
    constexpr auto z = 1.959963984540054;
    if (not(n > 0.0))
        return interval{ std::numeric_limits<double>::quiet_NaN(),
                         std::numeric_limits<double>::quiet_NaN() };

    const auto z2     = z * z;
    const auto center = (proportion + z2 / (2.0 * n)) / (1.0 + z2 / n);
    const auto half   = z / (1.0 + z2 / n) *
                      std::sqrt(proportion * (1.0 - proportion) / n +
                                z2 / (4.0 * n * n));
    return interval{ std::max(0.0, center - half),
                     std::min(1.0, center + half) };
}

/* * * * * * * * *
 *
 * CSV
 *
 * * * * * * * * */

expected<csv_table> csv_table::parse(
  const std::string_view text,
  const std::string_view merge_column) noexcept
{
    csv_table t;
    if (not t.m_chars.reserve(text.size() + 1024))
        return make_error(std::errc::not_enough_memory);

    vector<range> row;
    std::size_t   merge     = npos;
    bool          has_title = false;
    std::size_t   i         = 0;
    const auto    n         = text.size();

    const auto push = [&](const char c) { t.m_chars.emplace_back(c); };
    const auto size = [&]() { return static_cast<u32>(t.m_chars.size()); };

    while (i < n) {
        row.clear();

        for (;;) {
            range r{ .offset = size(), .size = 0 };

            if (i < n and text[i] == '"') {
                ++i;
                while (i < n) {
                    if (text[i] == '"') {
                        if (i + 1 < n and text[i + 1] == '"') {
                            push('"');
                            i += 2;
                        } else {
                            ++i;
                            break;
                        }
                    } else {
                        push(text[i]);
                        ++i;
                    }
                }
            }

            while (i < n and text[i] != ',' and text[i] != '\n' and
                   text[i] != '\r')
                push(text[i++]);

            r.size = size() - r.offset;
            row.emplace_back(r);

            if (i < n and text[i] == ',') {
                ++i;
                continue;
            }

            if (i < n and text[i] == '\r')
                ++i;
            if (i < n and text[i] == '\n')
                ++i;
            break;
        }

        if (row.size() == 1 and row[0].size == 0)
            continue;

        if (not has_title) {
            for (const auto& r : row)
                t.m_fields.emplace_back(r);
            t.m_columns = row.size();
            has_title   = true;
            merge       = t.column(merge_column);
            continue;
        }

        if (row.size() < t.m_columns)
            return make_error(std::errc::invalid_argument);

        if (row.size() > t.m_columns) {
            if (merge == npos)
                return make_error(std::errc::invalid_argument);

            const auto extra = row.size() - t.m_columns;
            range      merged{ .offset = size(), .size = 0 };
            for (std::size_t j = merge; j <= merge + extra; ++j) {
                if (j != merge)
                    push(',');
                for (u32 c = 0; c < row[j].size; ++c) {
                    const char ch = t.m_chars[row[j].offset + c];
                    push(ch);
                }
            }
            merged.size = size() - merged.offset;

            for (std::size_t j = 0; j < row.size(); ++j) {
                if (j == merge)
                    t.m_fields.emplace_back(merged);
                else if (j < merge or j > merge + extra)
                    t.m_fields.emplace_back(row[j]);
            }
        } else {
            for (const auto& r : row)
                t.m_fields.emplace_back(r);
        }

        ++t.m_rows;
    }

    if (not has_title)
        return make_error(std::errc::invalid_argument);

    return t;
}

expected<csv_table> csv_table::read(
  file&                  f,
  const std::string_view merge_column) noexcept
{
    const auto buffer = f.read_entire_file();
    if (buffer.empty())
        return make_error(std::errc::io_error);

    return parse(std::string_view(buffer.data(), buffer.size()), merge_column);
}

std::size_t csv_table::column(const std::string_view name) const noexcept
{
    if (name.empty())
        return npos;

    for (std::size_t c = 0; c < m_columns; ++c)
        if (header(c) == name)
            return c;

    return npos;
}

std::string_view csv_table::view(const range& r) const noexcept
{
    return std::string_view(m_chars.data() + r.offset, r.size);
}

std::string_view csv_table::header(const std::size_t col) const noexcept
{
    return view(m_fields[col]);
}

std::string_view csv_table::field(const std::size_t row,
                                  const std::size_t col) const noexcept
{
    return view(m_fields[(row + 1) * m_columns + col]);
}

// The libc++ of Apple has no std::from_chars for the floating points.
static bool parse_real(const std::string_view str, double& value) noexcept
{
#if defined(__cpp_lib_to_chars)
    const auto end = str.data() + str.size();
    const auto ret = std::from_chars(str.data(), end, value);
    return ret.ec == std::errc{} and ret.ptr == end;
#else
    std::array<char, 64> buffer{};
    if (str.size() >= buffer.size())
        return false;

    std::memcpy(buffer.data(), str.data(), str.size());
    char* end = nullptr;
    value     = std::strtod(buffer.data(), &end);
    return end == buffer.data() + str.size();
#endif
}

double csv_table::number(const std::size_t row,
                         const std::size_t col) const noexcept
{
    constexpr auto nan = std::numeric_limits<double>::quiet_NaN();

    auto str = field(row, col);
    while (not str.empty() and str.front() == ' ')
        str.remove_prefix(1);
    while (not str.empty() and str.back() == ' ')
        str.remove_suffix(1);

    if (str.empty() or str == "nan" or str == "-nan")
        return nan;

    double v = 0.0;
    return parse_real(str, v) ? v : nan;
}

/* * * * * * * * *
 *
 * Summaries
 *
 * * * * * * * * */

namespace {

constexpr auto nan = std::numeric_limits<double>::quiet_NaN();

struct group {
    std::string_view name;
    vector<u32>      rows;
};

vector<group> group_by(const csv_table& csv, const std::size_t col) noexcept
{
    vector<group> groups;
    for (std::size_t r = 0; r < csv.rows(); ++r) {
        const auto name = csv.field(r, col);
        auto       it   = std::find_if(groups.begin(), groups.end(),
                                       [&](const auto& g) { return g.name == name; });
        if (it == groups.end()) {
            groups.emplace_back(group{ .name = name, .rows = {} });
            it = groups.end() - 1;
        }
        it->rows.emplace_back(static_cast<u32>(r));
    }
    return groups;
}

const group* find(const vector<group>&   groups,
                  const std::string_view name) noexcept
{
    for (const auto& g : groups)
        if (g.name == name)
            return &g;
    return nullptr;
}

double column_mean(const csv_table&  csv,
                   const group&      g,
                   const std::size_t col) noexcept
{
    double      sum = 0.0;
    std::size_t n   = 0;
    for (const auto r : g.rows)
        if (const auto v = csv.number(r, col); not std::isnan(v)) {
            sum += v;
            ++n;
        }
    return n ? sum / static_cast<double>(n) : nan;
}

/// The columns are located by their names, never by their positions.
template<std::size_t N>
bool find_columns(const csv_table& csv,
                  const std::string_view (&names)[N],
                  std::size_t (&cols)[N]) noexcept
{
    for (std::size_t i = 0; i < N; ++i) {
        cols[i] = csv.column(names[i]);
        if (cols[i] == csv_table::npos)
            return false;
    }
    return true;
}

enum closed_loop_column : std::size_t {
    c_configuration,
    c_parameter,
    c_seed,
    c_failed,
    c_error_code,
    c_inner_error_code,
    c_U,
    c_L_before,
    c_L_burst,
    c_L_after,
    c_frac_mu2,
    c_switches,
    c_decisions,
    c_reset,
    c_run,
    c_inner_transitions,
    c_choices_before,
    c_choices_burst,
    c_choices_after,
    c_decision_mean,
    c_decision_sd,
    c_decision_max,
    c_failure_time,
    c_lambda_min,
    c_lambda_max,
    c_active_projections,
    c_td_min,
    c_count
};

constexpr std::string_view closed_loop_names[c_count] = {
    "configuration",
    "parameter",
    "seed",
    "failed",
    "error_code",
    "inner_error_code",
    "U",
    "L_before",
    "L_burst",
    "L_after",
    "frac_mu2",
    "switches",
    "decisions",
    "reset_ms_per_decision",
    "run_ms_per_decision",
    "inner_transitions_per_decision",
    "choices_before",
    "choices_burst",
    "choices_after",
    "decision_ms_mean",
    "decision_ms_sd",
    "decision_ms_max",
    "failure_time",
    "lambda_min",
    "lambda_max",
    "active_projections",
    "td_min",
};

/// The planned comparisons of the article, in the order of table 13.
constexpr std::string_view planned[][2] = {
    { "dama_policy", "hysteresis_3_1" },
    { "dama_policy", "hysteresis_best" },
    { "dama_policy_grid", "hysteresis_best_31_130" },
    { "dama_policy", "belief_threshold" },
    { "dama_policy", "belief_threshold_best" },
    { "dama_policy_grid", "belief_threshold_best_31_130" },
    { "dama_policy", "dama_policy_no_omega_b" },
    { "dama_policy_no_omega_b", "hysteresis_3_1" },
    { "dama", "hysteresis_3_1" },
    { "grad_with_C", "dama" },
};

/// The ablations of the second review on 100 replications, in the order of
/// their table.
constexpr std::string_view ablations_100[] = {
    "dama_empty",
    "no_omega_b",
    "no_omega_theta",
    "dama_no_omega_theta",
    "mu1",
    "mu2",
    "hysteresis_5_2",
    "hysteresis_8_3",
    "dama_policy_no_nbel",
    "dama_policy_no_omega_theta",
    "dama_policy_R30",
    "dama_policy_h20",
    "dama_policy_h200",
};

/// The ablations extended from the 30 replications of the first review:
/// tables 10 and 16 keep their seeds 1 to 30.
constexpr std::string_view extended_from_30[] = {
    "dama_empty", "no_omega_b",     "no_omega_theta", "mu1",
    "mu2",        "hysteresis_5_2", "hysteresis_8_3",
};

/// The second family of comparisons. dama_policy - dama_policy_no_omega_b
/// belongs to the family of table 13 and is not repeated.
constexpr std::string_view planned_ablations[][2] = {
    { "dama_policy", "dama_policy_no_nbel" },
    { "dama_policy", "dama_policy_no_omega_theta" },
    { "dama_policy", "dama_policy_R30" },
    { "dama_policy", "dama_policy_h20" },
    { "dama_policy", "dama_policy_h200" },
    { "dama_policy", "dama_policy_T16" },
    { "dama", "dama_empty" },
    { "dama", "no_omega_b" },
    { "dama", "no_omega_theta" },
    { "dama", "dama_no_omega_theta" },
};

bool contains(std::span<const std::string_view> names,
              const std::string_view            name) noexcept
{
    return std::find(names.begin(), names.end(), name) != names.end();
}

group first_seeds(const csv_table&  csv,
                  const group&      g,
                  const std::size_t seed,
                  const double      last) noexcept
{
    group first{ .name = g.name, .rows = {} };
    for (const auto r : g.rows)
        if (csv.number(r, seed) <= last)
            first.rows.emplace_back(r);
    return first;
}

constexpr std::string_view policy_configurations[] = {
    "dama_policy",
    "dama_policy_no_omega_b",
    "dama_policy_grid",
};

int count_failures(const csv_table&  csv,
                   const group&      g,
                   const std::size_t failed) noexcept
{
    int n = 0;
    for (const auto r : g.rows)
        n += csv.number(r, failed) == 1.0;
    return n;
}

/// The configurations of the 30 replications of the article (table 11),
/// in its order. dama, hysteresis_3_1 and halving_with_C give the same
/// replications as in table 10 on these seeds.
constexpr std::string_view configurations_30[] = {
    "dama",
    "dama_empty",
    "no_omega_b",
    "no_omega_theta",
    "dama_W10",
    "dama_W50",
    "no_bounds",
    "halving_with_C",
    "hysteresis_3_1",
    "hysteresis_5_2",
    "hysteresis_8_3",
    "mu2",
    "mu1",
};

configuration_summary summarize_configuration(
  const csv_table& csv,
  const group&     g,
  const std::size_t (&c)[c_count]) noexcept
{
    vector<double> u(g.rows.size(), reserve_tag);
    for (const auto r : g.rows)
        u.emplace_back(csv.number(r, c[c_U]));
    const auto m = compute_mean_sd(u);

    return configuration_summary{
        .name        = name_string(g.name),
        .n           = m.n,
        .U           = m.mean,
        .U_half      = half_width_95(m),
        .L_before    = column_mean(csv, g, c[c_L_before]),
        .L_burst     = column_mean(csv, g, c[c_L_burst]),
        .L_after     = column_mean(csv, g, c[c_L_after]),
        .frac_mu2    = column_mean(csv, g, c[c_frac_mu2]),
        .switches    = column_mean(csv, g, c[c_switches]),
        .decision_ms = column_mean(csv, g, c[c_decision_mean])
    };
}

void summarize_configurations(const csv_table&     csv,
                              const vector<group>& groups,
                              const std::size_t (&c)[c_count],
                              closed_loop_summary& s) noexcept
{
    for (const auto& g : groups)
        if (g.rows.size() > 30u and not contains(ablations_100, g.name) and
            count_failures(csv, g, c[c_failed]) == 0)
            s.configurations.emplace_back(summarize_configuration(csv, g, c));

    for (const auto name : configurations_30) {
        const auto* g = find(groups, name);
        if (not g)
            continue;

        const auto first = first_seeds(csv, *g, c[c_seed], 30.0);
        if (not first.rows.empty() and
            count_failures(csv, first, c[c_failed]) == 0)
            s.configurations_30.emplace_back(
              summarize_configuration(csv, first, c));
    }

    for (const auto name : ablations_100)
        if (const auto* g = find(groups, name); g)
            s.ablations.emplace_back(summarize_configuration(csv, *g, c));
}

vector<comparison_summary> compare_pairs(
  const csv_table&     csv,
  const vector<group>& groups,
  const std::size_t (&c)[c_count],
  std::span<const std::string_view[2]> pairs) noexcept
{
    vector<comparison_summary> v;
    for (const auto& pair : pairs) {
        const auto* a = find(groups, pair[0]);
        const auto* b = find(groups, pair[1]);
        if (not a or not b)
            continue;

        vector<double> x(a->rows.size(), reserve_tag);
        vector<double> y(a->rows.size(), reserve_tag);
        vector<double> d(a->rows.size(), reserve_tag);
        for (const auto ra : a->rows) {
            const auto seed = csv.number(ra, c[c_seed]);
            const auto ua   = csv.number(ra, c[c_U]);
            if (std::isnan(ua))
                continue;

            for (const auto rb : b->rows) {
                const auto ub = csv.number(rb, c[c_U]);
                if (csv.number(rb, c[c_seed]) == seed and not std::isnan(ub)) {
                    x.emplace_back(ua);
                    y.emplace_back(ub);
                    d.emplace_back(ua - ub);
                    break;
                }
            }
        }

        const auto t = compare(x, y);
        std::sort(d.begin(), d.end());
        v.emplace_back(
          comparison_summary{ .first       = name_string(pair[0]),
                              .second      = name_string(pair[1]),
                              .n           = t.n,
                              .mean        = t.mean,
                              .half        = t.half,
                              .better      = t.wins,
                              .nz          = t.wins + t.losses,
                              .p_t         = t.p_t,
                              .p_sign      = t.p_sign,
                              .p_holm      = 1.0,
                              .median      = quantile(d, 0.5),
                              .q1          = quantile(d, 0.25),
                              .q3          = quantile(d, 0.75),
                              .signed_rank = wilcoxon(d),
                              .bootstrap   = bootstrap_mean_95(
                                d, bootstrap_resamples, bootstrap_seed) });
    }

    vector<double> p(v.size(), reserve_tag);
    for (const auto& cmp : v)
        p.emplace_back(cmp.p_t);
    vector<double> adjusted(v.size(), 0.0);
    holm(p, adjusted);
    for (std::size_t i = 0; i < v.size(); ++i)
        v[i].p_holm = adjusted[i];

    return v;
}

void summarize_comparisons(const csv_table&     csv,
                           const vector<group>& groups,
                           const std::size_t (&c)[c_count],
                           closed_loop_summary& s) noexcept
{
    s.comparisons          = compare_pairs(csv, groups, c, planned);
    s.ablation_comparisons = compare_pairs(csv, groups, c, planned_ablations);
}

/// The grid configuration names its pairs in its parameter, the others use
/// the policies of the article.
name_string policy_labels(const std::string_view parameter) noexcept
{
    name_string labels("mu1 mu2");
    if (parameter.starts_with("(")) {
        labels.append(" ");
        labels.append(parameter);
        return labels;
    }

    for (std::size_t i = 2; i < std::size(policy_up); ++i) {
        char       buffer[16];
        const auto ret = fmt::format_to_n(buffer, sizeof(buffer), " ({},{})",
                                          policy_up[i], policy_down[i]);
        labels.append(
          std::string_view(buffer, std::min(ret.size, sizeof(buffer))));
    }
    return labels;
}

void summarize_choices(const csv_table&     csv,
                       const vector<group>& groups,
                       const std::size_t (&c)[c_count],
                       closed_loop_summary& s) noexcept
{
    const std::size_t phases[3] = { c[c_choices_before], c[c_choices_burst],
                                    c[c_choices_after] };

    for (const auto name : policy_configurations) {
        const auto* g = find(groups, name);
        if (not g or g->rows.empty())
            continue;

        choice_summary ch;
        ch.name   = name_string(name);
        ch.labels = policy_labels(csv.field(g->rows[0], c[c_parameter]));
        double counts[3][max_choices]{};

        for (const auto r : g->rows) {
            for (int p = 0; p < 3; ++p) {
                auto        str = csv.field(r, phases[p]);
                std::size_t j   = 0;
                while (not str.empty() and j < max_choices) {
                    while (not str.empty() and str.front() == ' ')
                        str.remove_prefix(1);
                    if (str.empty())
                        break;

                    long long  v   = 0;
                    const auto ret = std::from_chars(
                      str.data(), str.data() + str.size(), v);
                    if (ret.ec != std::errc{})
                        break;
                    counts[p][j++] += static_cast<double>(v);
                    str.remove_prefix(
                      static_cast<std::size_t>(ret.ptr - str.data()));
                }
                ch.policies = std::max(ch.policies, j);
            }
        }

        for (int p = 0; p < 3; ++p) {
            for (std::size_t j = 0; j < ch.policies; ++j)
                ch.decisions[p] += counts[p][j];
            for (std::size_t j = 0; j < ch.policies; ++j)
                ch.percent[p][j] = ch.decisions[p] > 0
                                     ? 100.0 * counts[p][j] / ch.decisions[p]
                                     : nan;
        }

        s.choices.emplace_back(ch);
    }
}

/// The extrema of the values not NaN, NaN without value.
struct min_max {
    double min = nan;
    double max = nan;

    void add(const double v) noexcept
    {
        min = std::fmin(min, v);
        max = std::fmax(max, v);
    }
};

void summarize_failures(const csv_table&     csv,
                        const vector<group>& groups,
                        const std::size_t (&c)[c_count],
                        closed_loop_summary& s) noexcept
{
    for (const auto& g : groups) {
        if (not g.name.starts_with("grad_") and
            not g.name.starts_with("halving_"))
            continue;

        failure_summary f;
        f.name = name_string(g.name);
        f.runs = static_cast<int>(g.rows.size());

        min_max    lambda, projections, td, td_end;
        double     projections_sum = 0.0;
        int        projections_n   = 0;
        const auto td_end_column   = csv.column("td_end");

        for (const auto r : g.rows) {
            lambda.add(csv.number(r, c[c_lambda_min]));
            lambda.add(csv.number(r, c[c_lambda_max]));
            if (const auto p = csv.number(r, c[c_active_projections]);
                not std::isnan(p)) {
                projections.add(p);
                projections_sum += p;
                ++projections_n;
            }

            if (csv.number(r, c[c_failed]) != 1.0) {
                td.add(csv.number(r, c[c_td_min]));
                if (td_end_column != csv_table::npos)
                    td_end.add(csv.number(r, td_end_column));
                continue;
            }

            ++f.failures;
            const auto inner = csv.field(r, c[c_inner_error_code]);
            const auto code  = inner.empty() ? csv.field(r, c[c_error_code])
                                             : inner;

            auto it = std::find_if(
              f.codes.begin(), f.codes.end(),
              [&](const auto& e) { return e.code.sv() == code; });
            if (it == f.codes.end()) {
                f.codes.emplace_back(error_count{ .code   = name_string(code),
                                                  .count  = 0,
                                                  .t_min  = nan,
                                                  .t_max  = nan,
                                                  .td_min = nan });
                it = f.codes.end() - 1;
            }

            ++it->count;
            const auto t   = csv.number(r, c[c_failure_time]);
            const auto tdm = csv.number(r, c[c_td_min]);
            it->t_min      = std::fmin(it->t_min, t);
            it->t_max      = std::fmax(it->t_max, t);
            it->td_min     = std::fmin(it->td_min, tdm);
        }

        f.lambda_min  = lambda.min;
        f.lambda_max  = lambda.max;
        f.projections = projections_n ? projections_sum / projections_n : nan;
        f.projections_min = projections.min;
        f.projections_max = projections.max;
        f.td_min          = td.min;
        f.td_end_min      = td_end.min;
        f.td_end_max      = td_end.max;

        s.failures.emplace_back(std::move(f));
    }
}

/// The variance of the union of the decisions from the means and the
/// deviations of the replications:
/// (sum (n_i - 1) s_i^2 + sum n_i (m_i - m)^2) / (N - 1).
void summarize_times(const csv_table&     csv,
                     const vector<group>& groups,
                     const std::size_t (&c)[c_count],
                     closed_loop_summary& s) noexcept
{
    for (const auto& all : groups) {
        if (contains(ablations_100, all.name) and
            not contains(extended_from_30, all.name))
            continue;

        const auto g = contains(extended_from_30, all.name)
                         ? first_seeds(csv, all, c[c_seed], 30.0)
                         : all;

        decision_time_summary t;
        t.name = name_string(g.name);

        double sum = 0.0, w_reset = 0.0, w_run = 0.0, w_inner = 0.0;
        for (const auto r : g.rows) {
            const auto n = csv.number(r, c[c_decisions]);
            const auto m = csv.number(r, c[c_decision_mean]);
            if (std::isnan(n) or n <= 0.0 or std::isnan(m))
                continue;

            t.decisions += n;
            sum += n * m;
            t.max_ms = std::max(t.max_ms, csv.number(r, c[c_decision_max]));

            if (const auto v = csv.number(r, c[c_reset]); not std::isnan(v)) {
                t.reset_ms += n * v;
                w_reset += n;
            }
            if (const auto v = csv.number(r, c[c_run]); not std::isnan(v)) {
                t.run_ms += n * v;
                w_run += n;
            }
            if (const auto v = csv.number(r, c[c_inner_transitions]);
                not std::isnan(v)) {
                t.inner_transitions += n * v;
                w_inner += n;
            }
        }

        if (t.decisions <= 0.0)
            continue;

        t.mean_ms           = sum / t.decisions;
        t.reset_ms          = w_reset > 0 ? t.reset_ms / w_reset : nan;
        t.run_ms            = w_run > 0 ? t.run_ms / w_run : nan;
        t.inner_transitions = w_inner > 0 ? t.inner_transitions / w_inner : nan;

        double sq = 0.0;
        for (const auto r : g.rows) {
            const auto n = csv.number(r, c[c_decisions]);
            const auto m = csv.number(r, c[c_decision_mean]);
            if (std::isnan(n) or n <= 0.0 or std::isnan(m))
                continue;

            const auto sd = csv.number(r, c[c_decision_sd]);
            if (not std::isnan(sd))
                sq += (n - 1.0) * sd * sd;
            sq += n * (m - t.mean_ms) * (m - t.mean_ms);
        }
        t.sd_ms = t.decisions > 1.0 ? std::sqrt(sq / (t.decisions - 1.0)) : nan;

        s.times.emplace_back(t);
    }
}

} // namespace

expected<closed_loop_summary> summarize_closed_loop(
  const csv_table& csv) noexcept
{
    std::size_t c[c_count];
    if (not find_columns(csv, closed_loop_names, c))
        return make_error(std::errc::invalid_argument);

    const auto          groups = group_by(csv, c[c_configuration]);
    closed_loop_summary s;
    summarize_configurations(csv, groups, c, s);
    summarize_comparisons(csv, groups, c, s);
    summarize_choices(csv, groups, c, s);
    summarize_failures(csv, groups, c, s);
    summarize_times(csv, groups, c, s);
    return s;
}

expected<vector<grid_summary>> summarize_grid(const csv_table& csv) noexcept
{
    constexpr std::string_view names[] = { "up", "down", "U" };
    std::size_t                c[3];
    if (not find_columns(csv, names, c))
        return make_error(std::errc::invalid_argument);

    vector<grid_summary> pairs;
    for (std::size_t r = 0; r < csv.rows(); ++r) {
        const auto up   = static_cast<int>(csv.number(r, c[0]));
        const auto down = static_cast<int>(csv.number(r, c[1]));
        const auto u    = csv.number(r, c[2]);
        if (std::isnan(u))
            continue;

        auto it = std::find_if(pairs.begin(), pairs.end(), [&](const auto& p) {
            return p.up == up and p.down == down;
        });
        if (it == pairs.end()) {
            pairs.emplace_back(
              grid_summary{ .up = up, .down = down, .n = 0, .U = 0.0 });
            it = pairs.end() - 1;
        }
        it->U += u;
        ++it->n;
    }

    for (auto& p : pairs)
        p.U /= static_cast<double>(p.n);

    std::sort(pairs.begin(), pairs.end(), [](const auto& a, const auto& b) {
        if (a.U != b.U)
            return a.U < b.U;
        return a.up != b.up ? a.up < b.up : a.down < b.down;
    });

    return pairs;
}

expected<reliability_summary> summarize_reliability(
  const csv_table& csv) noexcept
{
    enum : std::size_t {
        lambda,
        h,
        R,
        mu,
        correct_rate,
        runs,
        diff_mean,
        diff_low,
        diff_high,
        transitions,
        decision_ms,
        decision_sd,
        decision_max,
        count
    };

    constexpr std::string_view names[count] = { "lambda",
                                                "h",
                                                "R",
                                                "mu",
                                                "correct_rate",
                                                "runs",
                                                "diff_mean",
                                                "diff_ci95_low",
                                                "diff_ci95_high",
                                                "internal_transitions_mean",
                                                "wrapper_decision_ms_mean",
                                                "decision_ms_sd",
                                                "decision_ms_max" };
    std::size_t                c[count];
    if (not find_columns(csv, names, c))
        return make_error(std::errc::invalid_argument);

    reliability_summary s;
    for (std::size_t r = 0; r < csv.rows(); ++r) {
        const auto l  = csv.number(r, c[lambda]);
        const auto hr = csv.number(r, c[h]);
        auto       it = std::find_if(
          s.cells.begin(), s.cells.end(),
          [&](const auto& cell) { return cell.lambda == l and cell.h == hr; });
        if (it == s.cells.end()) {
            reliability_cell cell;
            cell.lambda = l;
            cell.h      = hr;
            for (auto& rate : cell.correct_rate)
                rate = nan;
            cell.diff_mean = cell.diff_low = cell.diff_high = nan;
            cell.loss = cell.transitions = cell.decision_ms = nan;
            s.cells.emplace_back(cell);
            it = s.cells.end() - 1;
        }

        // The two rows of a decision (one by mode) hold the same rate and
        // the same durations; the transitions belong to the mode.
        const auto replications = csv.number(r, c[R]);
        const auto first_mode   = std::abs(csv.number(r, c[mu]) - 0.6) < 1e-9;
        for (std::size_t k = 0; k < std::size(reliability_replications); ++k)
            if (replications == reliability_replications[k] and first_mode) {
                it->correct_rate[k]   = csv.number(r, c[correct_rate]);
                it->decisions         = csv.number(r, c[runs]);
                it->correct_wilson[k] = wilson_95(it->correct_rate[k],
                                                  it->decisions);
            }

        if (replications == 100.0 and first_mode) {
            it->diff_mean = csv.number(r, c[diff_mean]);
            it->diff_low  = csv.number(r, c[diff_low]);
            it->diff_high = csv.number(r, c[diff_high]);
        }

        if (replications == 30.0) {
            const auto t    = csv.number(r, c[transitions]) / 2.0;
            it->transitions = std::isnan(it->transitions) ? t
                                                          : it->transitions + t;
            if (first_mode)
                it->decision_ms = csv.number(r, c[decision_ms]);
        }

        const auto mean = csv.number(r, c[decision_ms]);
        if (replications >= 10.0 and mean > 0.0) {
            s.max_sd_ratio  = std::max(s.max_sd_ratio,
                                       csv.number(r, c[decision_sd]) / mean);
            s.max_max_ratio = std::max(s.max_max_ratio,
                                       csv.number(r, c[decision_max]) / mean);
        }
    }

    for (auto& cell : s.cells)
        cell.loss = (1.0 - cell.correct_rate[0]) * std::abs(cell.diff_mean);

    return s;
}

/* * * * * * * * *
 *
 * Tables
 *
 * * * * * * * * */

void print(const closed_loop_summary& s, std::FILE* out) noexcept
{
    const auto configurations =
      [out](std::string_view title, std::span<const configuration_summary> v) {
          fmt::print(out, "{}\n", title);
          fmt::print(
            out, "{:<30} {:>4} {:>16} {:>8} {:>8} {:>8} {:>8} {:>8} {:>11}\n",
            "configuration", "n", "U +- 95 %", "L_before", "L_burst", "L_after",
            "frac_mu2", "switches", "decision_ms");
          for (const auto& c : v)
              fmt::print(
                out,
                "{:<30} {:>4} {:>7.3f} +- {:<5.3f} {:>8.3f} {:>8.3f} {:>8.3f} "
                "{:>8.3f} {:>8.0f} {:>11.4f}\n",
                c.name.sv(), c.n, c.U, c.U_half, c.L_before, c.L_burst,
                c.L_after, c.frac_mu2, c.switches, c.decision_ms);
      };

    configurations("Table 10: configurations without failure, more than 30 "
                   "replications",
                   s.configurations);
    configurations("\nTable 11: configurations without failure, seeds 1 to 30",
                   s.configurations_30);

    const auto pair_name = [](const comparison_summary& c, auto& buffer) {
        const auto ret = fmt::format_to_n(buffer, sizeof(buffer), "{} - {}",
                                          c.first.sv(), c.second.sv());
        return std::string_view(buffer, std::min(ret.size, sizeof(buffer)));
    };

    const auto comparisons = [&](std::string_view                    title,
                                 std::span<const comparison_summary> v) {
        fmt::print(out, "{}\n", title);
        fmt::print(out, "{:<56} {:>4} {:>18} {:>8} {:>9} {:>9} {:>9}\n",
                   "first - second", "n", "dU +- 95 %", "better", "p_t",
                   "p_sign", "p_Holm");
        for (const auto& c : v) {
            char buffer[64];
            fmt::print(
              out,
              "{:<56} {:>4} {:>+8.4f} +- {:<6.4f} {:>4}/{:<3} {:>9.2g} "
              "{:>9.2g} {:>9.2g}\n",
              pair_name(c, buffer), c.n, c.mean, c.half, c.better, c.nz, c.p_t,
              c.p_sign, c.p_holm);
        }
    };

    const auto distributions = [&](std::string_view                    title,
                                   std::span<const comparison_summary> v) {
        fmt::print(out, "{}\n", title);
        fmt::print(out,
                   "{:<56} {:>4} {:>8} {:>8} {:>8} {:>4} {:>7} {:>7} {:>9} "
                   "{:>20}\n",
                   "first - second", "n", "median", "Q1", "Q3", "nz", "W+", "z",
                   "p_W", "bootstrap 95 %");
        for (const auto& c : v) {
            char buffer[64];
            fmt::print(out,
                       "{:<56} {:>4} {:>+8.4f} {:>+8.4f} {:>+8.4f} {:>4} "
                       "{:>7.1f} {:>+7.3f} {:>9.2g} [{:>+8.4f}, {:>+8.4f}]\n",
                       pair_name(c, buffer), c.n, c.median, c.q1, c.q3,
                       c.signed_rank.n, c.signed_rank.w_plus, c.signed_rank.z,
                       c.signed_rank.p, c.bootstrap.low, c.bootstrap.high);
        }
    };

    comparisons("\nTable 13: planned paired comparisons of U", s.comparisons);

    constexpr std::string_view phases[] = { "before", "burst", "after" };
    fmt::print(out, "\nTable 14: policies chosen, % of the decisions\n");
    for (const auto& c : s.choices) {
        fmt::print(out, "{} ({})\n", c.name.sv(), c.labels.sv());
        for (int p = 0; p < 3; ++p) {
            fmt::print(out, "  {:<7} {:>7.0f} decisions:", phases[p],
                       c.decisions[p]);
            for (std::size_t j = 0; j < c.policies; ++j)
                fmt::print(out, " {:>5.1f}", c.percent[p][j]);
            fmt::print(out, "\n");
        }
    }

    fmt::print(out, "\nTable 15: failures of the gradient and of Omega_pi\n");
    for (const auto& f : s.failures) {
        fmt::print(out, "{:<30} {:>3}/{} failed", f.name.sv(), f.failures,
                   f.runs);
        if (not std::isnan(f.lambda_min))
            fmt::print(out, ", lambda in [{:.1f}, {:.1f}]", f.lambda_min,
                       f.lambda_max);
        if (not std::isnan(f.projections))
            fmt::print(out, ", {:.1f} active projections by run ({:g} to {:g})",
                       f.projections, f.projections_min, f.projections_max);
        if (not std::isnan(f.td_min))
            fmt::print(out, ", T_d >= {:g} in the runs not failed", f.td_min);
        fmt::print(out, "\n");

        for (const auto& e : f.codes) {
            fmt::print(out, "  {:>3} {}: t in [{:g}, {:g}]", e.count,
                       e.code.sv(), e.t_min, e.t_max);
            if (not std::isnan(e.td_min))
                fmt::print(out, ", T_d >= {:g}", e.td_min);
            fmt::print(out, "\n");
        }

        if (not std::isnan(f.td_end_min))
            fmt::print(
              out, "  T_d at the end of the runs not failed in [{:g}, {:g}]\n",
              f.td_end_min, f.td_end_max);
    }

    fmt::print(out, "\nTable 16: durations of the decisions (ms)\n");
    fmt::print(out, "{:<30} {:>9} {:>8} {:>8} {:>8} {:>8} {:>8} {:>12}\n",
               "configuration", "decisions", "mean", "sd", "max", "reset",
               "run", "transitions");
    for (const auto& t : s.times)
        fmt::print(out,
                   "{:<30} {:>9.0f} {:>8.4f} {:>8.4f} {:>8.3f} {:>8.4f} "
                   "{:>8.4f} {:>12.1f}\n",
                   t.name.sv(), t.decisions, t.mean_ms, t.sd_ms, t.max_ms,
                   t.reset_ms, t.run_ms, t.inner_transitions);

    distributions(
      "\nTable 13, distributions of the differences U(first) - U(second): "
      "quartiles, Wilcoxon signed-rank test (normal approximation, zeros "
      "excluded, tie correction) and percentile bootstrap of the mean",
      s.comparisons);

    configurations("\nAblations: 100 replications", s.ablations);
    comparisons("\nAblations: paired comparisons of U, Holm on this family "
                "(dama_policy - dama_policy_no_omega_b is in table 13)",
                s.ablation_comparisons);
    distributions("\nAblations: distributions of the differences",
                  s.ablation_comparisons);
}

void print(std::span<const grid_summary> s, std::FILE* out) noexcept
{
    fmt::print(out, "\nTable 12: grid of the thresholds, increasing U\n");
    fmt::print(out, "{:>8} {:>4} {:>8}\n", "(up,down)", "n", "U");
    for (const auto& p : s) {
        char       buffer[24];
        const auto ret = fmt::format_to_n(buffer, sizeof(buffer), "({},{})",
                                          p.up, p.down);
        fmt::print(out, "{:>9} {:>4} {:>8.3f}\n",
                   std::string_view(buffer, std::min(ret.size, sizeof(buffer))),
                   p.n, p.U);
    }
}

void print(const reliability_summary& s, std::FILE* out) noexcept
{
    fmt::print(out,
               "\nTable 9: reliability of the decisions of the supervisor\n");
    fmt::print(out,
               "{:>6} {:>4} {:>5} {:>5} {:>5} {:>5} {:>29} {:>7} {:>11} "
               "{:>9}\n",
               "lambda", "h", "R=1", "R=10", "R=30", "R=100",
               "dU [95 %], R = 100", "loss", "transitions", "time (ms)");
    for (const auto& c : s.cells)
        fmt::print(out,
                   "{:>6.1f} {:>4.0f} {:>5.0f} {:>5.0f} {:>5.0f} {:>5.0f} "
                   "{:>+9.3f} [{:>+8.3f}, {:>+8.3f}] {:>7.3f} {:>11.1f} "
                   "{:>9.4f}\n",
                   c.lambda, c.h, 100.0 * c.correct_rate[0],
                   100.0 * c.correct_rate[1], 100.0 * c.correct_rate[2],
                   100.0 * c.correct_rate[3], c.diff_mean, c.diff_low,
                   c.diff_high, c.loss, c.transitions, c.decision_ms);
    fmt::print(out,
               "R >= 10: max decision_ms_sd / mean {:.3f}, max "
               "decision_ms_max / mean {:.3f}\n",
               s.max_sd_ratio, s.max_max_ratio);

    fmt::print(out, "\nTable 9, Wilson 95 % intervals of the rates of correct "
                    "decisions (%)\n");
    fmt::print(out, "{:>6} {:>4} {:>9} {:>14} {:>14} {:>14} {:>14}\n", "lambda",
               "h", "decisions", "R=1", "R=10", "R=30", "R=100");
    for (const auto& c : s.cells) {
        fmt::print(out, "{:>6.1f} {:>4.0f} {:>9.0f}", c.lambda, c.h,
                   c.decisions);
        for (const auto& w : c.correct_wilson)
            fmt::print(out, " [{:>5.1f}, {:>5.1f}]", 100.0 * w.low,
                       100.0 * w.high);
        fmt::print(out, "\n");
    }
}

status run_stats(file&      closed_loop,
                 file*      grid,
                 file*      reliability,
                 std::FILE* out) noexcept
{
    {
        irt_assign(csv, csv_table::read(closed_loop, "parameter"));
        irt_assign(s, summarize_closed_loop(csv));
        print(s, out);
    }

    if (grid) {
        irt_assign(csv, csv_table::read(*grid, {}));
        irt_assign(s, summarize_grid(csv));
        print(s, out);
    }

    if (reliability) {
        irt_assign(csv, csv_table::read(*reliability, {}));
        irt_assign(s, summarize_reliability(csv));
        print(s, out);
    }

    return success();
}

} // namespace irt::dama
