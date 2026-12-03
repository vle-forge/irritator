// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#ifndef ORG_VLEPROJECT_IRRITATOR_TOOLS_DAMA_2026
#define ORG_VLEPROJECT_IRRITATOR_TOOLS_DAMA_2026

#include <irritator/core.hpp>
#include <irritator/file.hpp>
#include <irritator/modeling.hpp>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <span>
#include <string_view>

/** The DEVS-DAMA experiments of the article: a supervisor of a M/M/1 queue
 * projected by a simulation wrapper, and a closed loop where an agent built
 * with components only (state machines and wrappers) drives a queue with a
 * burst of arrivals. The builders abort on an allocation failure, see @c
 * doc/dama-closed-loop.md. */
namespace irt::dama {

/// A unique directory in the temporary directory of the system, removed with
/// its content by the destructor.
class scratch_directory
{
public:
    explicit scratch_directory(std::string_view prefix) noexcept;
    scratch_directory(const scratch_directory&)            = delete;
    scratch_directory& operator=(const scratch_directory&) = delete;
    ~scratch_directory() noexcept;

    bool        success() const noexcept { return not m_path.empty(); }
    const char* c_str() const noexcept { return m_string.c_str(); }

private:
    std::filesystem::path m_path;
    irt::path             m_string;
};

/// The name of an error of the experiments: category:value:name.
using error_string = irt::small_string<96>;

/// The DEVS-DAMA supervisor of a M/M/1 queue: a generator of exponential
/// arrivals (the factor lambda is their mean period), a single server queue
/// (the factor mu is its rate) and the constant cost of the mode (the factor
/// cost). A simulation wrapper selects the scenario with the weighted sum of
/// the criteria of the queue (the number of clients) and of the cost.
struct supervisor_config {
    std::span<const irt::real> mu;
    std::span<const irt::real> cost;
    irt::u32                   mu_link      = 1u;
    irt::u32                   cost_link    = 1u;
    irt::real                  lambda       = 0.4; //!< Injected as 1 / lambda.
    irt::real                  horizon      = 100;
    irt::criteria_type         criteria     = irt::criteria_type::max_last;
    irt::norm_type             norm         = irt::norm_type::min_max;
    irt::real                  w_queue      = 0.6;
    irt::real                  w_cost       = 0.4;
    irt::u32                   replications = 1u;
    irt::u64                   seed = irt::simulation_component::default_seed;
    bool initial_clients = false; //!< A factor n-b: clients at t = 0.

    /// Receives the last decision of the wrapper when defined.
    std::FILE* decision_out = nullptr;
};

/// A sub-simulation: its scenario, its replication and what it observed.
struct supervisor_scenario {
    irt::real mu;
    irt::real cost;
    irt::real queue_criteria;
    irt::real cost_criteria;
    irt::u64  seed;
    irt::i64  arrivals;
    irt::i64  departures;
};

struct supervisor_result {
    irt::error_code                  error;
    irt::real                        selected_mu = 0;
    irt::i64                         messages    = 0;
    irt::vector<supervisor_scenario> scenarios; //!< One by sub-simulation.

