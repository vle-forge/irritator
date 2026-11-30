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

/// The table 11 of the article: the rows of the configurations of table 10
/// on the seeds 1 to 30.
constexpr expected_configuration table_11_shared[] = {
    { "dama", 1.379, 0.055, 43 },
    { "halving_with_C", 1.272, 0.048, 85 },
    { "hysteresis_3_1", 1.290, 0.059, 109 },
};

/// The table 11 of the article: the ablations and the fixed policies, in the
/// CSV written once they joined the campaign of the closed loop.
constexpr expected_configuration table_11_ablations[] = {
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

void check_campaigns(const std::string_view commit, const bool ablations)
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
    check_configurations(s->configurations_30, table_11_shared, commit);
    if (ablations) {
        check_configurations(s->configurations_30, table_11_ablations, commit);

        const auto* mu1 = find_configuration(s->configurations_30, "mu1");
        expect(fatal(mu1 != nullptr)) << commit;
        expect(rounded(mu1->U, 16.9, 1)) << commit << mu1->U;
        expect(rounded(mu1->U_half, 2.5, 1)) << commit << mu1->U_half;
    }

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

    "dama_stats: the tables of the article from 0abc79ba"_test = [] {
        check_campaigns("0abc79ba", false);
    };

    "dama_stats: the tables of the article from 71508e6e"_test = [] {
        check_campaigns("71508e6e", false);
    };

    "dama_stats: the tables of the article from d8c1bdb8"_test = [] {
        check_campaigns("d8c1bdb8", true);
    };
}
