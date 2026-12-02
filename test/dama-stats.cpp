// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/format.hpp>

#include "stats.hpp"

#include <boost/ut.hpp>

#include <algorithm>
#include <cmath>
#include <span>
#include <string_view>

using namespace std::literals;
using namespace boost::ut;
using namespace irt::dama;

namespace {

bool near(const double value, const double expected, const double rel = 1e-4)
{
    return std::abs(value - expected) <= rel * std::abs(expected);
}

/// The value rounded to the significant digits of @a expected, written with
/// two digits.
bool two_digits(const double value, const double expected)
{
    const auto unit = std::pow(10.0, std::floor(std::log10(expected)) - 1.0);
    return std::abs(value - expected) <= 0.5 * unit;
}

/// The value rounded to @a decimals.
bool rounded(const double value, const double expected, const int decimals)
{
    return std::abs(value - expected) <= 0.5 * std::pow(10.0, -decimals);
}

irt::file open_data(const std::string_view commit, const std::string_view name)
{
    const auto p = irt::format_n<1024>("{}/data/dama/{}/{}", EXAMPLES_DIR,
                                       commit, name);
    auto       f = irt::file::open(irt::path(p.sv()),
                                   irt::file_mode(irt::file_open_options::read));
    expect(fatal(f.has_value())) << p.sv();
    return std::move(*f);
}

const comparison_summary* find_comparison(const closed_loop_summary& s,
                                          const std::string_view     first,
                                          const std::string_view     second)
{
    for (const auto& c : s.comparisons)
        if (c.first.sv() == first and c.second.sv() == second)
            return &c;
    return nullptr;
}

const configuration_summary* find_configuration(
  std::span<const configuration_summary> configurations,
  const std::string_view                 name)
{
    for (const auto& c : configurations)
        if (c.name.sv() == name)
            return &c;
    return nullptr;
}

struct expected_comparison {
    std::string_view first;
    std::string_view second;
    double           mean;
    double           half;
    int              better;
    int              nz;
    double           p_holm;
};

/// The table 13 of the article.
constexpr expected_comparison table_13[] = {
    { "dama_policy", "hysteresis_3_1", -0.0202, 0.0072, 73, 100, 1.9e-6 },
    { "dama_policy", "hysteresis_best", 0.0046, 0.0099, 41, 100, 0.55 },
    { "dama_policy_grid", "hysteresis_best_31_130", -0.0115, 0.0079, 67, 100,
      0.027 },
    { "dama_policy", "belief_threshold", 0.0107, 0.0077, 49, 100, 0.030 },
    { "dama_policy", "belief_threshold_best", 0.0143, 0.0085, 44, 100, 0.0083 },
    { "dama_policy_grid", "belief_threshold_best_31_130", -0.0047, 0.0086, 59,
      100, 0.55 },
    { "dama_policy", "dama_policy_no_omega_b", -0.0247, 0.0081, 74, 100,
      2.5e-7 },
    { "dama_policy_no_omega_b", "hysteresis_3_1", 0.0045, 0.0032, 44, 92,
      0.030 },
    { "dama", "hysteresis_3_1", 0.0994, 0.0124, 5, 100, 3.9e-28 },
    { "grad_with_C", "dama", 0.0078, 0.0067, 37, 100, 0.070 },
};

struct expected_configuration {
    std::string_view name;
    double           U;
    double           half;
    double           switches;
};

/// The table 10 of the article.
constexpr expected_configuration table_10[] = {
    { "dama", 1.406, 0.025, 43 },
    { "dama_policy", 1.287, 0.023, 87 },
    { "dama_policy_no_omega_b", 1.311, 0.024, 105 },
    { "belief_threshold_best_31_130", 1.270, 0.019, 127 },
};

/// The table 11 of the article; dama, halving_with_C and hysteresis_3_1 are
/// their replications of the seeds 1 to 30 of table 10.
constexpr expected_configuration table_11[] = {
    { "dama", 1.379, 0.055, 43 },
    { "halving_with_C", 1.272, 0.048, 85 },
    { "hysteresis_3_1", 1.290, 0.059, 109 },
    { "dama_empty", 1.533, 0.075, 15 },
    { "no_omega_b", 1.545, 0.080, 64 },
    { "no_omega_theta", 1.381, 0.054, 45 },
    { "hysteresis_5_2", 1.415, 0.061, 54 },
    { "hysteresis_8_3", 1.721, 0.066, 26 },
    { "mu2", 1.716, 0.037, 0 },
};

void check_configurations(std::span<const configuration_summary>  values,
                          std::span<const expected_configuration> expected,
                          const std::string_view                  commit)
{
    for (const auto& e : expected) {
        const auto* c = find_configuration(values, e.name);
        expect(fatal(c != nullptr)) << commit << e.name;
        expect(rounded(c->U, e.U, 3)) << commit << e.name << c->U;
        expect(rounded(c->U_half, e.half, 3)) << commit << e.name << c->U_half;
        expect(eq(std::round(c->switches), e.switches)) << commit << e.name;
    }
}

void check_campaigns(const std::string_view commit)
{
    auto closed_loop = open_data(commit, "dama-closed-loop.csv");
    auto csv         = csv_table::read(closed_loop, "parameter");
    expect(fatal(csv.has_value()));

    const auto s = summarize_closed_loop(*csv);
    expect(fatal(s.has_value()));
    expect(fatal(eq(s->comparisons.size(), std::size(table_13))));

    for (std::size_t i = 0; i < std::size(table_13); ++i) {
        const auto& e = table_13[i];
        const auto& c = s->comparisons[i];
        expect(c.first.sv() == e.first and c.second.sv() == e.second)
          << commit << c.first.sv() << c.second.sv();
        expect(eq(c.n, 100u));
        expect(rounded(c.mean, e.mean, 4)) << commit << e.first << c.mean;
        expect(rounded(c.half, e.half, 4)) << commit << e.first << c.half;
        expect(eq(c.better, e.better)) << commit << e.first;
        expect(eq(c.nz, e.nz)) << commit << e.first;
        expect(two_digits(c.p_holm, e.p_holm)) << commit << e.first << c.p_holm;
    }

    check_configurations(s->configurations, table_10, commit);
    check_configurations(s->configurations_30, table_11, commit);

    const auto* mu1 = find_configuration(s->configurations_30, "mu1");
    expect(fatal(mu1 != nullptr)) << commit;
    expect(rounded(mu1->U, 16.9, 1)) << commit << mu1->U;
    expect(rounded(mu1->U_half, 2.5, 1)) << commit << mu1->U_half;

    auto grid_file = open_data(commit, "dama-grid.csv");
    auto grid_csv  = csv_table::read(grid_file, {});
    expect(fatal(grid_csv.has_value()));
    const auto grid = summarize_grid(*grid_csv);
    expect(fatal(grid.has_value()));
    expect(fatal(eq(grid->size(), 29u)));

    const auto check_pair = [&](const grid_summary& p, const int up,
                                const int down, const double U) {
        expect(eq(p.up, up) and eq(p.down, down)) << commit << p.up << p.down;
        expect(eq(p.n, 30u));
        expect(rounded(p.U, U, 3)) << commit << p.U;
    };
    check_pair((*grid)[0], 2, 1, 1.264);
    check_pair((*grid)[1], 3, 2, 1.282);
    check_pair((*grid)[2], 3, 1, 1.290);
    check_pair((*grid)[28], 8, 7, 1.970);

    auto rel_file = open_data(commit, "dama-reliability.csv");
    auto rel_csv  = csv_table::read(rel_file, {});
    expect(fatal(rel_csv.has_value()));
    const auto rel = summarize_reliability(*rel_csv);
    expect(fatal(rel.has_value()));
    expect(fatal(eq(rel->cells.size(), 8u)));

    // The rows lambda = 0.4, h = 20 and lambda = 0.8, h = 20 of table 9.
    const auto& low = rel->cells[0];
    expect(eq(low.lambda, 0.4) and eq(low.h, 20.0));
    expect(rounded(100.0 * low.correct_rate[0], 92, 0));
    expect(rounded(100.0 * low.correct_rate[1], 100, 0));
    expect(rounded(low.diff_mean, -0.81, 2)) << low.diff_mean;
    expect(rounded(low.diff_low, -0.82, 2)) << low.diff_low;
    expect(rounded(low.diff_high, -0.80, 2)) << low.diff_high;
    expect(rounded(low.loss, 0.065, 3)) << low.loss;
    expect(rounded(low.transitions, 16, 0)) << low.transitions;

    const auto& high = rel->cells[4];
    expect(eq(high.lambda, 0.8) and eq(high.h, 20.0));
    expect(rounded(100.0 * high.correct_rate[0], 60, 0));
    expect(rounded(100.0 * high.correct_rate[1], 54, 0));
    expect(rounded(100.0 * high.correct_rate[2], 66, 0));
    expect(rounded(100.0 * high.correct_rate[3], 74, 0));
    expect(rounded(high.diff_mean, 0.06, 2)) << high.diff_mean;
    expect(rounded(high.loss, 0.024, 3)) << high.loss;
    expect(rounded(high.transitions, 29, 0)) << high.transitions;

    // Table 9 with Wilson: 46 of 50 decisions, the score interval of
    // Wilson (1927) computed by hand.
    expect(rounded(100.0 * low.correct_wilson[0].low, 81.2, 1))
      << low.correct_wilson[0].low;
    expect(rounded(100.0 * low.correct_wilson[0].high, 96.8, 1))
      << low.correct_wilson[0].high;
    expect(eq(low.decisions, 50.0));

    // Table 13 without the normal law, from scipy.stats.wilcoxon 1.11.4
    // (zero_method="wilcox", correction=False, method="approx") and numpy
    // quantiles.
    const auto& first = s->comparisons[0];
    expect(rounded(first.median, -0.0157, 4)) << first.median;
    expect(rounded(first.q1, -0.0393, 4)) << first.q1;
    expect(rounded(first.q3, 0.0005, 4)) << first.q3;
    expect(eq(first.signed_rank.n, 100u));
    expect(eq(first.signed_rank.w_plus, 1072.0));
    expect(two_digits(first.signed_rank.p, 5.9e-7)) << first.signed_rank.p;
    expect(rounded(first.bootstrap.low, -0.0274, 4)) << first.bootstrap.low;
    expect(rounded(first.bootstrap.high, -0.0132, 4)) << first.bootstrap.high;

    const auto& ties = s->comparisons[7];
    expect(eq(ties.signed_rank.n, 92u));
    expect(eq(ties.signed_rank.w_plus, 2792.0));
    expect(two_digits(ties.signed_rank.p, 0.011)) << ties.signed_rank.p;
    expect(eq(ties.median, 0.0));

    // Table 15.
    const auto* with_c = std::find_if(
      s->failures.begin(), s->failures.end(),
      [](const auto& f) { return f.name.sv() == "grad_with_C"; });
    expect(fatal(with_c != s->failures.end()));
    expect(eq(with_c->failures, 0));
    expect(rounded(with_c->lambda_min, -11.0, 1)) << with_c->lambda_min;
    expect(rounded(with_c->lambda_max, 160.0, 1)) << with_c->lambda_max;
    expect(rounded(with_c->projections, 12.2, 1)) << with_c->projections;
}

/// The ablations of the second review, 100 replications.
constexpr expected_configuration ablations[] = {
    { "dama_empty", 1.565, 0.039, 15 },
    { "no_omega_b", 1.572, 0.040, 65 },
    { "no_omega_theta", 1.407, 0.025, 46 },
    { "dama_no_omega_theta", 1.423, 0.025, 45 },
    { "mu2", 1.727, 0.016, 0 },
    { "hysteresis_5_2", 1.444, 0.027, 55 },
    { "hysteresis_8_3", 1.749, 0.032, 26 },
    { "dama_policy_no_nbel", 1.312, 0.025, 76 },
    { "dama_policy_no_omega_theta", 1.287, 0.022, 85 },
    { "dama_policy_R30", 1.282, 0.023, 88 },
    { "dama_policy_h20", 1.326, 0.025, 93 },
    { "dama_policy_h200", 1.276, 0.022, 82 },
};

constexpr expected_comparison ablation_comparisons[] = {
    { "dama_policy", "dama_policy_no_nbel", -0.0251, 0.0085, 82, 100, 3.4e-7 },
    { "dama_policy", "dama_policy_no_omega_theta", -0.0005, 0.0037, 57, 100,
      1.0 },
    { "dama_policy", "dama_policy_R30", 0.0046, 0.0046, 46, 100, 0.14 },
    { "dama_policy", "dama_policy_h20", -0.0390, 0.0084, 88, 100, 3.1e-14 },
    { "dama_policy", "dama_policy_h200", 0.0104, 0.0052, 37, 100, 5.8e-4 },
    { "dama_policy", "dama_policy_T16", -0.0129, 0.0050, 68, 100, 7.0e-6 },
    { "dama", "dama_empty", -0.1590, 0.0242, 100, 100, 3.2e-22 },
    { "dama", "no_omega_b", -0.1656, 0.0311, 83, 100, 6.1e-17 },
    { "dama", "no_omega_theta", -0.0011, 0.0040, 50, 100, 1.0 },
    { "dama", "dama_no_omega_theta", -0.0171, 0.0035, 84, 100, 6.0e-15 },
};

/// The campaign of the second review adds 100 replications of ablations:
/// tables 9 to 16 keep their rows and their values out of the durations.
void check_ablations(const std::string_view commit)
{
    auto closed_loop = open_data(commit, "dama-closed-loop.csv");
    auto csv         = csv_table::read(closed_loop, "parameter");
    expect(fatal(csv.has_value()));

    const auto s = summarize_closed_loop(*csv);
    expect(fatal(s.has_value()));

    expect(eq(s->configurations.size(), 12u));
    expect(find_configuration(s->configurations, "dama_empty") == nullptr);
    expect(eq(s->configurations_30.size(), 13u));

    expect(fatal(eq(s->ablations.size(), 13u)));
    check_configurations(s->ablations, ablations, commit);
    for (const auto& a : s->ablations)
        expect(eq(a.n, 100u)) << commit << a.name.sv();

    expect(fatal(
      eq(s->ablation_comparisons.size(), std::size(ablation_comparisons))));
    for (std::size_t i = 0; i < std::size(ablation_comparisons); ++i) {
        const auto& c = s->ablation_comparisons[i];
        const auto& e = ablation_comparisons[i];
        expect(c.first.sv() == e.first and c.second.sv() == e.second)
          << commit << c.first.sv() << c.second.sv();
        expect(eq(c.n, 100u));
        expect(rounded(c.mean, e.mean, 4)) << commit << e.second << c.mean;
        expect(rounded(c.half, e.half, 4)) << commit << e.second << c.half;
        expect(eq(c.better, e.better)) << commit << e.second;
        expect(eq(c.nz, e.nz)) << commit << e.second;
        expect(two_digits(c.p_holm, e.p_holm))
          << commit << e.second << c.p_holm;
    }

    const auto empty = std::find_if(
      s->times.begin(), s->times.end(),
      [](const auto& t) { return t.name.sv() == "dama_empty"; });
    expect(fatal(empty != s->times.end()));
    expect(eq(empty->decisions, 14970.0));
    expect(std::none_of(s->times.begin(), s->times.end(), [](const auto& t) {
        return t.name.sv() == "dama_policy_h20";
    }));
}

} // namespace