    /// The results of the wrapper by scenario: the means and standard
    /// deviations of the selections (queue, cost) and of the objective.
    irt::vector<irt::embedded_simulation::scenario_result> results;
    irt::vector<irt::real> scenario_factors; //!< By scenario, as the factors.
    std::size_t            best_scenario = 0;
    double                 decision_ms   = 0;
    double                 init_ms       = 0;
    irt::embedded_simulation::statistics stats;
};

/// The simulation component of the supervisor and the positions of the
/// factors lambda and mu in the ports of its wrapper.
struct supervisor_model {
    irt::component_id sim_compo  = irt::undefined<irt::component_id>();
    int               lambda_pos = -1;
    int               mu_pos     = -1;
    int               nb_pos     = -1; //!< -1 without initial clients.
};

enum class closed_loop_policy {
    agent,            //!< DEVS-DAMA: Omega_B, Omega_theta, C, Psi + Delta.
    mu1,              //!< Always mu1.
    mu2,              //!< Always mu2.
    hysteresis,       //!< mu2 if n > up, back to mu1 if n < down.
    belief_threshold, //!< Omega_B, then (up, down) or always mu2.
};

/// The slow estimate of the agent.
enum class closed_loop_theta {
    smoothing,         //!< p_hat += eta (p_w - p_hat) by window, then C.
    gradient_with_c,   //!< The gradient step on lambda, projected by C.
    gradient_without_c //!< The gradient step sent as is to the factor.
};

/// The candidate policies: (up, down) of the factors n-up and n-down.
inline constexpr irt::real policy_up[]   = { 1e9, -1, 3, 5, 8 };
inline constexpr irt::real policy_down[] = { 1e9, -2, 1, 2, 3 };

/// The number of candidate policies at most.
inline constexpr std::size_t max_policies = 8u;

/// The weights of the merge of C: the belief and the slow estimate.
inline constexpr irt::real merge_w_belief = 0.8;
inline constexpr irt::real merge_w_slow   = 0.2;

/// A configuration of the experiment: a policy and its parameters.
struct closed_loop_config {
    std::string_view   name;
    std::string_view   parameter = {};
    closed_loop_policy policy          = closed_loop_policy::agent;
    bool               initial_clients = true; //!< Projections from n_B.
    irt::real          window          = 25.0; //!< Omega_B window W.
    irt::real          epsilon         = 0.25; //!< Revision threshold.
    irt::real          eta             = 0.40; //!< Omega_theta, by window.
    bool               bounds          = true; //!< C bounds the period.
    int                up              = 5;    //!< Hysteresis thresholds.
    int                down            = 2;
    bool               policies        = false; //!< Actions: threshold pairs.
    irt::real          decision        = 4.0;   //!< T_d.
    std::span<const irt::real> actions_up     = policy_up;
    std::span<const irt::real> actions_down   = policy_down;
    closed_loop_theta          theta          = closed_loop_theta::smoothing;
    bool                       halving        = false; //!< Omega_pi.
    bool                       halving_bounds = true;  //!< T_d in [1, 16].
    irt::real                  horizon        = 50.0;  //!< h of the wrapper.
    irt::u32                   replications   = 10u;   //!< R of the wrapper.

    /// The weights of the belief and of the slow estimate in the merge of C;
    /// a weight 0 for the slow estimate removes Omega_theta.
    irt::real        w_belief = merge_w_belief;
    irt::real        w_slow   = merge_w_slow;
    std::string_view description = {}; //!< Of the component, for the interface.
};

/// The parameters of the agent, see doc/dama-closed-loop.md.
struct closed_loop_parameters {
    static constexpr irt::real prior_period = 2.5; //!< 1 / 0.4.
    static constexpr irt::real w_belief     = merge_w_belief;
    static constexpr irt::real w_slow       = merge_w_slow;
    static constexpr irt::real period_min   = 0.2;  //!< 1 / 5.
    static constexpr irt::real period_max   = 20.0; //!< 1 / 0.05.
    static constexpr irt::real latency      = 0.1;  //!< d_r.
    static constexpr irt::real mu1          = 0.6;
    static constexpr irt::real mu2          = 1.2;
};

using hsm_var = irt::hierarchical_state_machine::variable;

/// The ports of the wrapper of the policy supervisor.
struct policy_supervisor_model {
    irt::component_id sim_compo  = irt::undefined<irt::component_id>();
    int               lambda_pos = -1;
    int               nb_pos     = -1;
    int               mode_pos   = -1;
    int               up_pos     = -1;
    int               down_pos   = -1;
    int               queue_out  = -1; //!< Output: the mean of n.
};

/// The markers of the HSM read by the measures: a register the machine never
/// writes.
inline constexpr irt::real marker_real_policy = 101.0; //!< r2.
inline constexpr irt::i32  marker_gradient    = 202;   //!< i2.
inline constexpr irt::i32  marker_clock       = 303;   //!< i2.
inline constexpr irt::i32  marker_fusion      = 404;   //!< i2.

/// The modeling of a variant: its top component and the temporary
/// directory of its files.
struct closed_loop_model {
    scratch_directory temp_path{ std::string_view("closed-loop") };
    irt::modeling     mod;
    irt::component_id top = irt::undefined<irt::component_id>();
};

/// The measures of a replication on the environment.
struct closed_loop_result {
    irt::error_code error;
    bool            zeno         = false; //!< Stopped by the guard.
    double          failure_time = std::numeric_limits<double>::quiet_NaN();
    double          L            = 0; //!< Time mean of the number of clients.
    double          L_phase[3]   = { 0, 0, 0 }; //!< Before, during, after.
    double          frac_mu2     = 0;
    double          cost         = 0;
    double          U            = 0;
    int             switches     = 0;
    double          detect_up    = std::numeric_limits<double>::quiet_NaN();
    double          detect_down  = std::numeric_limits<double>::quiet_NaN();
    irt::i64        decisions    = 0;
    double          total_ms     = 0;
    irt::u64        steps        = 0;

