// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "dama.hpp"

#include <irritator/format.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <utility>

namespace irt::dama::detail {

/// A cell of a table or of a CSV file.
class text
{
public:
    text() noexcept = default;
    text(const std::string_view str) noexcept
      : m_str(str)
    {}
    text(const char* str) noexcept
      : m_str(std::string_view(str))
    {}

    void append(const text& other) noexcept { m_str.append(other.sv()); }

    std::string_view sv() const noexcept { return m_str.sv(); }

private:
    irt::small_string<128> m_str;
};

template<typename... Args>
text make_text(fmt::format_string<Args...> f, Args&&... args) noexcept
{
    char       buffer[128];
    const auto ret = fmt::format_to_n(buffer, sizeof(buffer), f,
                                      std::forward<Args>(args)...);
    return text(std::string_view(buffer, std::min(ret.size, sizeof(buffer))));
}

} // namespace irt::dama::detail

template<>
struct fmt::formatter<irt::dama::detail::text>
  : fmt::formatter<std::string_view> {
    auto format(const irt::dama::detail::text& t,
                fmt::format_context&           ctx) const
    {
        return fmt::formatter<std::string_view>::format(t.sv(), ctx);
    }
};

namespace irt::dama {

using detail::make_text;
using detail::text;

irt::status run_reliability(irt::file& csv_file, std::FILE* summary) noexcept
{

    auto* csv = csv_file.to_file();

    fmt::print(csv, "lambda,h,R,mu,cost,runs,correct_rate,U_mean,U_sd,"
                    "U_sd_within_mean,diff_mean,diff_ci95_low,"
                    "diff_ci95_high,decision_ms_mean,"
                    "internal_transitions_mean,init_ms_mean,"
                    "alloc_ms_mean,reset_ms_mean,run_ms_mean,"
                    "eval_ms_mean,kernel_transitions_per_decision,"
                    "run_us_per_sub_simulation,decision_ms_sd,"
                    "decision_ms_max,wrapper_decision_ms_mean\n");

    const irt::real mu[]   = { 0.6, 1.2 };
    const irt::real cost[] = { 0.0, 3.0 };

    constexpr int    runs = 50;
    constexpr double t_49 = 2.0096; // Student, 0.975, 49 freedoms.

    const auto mean_sd = [](const irt::vector<double>& v) {
        double m = 0;
        for (const auto x : v)
            m += x / static_cast<double>(v.size());
        double sq = 0;
        for (const auto x : v)
            sq += (x - m) * (x - m);
        return std::pair{ m,
                          std::sqrt(sq / static_cast<double>(v.size() - 1)) };
    };

    fmt::print(summary,
               "{:>6} {:>6} {:>4} {:>8} {:>9} {:>9} {:>9} {:>21} "
               "{:>9}\n",
               "lambda", "h", "R", "correct", "U1", "U2", "U1-U2", "95% CI",
               "ms");

    for (const auto lambda : { 0.4, 0.8 }) {
        const auto good_mu = lambda == 0.4 ? 0.6 : 1.2;

        for (const auto h : { 20.0, 50.0, 200.0, 2000.0 }) {
            for (const auto R : { 1u, 10u, 30u, 100u }) {
                irt::vector<double> u[2], within[2], transitions[2];
                irt::vector<double> diff, ms;
                irt::vector<double> init, alloc, reset, run, eval, kt;
                irt::vector<double> decision;
                int                 correct = 0;

                for (int seed = 1; seed <= runs; ++seed) {
                    const auto r = run_supervisor(
                      { .mu           = mu,
                        .cost         = cost,
                        .lambda       = lambda,
                        .horizon      = h,
                        .criteria     = irt::criteria_type::time_mean,
                        .norm         = irt::norm_type::none,
                        .replications = R,
                        .seed         = static_cast<irt::u64>(seed) });

                    if (r.error)
                        return r.error;
                    irt::fatal::ensure(r.results.size() == 2u);

                    if (r.selected_mu == good_mu)
                        ++correct;

                    // The objective is the score to maximize: -U.
                    for (int sc = 0; sc < 2; ++sc) {
                        u[sc].push_back(-r.results[sc].objective_mean);
                        within[sc].push_back(r.results[sc].objective_stddev);

                        double n = 0;
                        for (unsigned k = 0; k < R; ++k) {
                            const auto& s = r.scenarios[sc * R + k];
                            // The constant of the cost has one.
                            n += static_cast<double>(s.arrivals + s.departures +
                                                     1) /
                                 R;
                        }
                        transitions[sc].push_back(n);
                    }

                    diff.push_back(-r.results[0].objective_mean +
                                   r.results[1].objective_mean);
                    ms.push_back(r.decision_ms);

                    // The measures of the wrapper, by decision.
                    const auto d = static_cast<double>(r.stats.decisions);
                    init.push_back(r.init_ms);
                    alloc.push_back(r.stats.alloc_ns / 1e6);
                    reset.push_back(r.stats.reset_ns / 1e6 / d);
                    run.push_back(r.stats.run_ns / 1e6 / d);
                    eval.push_back(r.stats.eval_ns / 1e6 / d);
                    kt.push_back(r.stats.transitions / d);
                    decision.push_back(r.stats.decision_max_ns / 1e6);
                }

                const auto [d_mean, d_sd] = mean_sd(diff);
                const auto half           = t_49 * d_sd / std::sqrt(runs * 1.0);
                const auto ms_mean        = mean_sd(ms).first;
                const auto rate           = correct / static_cast<double>(runs);

                for (int sc = 0; sc < 2; ++sc) {
                    const auto [u_mean, u_sd] = mean_sd(u[sc]);
                    fmt::print(
                      csv,
                      "{},{},{},{},{},{},{:.4f},{:.6f},{:.6f},"
                      "{:.6f},{:.6f},{:.6f},{:.6f},{:.4f},"
                      "{:.1f},{:.4f},{:.4f},{:.4f},{:.4f},"
                      "{:.4f},{:.1f},{:.3f},{:.4f},{:.4f},"
                      "{:.4f}\n",
                      lambda, h, R, mu[sc], cost[sc], runs, rate, u_mean, u_sd,
                      mean_sd(within[sc]).first, d_mean, d_mean - half,
                      d_mean + half, ms_mean, mean_sd(transitions[sc]).first,
                      mean_sd(init).first, mean_sd(alloc).first,
                      mean_sd(reset).first, mean_sd(run).first,
                      mean_sd(eval).first, mean_sd(kt).first,
                      1e3 * mean_sd(run).first / (2.0 * R),
                      mean_sd(decision).second,
                      *std::max_element(decision.begin(), decision.end()),
                      mean_sd(decision).first);
                }

                fmt::print(summary,
                           "{:>6} {:>6} {:>4} {:>7.0f}% {:>9.4f} "
                           "{:>9.4f} {:>9.4f} [{:>9.4f};{:>9.4f}] "
                           "{:>9.2f}\n",
                           lambda, h, R, 100 * rate, mean_sd(u[0]).first,
                           mean_sd(u[1]).first, d_mean, d_mean - half,
                           d_mean + half, ms_mean);
            }
        }
    }

    return irt::success();
}

irt::status run_review(irt::file& csv_file,
                       irt::file* grid_file,
                       std::FILE* summary) noexcept
{

    using policy       = closed_loop_policy;
    using theta        = closed_loop_theta;
    constexpr auto nan = std::numeric_limits<double>::quiet_NaN();

    // ---- 2. The grid of thresholds on the seeds 1 to 30.
    struct grid_entry {
        int    up;
        int    down;
        double U;
    };
    irt::vector<grid_entry> grid;
    {
        std::FILE* grid_csv = grid_file ? grid_file->to_file() : nullptr;
        if (grid_csv)
            fmt::print(grid_csv, "up,down,seed,U,L,frac_mu2,switches\n");

        for (const int up : { 1, 2, 3, 4, 5, 6, 8 }) {
            for (int down = 0; down < up; ++down) {
                closed_loop_model        m;
                const closed_loop_config cfg{ .name   = "grid",
                                              .policy = policy::hysteresis,
                                              .up     = up,
                                              .down   = down };
                build_closed_loop(m, cfg);

                double sum = 0;
                for (int seed = 1; seed <= 30; ++seed) {
                    const auto r = run_closed_loop(
                      m, cfg, static_cast<irt::u64>(seed), 2000.0);
                    sum += r.U / 30.0;
                    if (grid_csv)
                        fmt::print(grid_csv,
                                   "{},{},{},{:.6f},{:.6f},"
                                   "{:.6f},{}\n",
                                   up, down, seed, r.U, r.L, r.frac_mu2,
                                   r.switches);
                }
                grid.push_back({ up, down, sum });
            }
        }
    }

    std::sort(grid.begin(), grid.end(),
              [](const auto& a, const auto& b) { return a.U < b.U; });

    fmt::print(summary, "grid of thresholds (seeds 1-30), best first:\n");
    for (const auto& g : grid)
        fmt::print(summary, "| ({}, {}) | {:.4f} |\n", g.up, g.down, g.U);

    const auto best_up   = grid[0].up;
    const auto best_down = grid[0].down;
    const auto best_name = make_text("up={} down={}", best_up, best_down);

    const irt::real grid_up[]   = { 1e9, -1, static_cast<irt::real>(grid[0].up),
                                    static_cast<irt::real>(grid[1].up),
                                    static_cast<irt::real>(grid[2].up) };
    const irt::real grid_down[] = { 1e9, -2,
                                    static_cast<irt::real>(grid[0].down),
                                    static_cast<irt::real>(grid[1].down),
                                    static_cast<irt::real>(grid[2].down) };
    const auto      grid_name = make_text("({},{}) ({},{}) ({},{})", grid[0].up,
                                          grid[0].down, grid[1].up, grid[1].down,
                                          grid[2].up, grid[2].down);

    // ---- 1, 3, 4: the configurations and their seeds.
    struct run_set {
        closed_loop_config cfg;
        int                first_seed;
        int                runs;
        text               parameter;
    };

    const run_set sets[] = {
        { { .name = "dama" }, 1, 100, "W=25" },
        { { .name = "dama_policy", .policies = true }, 1, 100, "T_d=4" },
        { { .name = "dama_policy_T16", .policies = true, .decision = 16.0 },
          1,
          100,
          "T_d=16" },
        { { .name     = "dama_policy_no_omega_b",
            .epsilon  = 1e9,
            .policies = true },
          1,
          100,
          "epsilon=1e9" },
        { { .name   = "hysteresis_3_1",
            .policy = policy::hysteresis,
            .up     = 3,
            .down   = 1 },
          1,
          100,
          "up=3 down=1" },
        { { .name   = "hysteresis_best",
            .policy = policy::hysteresis,
            .up     = best_up,
            .down   = best_down },
          1,
          100,
          best_name },
        { { .name   = "belief_threshold",
            .policy = policy::belief_threshold,
            .up     = 3,
            .down   = 1 },
          1,
          100,
          "up=3 down=1" },
        { { .name   = "belief_threshold_best",
            .policy = policy::belief_threshold,
            .up     = best_up,
            .down   = best_down },
          1,
          100,
          best_name },
        { { .name = "grad_with_C", .theta = theta::gradient_with_c },
          1,
          100,
          "eta=0.01 [0.05, 5]" },
        { { .name         = "dama_policy_grid",
            .policies     = true,
            .actions_up   = grid_up,
            .actions_down = grid_down },
          31,
          100,
          grid_name },
        { { .name   = "belief_threshold_best_31_130",
            .policy = policy::belief_threshold,
            .up     = best_up,
            .down   = best_down },
          31,
          100,
          best_name },
        { { .name   = "hysteresis_best_31_130",
            .policy = policy::hysteresis,
            .up     = best_up,
            .down   = best_down },
          31,
          100,
          best_name },
        { { .name = "grad_without_C", .theta = theta::gradient_without_c },
          1,
          30,
          "eta=0.01" },
        { { .name = "halving_with_C", .policies = true, .halving = true },
          1,
          30,
          "T_d in [1, 16]" },
        { { .name           = "halving_without_C",
            .policies       = true,
            .halving        = true,
            .halving_bounds = false },
          1,
          30,
          "T_d unbounded" },

        // The ablations of the mode agent and the fixed policies: the 30
        // replications of the first version of the article, extended to 100
        // for the main ablations (the seeds 1 to 30 do not change).
        { { .name = "dama_empty", .initial_clients = false },
          1,
          100,
          "W=25 no n_B" },
        { { .name = "dama_W10", .window = 10.0 }, 1, 30, "W=10" },
        { { .name = "dama_W50", .window = 50.0 }, 1, 30, "W=50" },
        { { .name = "no_omega_b", .epsilon = 1e9 }, 1, 100, "epsilon=1e9" },
        { { .name = "no_omega_theta", .eta = 0.0 }, 1, 100, "eta=0" },
        { { .name = "no_bounds", .bounds = false }, 1, 30, "no bounds" },
        { { .name = "mu1", .policy = policy::mu1 }, 1, 100, "" },
        { { .name = "mu2", .policy = policy::mu2 }, 1, 100, "" },
        { { .name   = "hysteresis_5_2",
            .policy = policy::hysteresis,
            .up     = 5,
            .down   = 2 },
          1,
          100,
          "up=5 down=2" },
        { { .name   = "hysteresis_8_3",
            .policy = policy::hysteresis,
            .up     = 8,
            .down   = 3 },
          1,
          100,
          "up=8 down=3" },

        // Without Omega_theta, the parameter is the projected belief alone:
        // the weights of the merge are 1 and 0.
        { { .name = "dama_no_omega_theta", .w_belief = 1.0, .w_slow = 0.0 },
          1,
          100,
          "merge 1/0" },

        // The ablations of the policy agent, T_d = 4.
        { { .name            = "dama_policy_no_nbel",
            .initial_clients = false,
            .policies        = true },
          1,
          100,
          "T_d=4 no n_B" },
        { { .name     = "dama_policy_no_omega_theta",
            .policies = true,
            .w_belief = 1.0,
            .w_slow   = 0.0 },
          1,
          100,
          "T_d=4 merge 1/0" },
        { { .name = "dama_policy_R30", .policies = true, .replications = 30u },
          1,
          100,
          "T_d=4 R=30" },
        { { .name = "dama_policy_h20", .policies = true, .horizon = 20.0 },
          1,
          100,
          "T_d=4 h=20" },
        { { .name = "dama_policy_h200", .policies = true, .horizon = 200.0 },
          1,
          100,
          "T_d=4 h=200" },
    };

    auto* csv = csv_file.to_file();
    fmt::print(csv,
               "configuration,parameter,replication,seed,failed,error_code,"
               "failure_time,L,L_before,L_burst,L_after,frac_mu2,cost,U,"
               "switches,detect_up,detect_down,decisions,total_ms,"
               "ms_per_decision,reset_ms_per_decision,run_ms_per_decision,"
               "eval_ms_per_decision,inner_transitions_per_decision,"
               "active_projections,td_min,lambda_min,lambda_max,"
               "first_negative_t,lambda_before_negative,"
               "lambda_after_negative,choices_before,choices_burst,"
               "choices_after,decision_ms_mean,decision_ms_sd,"
               "decision_ms_max,theta_min,theta_max,inner_error_code,"
               "td_end\n");

    const auto opt = [](const double x) {
        return std::isnan(x) ? text{} : make_text("{:.6g}", x);
    };

    irt::vector<irt::vector<double>>             u_of(std::size(sets));
    irt::vector<irt::vector<closed_loop_result>> all(std::size(sets));

    for (std::size_t c = 0; c < std::size(sets); ++c) {
        const auto& set = sets[c];

        closed_loop_model m;
        build_closed_loop(m, set.cfg);

        for (int rep = 0; rep < set.runs; ++rep) {
            const auto seed = static_cast<irt::u64>(set.first_seed + rep);

            // A kernel error is a result, not a failure of the test.
            const auto callback    = irt::on_error_callback;
            irt::on_error_callback = nullptr;
            const auto r           = run_closed_loop(m, set.cfg, seed, 2000.0);
            irt::on_error_callback = callback;

            const auto failed = static_cast<bool>(r.error) or r.zeno;
            const auto d      = static_cast<double>(r.stats.decisions);
            const auto per    = [&](irt::u64 ns) {
                return d > 0 ? static_cast<double>(ns) / 1e6 / d : nan;
            };

            decision_times times;
            times.add(r.stats);

            const auto choices = [&](int phase) {
                text out;
                for (std::size_t i = 0; i < set.cfg.actions_up.size(); ++i)
                    out.append(
                      make_text("{}{}", i ? " " : "", r.choices[phase][i]));
                return set.cfg.policies ? out : text{};
            };

            fmt::print(
              csv,
              // The parameter can hold commas: it is quoted.
              "{},\"{}\",{},{},{},{},{},{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},"
              "{:.6f},{},{},{},{},{},{:.3f},{},{},{},{},{},{},{},{},{},{},"
              "{},{},{},{},{},{},{},{},{},{},{},{}\n",
              set.cfg.name, set.parameter, rep + 1, seed, failed ? 1 : 0,
              r.zeno ? "zeno-guard" : error_name(r.error).sv(),
              opt(r.failure_time), r.L, r.L_phase[0], r.L_phase[1],
              r.L_phase[2], r.frac_mu2, r.cost,
              failed ? text{} : make_text("{:.6f}", r.U), r.switches,
              opt(r.detect_up), opt(r.detect_down), r.decisions, r.total_ms,
              opt(r.decisions > 0 ? r.total_ms / r.decisions : nan),
              opt(per(r.stats.reset_ns)), opt(per(r.stats.run_ns)),
              opt(per(r.stats.eval_ns)),
              opt(d > 0 ? static_cast<double>(r.stats.transitions) / d : nan),
              set.cfg.theta == theta::gradient_with_c
                ? make_text("{}", r.projections)
                : text{},
              opt(r.td_min), opt(r.lambda_min), opt(r.lambda_max),
              opt(r.first_negative_t), opt(r.negative_before),
              opt(r.negative_after), choices(0), choices(1), choices(2),
              opt(times.mean_ms()), opt(times.sd_ms()), opt(times.max_ms()),
              opt(r.theta_min), opt(r.theta_max),
              error_name(r.inner_error).sv(), opt(r.td_end));
            std::fflush(csv);

            u_of[c].push_back(failed ? nan : r.U);
            all[c].push_back(r);
        }
    }

    // ---- Summary.
    const auto mean_ci = [](irt::vector<double> v) {
        irt::vector<double> kept;
        for (const auto x : v)
            if (not std::isnan(x))
                kept.push_back(x);
        v = std::move(kept);
        if (v.size() < 2)
            return std::pair{ v.empty() ? std::nan("") : v[0], std::nan("") };
        double m = 0;
        for (const auto x : v)
            m += x / static_cast<double>(v.size());
        double sq = 0;
        for (const auto x : v)
            sq += (x - m) * (x - m);
        const auto n = static_cast<double>(v.size());
        return std::pair{ m, 1.96 * std::sqrt(sq / (n - 1.0)) / std::sqrt(n) };
    };

    const auto cell = [&](const irt::vector<double>& v) {
        const auto [m, h] = mean_ci(v);
        return std::isnan(h) ? make_text("{:.3f}", m)
                             : make_text("{:.3f} ± {:.3f}", m, h);
    };

    fmt::print(summary,
               "\n| configuration | seeds | failed | U | L | L burst | "
               "L after | frac mu2 | switches | detect up | detect down | "
               "reset ms | run ms | eval ms | transitions/decision |\n");
    for (std::size_t c = 0; c < std::size(sets); ++c) {
        irt::vector<double> L, Lb, La, mu2, sw, up, down, rs, rn, ev, tr;
        int                 failed = 0;
        for (const auto& r : all[c]) {
            if (r.error or r.zeno) {
                ++failed;
                continue;
            }
            const auto d = static_cast<double>(r.stats.decisions);
            L.push_back(r.L);
            Lb.push_back(r.L_phase[1]);
            La.push_back(r.L_phase[2]);
            mu2.push_back(r.frac_mu2);
            sw.push_back(r.switches);
            up.push_back(r.detect_up);
            down.push_back(r.detect_down);
            if (d > 0) {
                rs.push_back(static_cast<double>(r.stats.reset_ns) / 1e6 / d);
                rn.push_back(static_cast<double>(r.stats.run_ns) / 1e6 / d);
                ev.push_back(static_cast<double>(r.stats.eval_ns) / 1e6 / d);
                tr.push_back(static_cast<double>(r.stats.transitions) / d);
            }
        }
        fmt::print(summary,
                   "| {} | {}-{} | {} | {} | {} | {} | {} | {} | {} | {} | "
                   "{} | {} | {} | {} | {} |\n",
                   sets[c].cfg.name, sets[c].first_seed,
                   sets[c].first_seed + sets[c].runs - 1, failed, cell(u_of[c]),
                   cell(L), cell(Lb), cell(La), cell(mu2), cell(sw), cell(up),
                   cell(down), cell(rs), cell(rn), cell(ev), cell(tr));
    }

    // ---- The time of the decisions, pooled on all the replications.
    fmt::print(summary,
               "\n| configuration | decisions | ms mean | ms sd | ms max | "
               "projections (mean, min, max) | lambda_o min | "
               "lambda_o max | theta min | theta max |\n");
    for (std::size_t c = 0; c < std::size(sets); ++c) {
        decision_times times;
        double         proj_sum = 0;
        int            proj_min = std::numeric_limits<int>::max();
        int            proj_max = 0;
        double         l_min = nan, l_max = nan, th_min = nan, th_max = nan;
        const auto     lo = [](double a, double b) {
            return std::isnan(a) ? b : std::isnan(b) ? a : std::min(a, b);
        };
        const auto hi = [](double a, double b) {
            return std::isnan(a) ? b : std::isnan(b) ? a : std::max(a, b);
        };

        for (const auto& r : all[c]) {
            times.add(r.stats);
            proj_sum += r.projections;
            proj_min = std::min(proj_min, r.projections);
            proj_max = std::max(proj_max, r.projections);
            l_min    = lo(l_min, r.lambda_min);
            l_max    = hi(l_max, r.lambda_max);
            th_min   = lo(th_min, r.theta_min);
            th_max   = hi(th_max, r.theta_max);
        }

        const auto gradient = sets[c].cfg.theta != theta::smoothing;
        fmt::print("| {} | {:.0f} | {} | {} | {} | {} | {} | {} | {} | {} |\n",
                   sets[c].cfg.name, times.n, opt(times.mean_ms()),
                   opt(times.sd_ms()), opt(times.max_ms()),
                   sets[c].cfg.theta == theta::gradient_with_c
                     ? make_text("{:.1f}, {}, {}", proj_sum / all[c].size(),
                                 proj_min, proj_max)
                     : text{},
                   gradient ? opt(l_min) : text{},
                   gradient ? opt(l_max) : text{}, opt(th_min), opt(th_max));
    }

    // ---- The paired comparisons.
    const auto index = [&](std::string_view name) {
        for (std::size_t c = 0; c < std::size(sets); ++c)
            if (sets[c].cfg.name == name)
                return c;
        return std::size_t{ 0 };
    };

    const std::pair<std::string_view, std::string_view> pairs[] = {
        { "dama_policy", "hysteresis_3_1" },
        { "dama_policy", "hysteresis_best" },
        { "dama_policy", "belief_threshold" },
        { "dama_policy", "belief_threshold_best" },
        { "dama_policy_grid", "hysteresis_best_31_130" },
        { "dama_policy_grid", "belief_threshold_best_31_130" },
        { "dama_policy", "dama_policy_no_omega_b" },
        { "dama_policy_no_omega_b", "hysteresis_3_1" },
        { "dama", "hysteresis_3_1" },
        { "grad_with_C", "dama" },
    };

    irt::vector<paired_test> tests;
    for (const auto& [a, b] : pairs)
        tests.push_back(compare(u_of[index(a)], u_of[index(b)]));
    holm(tests);

    fmt::print(summary, "\n| comparison | n | mean dU ± 95% | first better | "
                        "p t | p sign | p Holm (t) |\n");
    for (std::size_t i = 0; i < tests.size(); ++i)
        fmt::print(summary,
                   "| {} - {} | {} | {:+.4f} ± {:.4f} | {}/{} | {:.2e} | "
                   "{:.2e} | {:.2e} |\n",
                   pairs[i].first, pairs[i].second, tests[i].n, tests[i].mean,
                   tests[i].half, tests[i].wins, tests[i].n, tests[i].p_t,
                   tests[i].p_sign, tests[i].p_t_holm);

    // ---- The choices of the policy agents.
    fmt::print(summary, "\nchoices of the actions (% of the decisions of the "
                        "phase):\n");
    for (std::size_t c = 0; c < std::size(sets); ++c) {
        if (not sets[c].cfg.policies)
            continue;
        for (int p = 0; p < 3; ++p) {
            long total               = 0;
            long count[max_policies] = {};
            for (const auto& r : all[c])
                for (std::size_t i = 0; i < sets[c].cfg.actions_up.size();
                     ++i) {
                    count[i] += r.choices[p][i];
                    total += r.choices[p][i];
                }
            fmt::print(summary, "| {} | {} |", sets[c].cfg.name,
                       p == 0   ? "before"
                       : p == 1 ? "burst"
                                : "after");
            for (std::size_t i = 0; i < sets[c].cfg.actions_up.size(); ++i)
                fmt::print(summary, " ({:g},{:g}) {:.1f} |",
                           sets[c].cfg.actions_up[i],
                           sets[c].cfg.actions_down[i],
                           total ? 100.0 * count[i] / total : 0.0);
            fmt::print(summary, "\n");
        }
    }

    // ---- The failures of grad_without_C and halving.
    for (const auto* name : { "grad_without_C", "halving_with_C",
                              "halving_without_C", "grad_with_C" }) {
        const auto c      = index(name);
        int        failed = 0;
        for (const auto& r : all[c])
            failed += r.error or r.zeno;
        fmt::print(summary, "\n{}: {} failed runs on {}\n", name, failed,
                   all[c].size());
        for (std::size_t i = 0; i < all[c].size(); ++i) {
            const auto& r = all[c][i];
            if (std::string_view(name).starts_with("grad"))
                fmt::print(summary,
                           "  seed {}: {} t={} lambda_end={:.4g} "
                           "lambda in [{:.4g}, {:.4g}] first<=0 t={} "
                           "({:.4g} -> {:.4g}) projections={}\n",
                           sets[c].first_seed + i,
                           r.zeno ? "zeno-guard" : error_name(r.error).sv(),
                           r.failure_time, r.lambda_at_end, r.lambda_min,
                           r.lambda_max, r.first_negative_t, r.negative_before,
                           r.negative_after, r.projections);
            else
                fmt::print(summary,
                           "  seed {}: {} t={} td_min={:g} td_end={:g} "
                           "decisions={} steps={} U={:.4f}\n",
                           sets[c].first_seed + i,
                           r.zeno ? "zeno-guard" : error_name(r.error).sv(),
                           r.failure_time, r.td_min, r.td_end, r.decisions,
                           r.steps, r.U);
        }
    }

    return irt::success();
}

} // namespace irt::dama
