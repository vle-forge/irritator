// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#ifndef ORG_VLEPROJECT_IRRITATOR_TOOLS_DAMA_STATS_2026
#define ORG_VLEPROJECT_IRRITATOR_TOOLS_DAMA_STATS_2026

#include <irritator/container.hpp>
#include <irritator/error.hpp>
#include <irritator/file.hpp>

#include <cstdio>
#include <span>
#include <string_view>

namespace irt::dama {

/* * * * * * * * *
 *
 * Statistics
 *
 * * * * * * * * */

/// The values NaN are ignored.
struct mean_sd {
    std::size_t n    = 0;
    double      mean = 0;
    double      sd   = 0; //!< Corrected: n - 1.
};

mean_sd compute_mean_sd(std::span<const double> values) noexcept;

/// The regularized incomplete beta function I_x(a, b).
double incomplete_beta(double a, double b, double x) noexcept;

/// The survival function P(T > t) of the Student law with @a df degrees.
double t_sf(double t, double df) noexcept;

/// The quantile @a p of the Student law with @a df degrees.
double t_quantile(double p, double df) noexcept;

/// The half width of the 95 % interval of the mean of @a s.
double half_width_95(const mean_sd& s) noexcept;

/// The exact two-sided sign test: @a better successes out of @a nz trials
/// without the ties.
double sign_test(int better, int nz) noexcept;

/// Holm-Bonferroni step-down adjustment of @a p into @a adjusted (same size).
void holm(std::span<const double> p, std::span<double> adjusted) noexcept;

/// The quantile @a p of the values @a sorted in increasing order, linear
/// between the order statistics (Hyndman and Fan type 7, as R and NumPy).
double quantile(std::span<const double> sorted, double p) noexcept;

struct wilcoxon_result {
    std::size_t n      = 0; //!< The differences not zero.
    double      w_plus = 0; //!< The sum of the ranks of the positive ones.
    double      z      = 0;
    double      p      = 1; //!< Two-sided.
};

/// The Wilcoxon signed-rank test of the paired differences @a d: the zeros
/// are excluded, the ties take their mean rank, the p-value is the normal
/// approximation with the tie correction and no continuity correction.
wilcoxon_result wilcoxon(std::span<const double> d) noexcept;

struct interval {
    double low  = 0;
    double high = 0;
};

/// The 95 % percentile bootstrap interval of the mean of @a d from
/// @a resamples resamples; the indices come from splitmix64 started at
/// @a seed, so the interval does not depend on the standard library.
interval bootstrap_mean_95(std::span<const double> d,
                           int                     resamples,
                           u64                     seed) noexcept;

/// The Wilson 95 % score interval of a proportion of @a n trials.
interval wilson_95(double proportion, double n) noexcept;

/* * * * * * * * *
 *
 * CSV
 *
 * * * * * * * * */

/// A CSV file read in memory (RFC 4180). The header is not a row.
class csv_table
{
public:
    static constexpr std::size_t npos = static_cast<std::size_t>(-1);

    /// @param merge_column A row with more fields than the header merges the
    ///   extra fields into this column with a comma: the old CSV of the
    ///   campaigns did not quote the parameter.
    static expected<csv_table> parse(std::string_view text,
                                     std::string_view merge_column) noexcept;

    static expected<csv_table> read(file&            f,
                                    std::string_view merge_column) noexcept;

    std::size_t rows() const noexcept { return m_rows; }
    std::size_t columns() const noexcept { return m_columns; }

    /// @return The index of the column @a name or @c npos.
    std::size_t column(std::string_view name) const noexcept;

    std::string_view header(std::size_t col) const noexcept;
    std::string_view field(std::size_t row, std::size_t col) const noexcept;

    /// @return NaN for an empty field, @c nan or a field which is not a
    ///   number.
    double number(std::size_t row, std::size_t col) const noexcept;

private:
    struct range {
        u32 offset = 0;
        u32 size   = 0;
    };

    std::string_view view(const range& r) const noexcept;

    vector<char>  m_chars;
    vector<range> m_fields; //!< The header then the rows.
    std::size_t   m_columns = 0;
    std::size_t   m_rows    = 0;
};

/* * * * * * * * *
 *
 * Summaries of the campaigns
 *
 * * * * * * * * */

using name_string = small_string<64>;

/// A configuration without failure (tables 10 and 11).
struct configuration_summary {
    name_string name;
    std::size_t n           = 0;
    double      U           = 0;
    double      U_half      = 0;
    double      L_before    = 0;
    double      L_burst     = 0;
    double      L_after     = 0;
    double      frac_mu2    = 0;
    double      switches    = 0;
    double      decision_ms = 0;
};

/// A planned paired comparison of U on the common seeds (table 13).
struct comparison_summary {
    name_string first;
    name_string second;
    std::size_t n      = 0;
    double      mean   = 0; //!< U(first) - U(second).
    double      half   = 0;
    int         better = 0; //!< U(first) < U(second).
    int         nz     = 0; //!< The replications without tie.
    double      p_t    = 1;
    double      p_sign = 1;
    double      p_holm = 1;