    /// The choices of the policy agent by phase: the index of the threshold
    /// pair in the actions of the configuration.
    int choices[3][max_policies] = {};

    // The gradient Omega_theta.
    double   lambda_min       = std::numeric_limits<double>::quiet_NaN();
    double   lambda_max       = std::numeric_limits<double>::quiet_NaN();
    double   lambda_at_end    = std::numeric_limits<double>::quiet_NaN();
    double   first_negative_t = std::numeric_limits<double>::quiet_NaN();
    double   negative_before  = std::numeric_limits<double>::quiet_NaN();
    double   negative_after   = std::numeric_limits<double>::quiet_NaN();
    irt::i32 projections      = 0; //!< Active projections of C.
    double   theta_min        = std::numeric_limits<double>::quiet_NaN();
    double   theta_max        = std::numeric_limits<double>::quiet_NaN();

    /// After a failure of the wrapper: the error of the initialization of
    /// its sub-simulation, which the wrapper replaces by its own code.
    irt::error_code inner_error;

    // Omega_pi.
    double td_min = std::numeric_limits<double>::quiet_NaN();
    double td_end = std::numeric_limits<double>::quiet_NaN();

    /// The statistics of the wrapper.
    irt::embedded_simulation::statistics stats;
};

/// The guards against a Zeno run: the steps and the wall clock.
struct closed_loop_guard {
    irt::u64 max_steps = 2'000'000u;
    double   max_ms    = 30'000.0;
};

/// A paired comparison: the differences x - y without NaN.
struct paired_test {
    std::size_t n        = 0;
    double      mean     = 0;
    double      half     = 0; //!< Half width of the 95 % interval.
    int         wins     = 0; //!< x < y: x is better (U is minimized).
    int         losses   = 0;
    double      p_t      = 1; //!< Paired t test, two-sided.
    double      p_sign   = 1; //!< Exact sign test, two-sided, ties removed.
    double      p_t_holm = 1;
};

/// The mean, the standard deviation and the maximum of the durations of the
/// decisions of a wrapper, in ms.
struct decision_times {
    double n   = 0;
    double sum = 0; //!< ns
    double sq  = 0; //!< ns^2
    double max = 0; //!< ns

    void add(const irt::embedded_simulation::statistics& s) noexcept
    {
        n += static_cast<double>(s.decisions);
        sum += static_cast<double>(s.decision_mark);
        sq += s.decision_sq_ns;
        max = std::max(max, static_cast<double>(s.decision_max_ns));
    }

    double mean_ms() const noexcept
    {
        return n > 0 ? sum / n / 1e6 : std::nan("");
    }

    double sd_ms() const noexcept
    {
        return n > 1
                 ? std::sqrt(std::max(0.0, (sq - sum * sum / n) / (n - 1.0))) /
                     1e6
                 : std::nan("");
    }