int main()
{
    "dama_stats: mean and corrected deviation"_test = [] {
        const double v[] = { 1.0, 2.0, std::nan(""), 4.0 };
        const auto   s   = compute_mean_sd(v);
        expect(eq(s.n, 3u));
        expect(near(s.mean, 7.0 / 3.0, 1e-12));
        expect(near(s.sd, std::sqrt((16.0 + 1.0 + 25.0) / 9.0 / 2.0), 1e-12));
    };

    "dama_stats: Student law"_test = [] {
        expect(near(t_quantile(0.975, 99), 1.984217)) << t_quantile(0.975, 99);
        expect(near(t_quantile(0.975, 29), 2.045230)) << t_quantile(0.975, 29);
        expect(near(2.0 * t_sf(2.0, 10), 0.0733880)) << 2.0 * t_sf(2.0, 10);
        expect(near(2.0 * t_sf(8.5, 99), 2.0135e-13)) << 2.0 * t_sf(8.5, 99);
        expect(near(t_sf(-2.0, 10), 1.0 - t_sf(2.0, 10), 1e-12));
        expect(near(t_quantile(0.025, 29), -2.045230));
    };

    "dama_stats: exact sign test"_test = [] {
        expect(two_digits(sign_test(73, 100), 4.7e-6)) << sign_test(73, 100);
        expect(two_digits(sign_test(5, 100), 1.3e-22)) << sign_test(5, 100);
        expect(two_digits(sign_test(44, 92), 0.75)) << sign_test(44, 92);
        expect(eq(sign_test(50, 100), 1.0));
        expect(eq(sign_test(0, 0), 1.0));
    };

    "dama_stats: Holm step-down"_test = [] {
        const double p[]           = { 0.01, 0.04, 0.03, 0.005 };
        double       adjusted[4]   = {};
        const double expected_p[4] = { 0.03, 0.06, 0.06, 0.02 };
        holm(p, adjusted);
        for (int i = 0; i < 4; ++i)
            expect(near(adjusted[i], expected_p[i], 1e-12)) << i << adjusted[i];
    };

    "dama_stats: quantiles of type 7"_test = [] {
        const double v[] = { 1.0, 2.0, 3.0, 4.0 };
        expect(near(quantile(v, 0.25), 1.75, 1e-12));
        expect(near(quantile(v, 0.5), 2.5, 1e-12));
        expect(near(quantile(v, 0.75), 3.25, 1e-12));
        expect(eq(quantile(v, 0.0), 1.0));
        expect(eq(quantile(v, 1.0), 4.0));
        expect(std::isnan(quantile(std::span<const double>{}, 0.5)));
    };

    "dama_stats: Wilcoxon signed-rank"_test = [] {
        // By hand: the zero is excluded, |d| = 1 2 3 3 4 have the ranks
        // 1 2 3.5 3.5 5, W+ = 8, the variance 5 6 11 / 24 - (2^3 - 2) / 48;
        // scipy.stats.wilcoxon gives the same p-value.
        const double d[] = { 1.0, -2.0, 3.0, 3.0, 0.0, -4.0 };
        const auto   w   = wilcoxon(d);
        expect(eq(w.n, 5u));
        expect(eq(w.w_plus, 8.0));
        expect(near(w.z, 0.5 / std::sqrt(13.625), 1e-12)) << w.z;
        expect(near(w.p, 0.892250486903652, 1e-9)) << w.p;

        const double zeros[] = { 0.0, 0.0 };
        expect(eq(wilcoxon(zeros).n, 0u));
        expect(eq(wilcoxon(zeros).p, 1.0));
    };

    "dama_stats: Wilson interval"_test = [] {
        // Newcombe (1998), Statistics in Medicine 17(8), 857-872: the
        // example 81 / 263 gives 0.2553 to 0.3662.
        const auto a = wilson_95(81.0 / 263.0, 263.0);
        expect(rounded(a.low, 0.2553, 4)) << a.low;
        expect(rounded(a.high, 0.3662, 4)) << a.high;

        const auto all = wilson_95(1.0, 50.0);
        expect(near(all.low,
                    50.0 / (50.0 + 1.959963984540054 * 1.959963984540054),
                    1e-12))
          << all.low;
        expect(eq(all.high, 1.0));
    };

    "dama_stats: percentile bootstrap"_test = [] {
        const double same[] = { 2.0, 2.0, 2.0 };
        const auto   c      = bootstrap_mean_95(same, 1000, 1u);
        expect(eq(c.low, 2.0) and eq(c.high, 2.0));

        const double d[] = { -1.0, 0.5, 2.0, 3.0, 4.5 };
        const auto   a   = bootstrap_mean_95(d, bootstrap_resamples, 7u);
        const auto   b   = bootstrap_mean_95(d, bootstrap_resamples, 7u);
        expect(eq(a.low, b.low) and eq(a.high, b.high));
        expect(a.low < 1.8 and 1.8 < a.high);
        expect(a.low >= -1.0 and a.high <= 4.5);
    };

    "dama_stats: CSV with quotes"_test = [] {
        const auto csv = csv_table::parse(
          "a,parameter,b\r\n1,\"x, \"\"y\"\"\",nan\r\n\r\n2,,3\r\n"sv,
          "parameter");
        expect(fatal(csv.has_value()));
        expect(eq(csv->rows(), 2u));
        expect(eq(csv->columns(), 3u));
        expect(eq(csv->column("b"), 2u));
        expect(eq(csv->column("c"), csv_table::npos));
        expect(csv->field(0, 1) == "x, \"y\""sv);
        expect(std::isnan(csv->number(0, 2)));
        expect(std::isnan(csv->number(1, 1)));
        expect(eq(csv->number(1, 2), 3.0));
    };

    "dama_stats: CSV of the old format"_test = [] {
        const auto csv = csv_table::parse(
          "configuration,parameter,seed\ngrid,(2,1) (3,2) (3,1),31\n"
          "hysteresis,up=3, down=1,4\n"sv,
          "parameter");
        expect(fatal(csv.has_value()));
        expect(eq(csv->rows(), 2u));
        expect(csv->field(0, 1) == "(2,1) (3,2) (3,1)"sv);
        expect(eq(csv->number(0, 2), 31.0));
        expect(csv->field(1, 1) == "up=3, down=1"sv);
        expect(eq(csv->number(1, 2), 4.0));

        expect(not csv_table::parse("a,b\n1,2,3\n"sv, {}).has_value());
        expect(not csv_table::parse("a,b\n1\n"sv, {}).has_value());
    };

    "dama_stats: the tables of the article from d8c1bdb8"_test = [] {
        check_campaigns("d8c1bdb8");
    };

    "dama_stats: the ablations of the second review from 15735315"_test = [] {
        check_campaigns("15735315");
        check_ablations("15735315");
    };
}