    /// The distribution of U(first) - U(second).
    double          median = 0;
    double          q1     = 0;
    double          q3     = 0;
    wilcoxon_result signed_rank;
    interval        bootstrap; //!< Of the mean.
};

inline constexpr int bootstrap_resamples = 10'000;
inline constexpr u64 bootstrap_seed      = 20'261'202u;

inline constexpr std::size_t max_choices = 8u;

/// The policies chosen in % of the decisions of each phase (table 14).
struct choice_summary {
    name_string name;
    name_string labels; //!< mu1, mu2 and the pairs (up,down).
    std::size_t policies = 0;
    double      percent[3][max_choices]{}; //!< before, burst, after.
    double      decisions[3]{};
};

/// The failed runs of an error code: the times of the failures and the
/// lowest decision period T_d.
struct error_count {
    name_string code;
    int         count  = 0;
    double      t_min  = 0;
    double      t_max  = 0;
    double      td_min = 0;
};

/// The failures of a configuration of the gradient or of Omega_pi (table 15)
/// and the states reached by its learning rule over all the runs. A value is
/// NaN when the configuration does not write it.
struct failure_summary {
    name_string         name;
    int                 failures = 0;
    int                 runs     = 0;
    vector<error_count> codes;
    double              lambda_min      = 0; //!< lambda of the gradient.
    double              lambda_max      = 0;
    double              projections     = 0; //!< Active, mean by run.
    double              projections_min = 0;
    double              projections_max = 0;
    double              td_min          = 0; //!< T_d of the runs not failed.

    /// The T_d at the end of the runs not failed, NaN in the CSV written
    /// before the column td_end.
    double td_end_min = 0;
    double td_end_max = 0;
};

/// The durations of the decisions (table 16), the means are weighted by the
/// decisions of the replications.
struct decision_time_summary {
    name_string name;
    double      decisions         = 0;
    double      mean_ms           = 0;
    double      sd_ms             = 0;
    double      max_ms            = 0;
    double      reset_ms          = 0;
    double      run_ms            = 0;
    double      inner_transitions = 0;
};

struct closed_loop_summary {
    /// More than 30 replications (table 10).
    vector<configuration_summary> configurations;

    /// The seeds 1 to 30 (table 11).
    vector<configuration_summary> configurations_30;

    vector<comparison_summary> comparisons;

    /// The ablations on 100 replications and their comparisons, a second
    /// family with its own Holm adjustment.
    vector<configuration_summary> ablations;
    vector<comparison_summary>    ablation_comparisons;

    vector<choice_summary>        choices;
    vector<failure_summary>       failures;
    vector<decision_time_summary> times;
};

/// A pair of thresholds of the grid (table 12).
struct grid_summary {
    int         up   = 0;
    int         down = 0;
    std::size_t n    = 0;
    double      U    = 0;
};

inline constexpr double reliability_replications[] = { 1, 10, 30, 100 };

/// A cell (lambda, h) of the reliability campaign (table 9).
struct reliability_cell {
    double lambda = 0;
    double h      = 0;

    /// The rate of correct decisions for R in @c reliability_replications.
    double   correct_rate[std::size(reliability_replications)]{};
    interval correct_wilson[std::size(reliability_replications)]{};
    double   decisions = 0; //!< The decisions of each rate.

    double diff_mean = 0; //!< U(mu1) - U(mu2) with R = 100.
    double diff_low  = 0; //!< 95 % interval with R = 100.
    double diff_high = 0;

    /// The utility lost by a decision with R = 1: its rate of wrong
    /// decisions times |diff_mean|.
    double loss = 0;

    /// Inner transitions by sub-simulation, mean of the two modes, R = 30.
    double transitions = 0;

    double decision_ms = 0; //!< Measured in the wrapper, R = 30.
};

struct reliability_summary {
    vector<reliability_cell> cells;
    double max_sd_ratio  = 0; //!< decision_ms_sd / mean, R >= 10.
    double max_max_ratio = 0; //!< decision_ms_max / mean, R >= 10.
};

expected<closed_loop_summary> summarize_closed_loop(
  const csv_table& csv) noexcept;

/// @return The pairs sorted by increasing U.
expected<vector<grid_summary>> summarize_grid(const csv_table& csv) noexcept;

expected<reliability_summary> summarize_reliability(
  const csv_table& csv) noexcept;

void print(const closed_loop_summary& s, std::FILE* out) noexcept;
void print(std::span<const grid_summary> s, std::FILE* out) noexcept;
void print(const reliability_summary& s, std::FILE* out) noexcept;

/// Reads the CSV of the campaigns and prints the tables of the article.
status run_stats(file&      closed_loop,
                 file*      grid,
                 file*      reliability,
                 std::FILE* out) noexcept;

} // namespace irt::dama

#endif