    double max_ms() const noexcept { return n > 0 ? max / 1e6 : std::nan(""); }
};

/* * * * * * * * *
 *
 * The supervisor of the open loop.
 *
 * * * * * * * * */

/// Builds the M/M/1 model projected by the wrapper and its simulation
/// component in the directory @a dir_id.
supervisor_model build_supervisor(irt::modeling&           mod,
                                  irt::dir_path_id         dir_id,
                                  const supervisor_config& cfg) noexcept;

/// Builds the supervisor, runs one decision and returns its scenarios.
supervisor_result run_supervisor(const supervisor_config& cfg) noexcept;

/* * * * * * * * *
 *
 * The state machines of the agents.
 *
 * * * * * * * * */

void fill_omega_b(irt::hierarchical_state_machine& m,
                  irt::real                        window,
                  irt::real                        epsilon) noexcept;
/// The merge @a w_belief belief + @a w_slow slow estimate, projected on
/// [@a lower, @a upper]; with @a w_slow = 0 the slow estimate is not used.
void fill_fusion(irt::hierarchical_state_machine& m,
                 irt::real                        eta,
                 irt::real                        lower,
                 irt::real                        upper,
                 irt::real                        w_belief,
                 irt::real                        w_slow) noexcept;
void fill_hysteresis(irt::hierarchical_state_machine& m,
                     int                              up,
                     int                              down) noexcept;
void fill_client_count(irt::hierarchical_state_machine& m) noexcept;
void fill_inner_count(irt::hierarchical_state_machine& m) noexcept;
void fill_policy(irt::hierarchical_state_machine& m) noexcept;
void fill_selector(irt::hierarchical_state_machine& m,
                   irt::real                        up,
                   irt::real                        down) noexcept;
void fill_gradient(irt::hierarchical_state_machine& m, irt::real eta) noexcept;
void fill_projected_gradient(irt::hierarchical_state_machine& m,
                             irt::real                        eta) noexcept;
void fill_inverse(irt::hierarchical_state_machine& m) noexcept;
void fill_clock(irt::hierarchical_state_machine& m) noexcept;
void fill_omega_pi(irt::hierarchical_state_machine& m,
                   irt::real                        a_high,
                   irt::real                        a_low,
                   irt::real                        t_min,
                   irt::real                        t_max) noexcept;

/* * * * * * * * *
 *
 * The closed loop.
 *
 * * * * * * * * */

/// Builds the environment and the agent of @a cfg in the directory of @a m.
void build_closed_loop(closed_loop_model&        m,
                       const closed_loop_config& cfg) noexcept;

/// Builds the environment and the agent of @a cfg, their files in @a dir_id.
/// @return The top component: the environment and the agent.
irt::component_id build_closed_loop(irt::modeling&            mod,
                                    irt::dir_path_id          dir_id,
                                    const closed_loop_config& cfg) noexcept;

/// Runs a replication of @a horizon with the @a seed and measures the
/// environment.
closed_loop_result run_closed_loop(closed_loop_model&        m,
                                   const closed_loop_config& cfg,
                                   irt::u64                  seed,
                                   double                    horizon,
                                   closed_loop_guard guard = {}) noexcept;

error_string error_name(irt::error_code ec) noexcept;

/// The paired comparison of x and y without the NaN values: the paired t
/// test and the exact sign test, both two-sided.
paired_test compare(std::span<const double> x,
                    std::span<const double> y) noexcept;

/// Holm-Bonferroni on the p values of the t tests.
void holm(std::span<paired_test> tests) noexcept;

/* * * * * * * * *
 *
 * The campaigns and the components of the graphical interface.
 *
 * * * * * * * * */

/// The reliability of the decisions of the supervisor: a line of @a csv by
/// (lambda, h, R, scenario), the summary on @a out.
irt::status run_reliability(irt::file& csv, std::FILE* out) noexcept;

/// The experiments of the review: the grid of thresholds (raw data in @a
/// grid_csv if not null), the configurations of the closed loop on 100 seeds,
/// the paired comparisons and the choices. A line of @a csv by
/// (configuration, replication), the summary on @a out.
irt::status run_review(irt::file& csv,
                       irt::file* grid_csv,
                       std::FILE* out) noexcept;

/// Writes the components of the experiments in @c dir/dama/<configuration>
/// to open them in the graphical interface: the supervisor alone and the
/// closed loops of the main configurations, each with a project.
irt::status generate(std::string_view dir) noexcept;

} // namespace irt::dama

#endif
