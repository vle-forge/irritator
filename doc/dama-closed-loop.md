# DEVS-DAMA closed loop

The experiments couple an environment, a M/M/1 queue with a burst of
arrivals, to a DEVS-DAMA agent built with Irritator components only. The C++
code of `tools/dama` (the library `libirritator-dama`) builds the models,
runs the replications and reads the state of the environment queue after
each step; it holds no logic of the agent.

The tool `irritator-dama` runs the campaigns and writes the components:

```
irritator-dama reliability reliability.csv
irritator-dama closed-loop closed-loop.csv --grid grid.csv
irritator-dama components <directory>
irritator-dama stats closed-loop.csv [--grid grid.csv] [--reliability reliability.csv]
```

- `reliability`: the reliability of the decisions of the supervisor alone.
- `closed-loop`: the experiments of the review below, with the raw data of
  the grid of thresholds in the file of `--grid`. The summary tables go to the
  standard output.
- `components`: the components of the supervisor (`dama-supervisor`) and of
  the closed loops `dama-mode`, `dama-policy`, `dama-belief-threshold`,
  `dama-hysteresis`, `dama-grad-with-c` and `dama-halving-with-c`, each
  directory with the project `closed-loop.pirt` (horizon 2000). The build
  writes them in the system components of the graphical interface. Every
  component has a description (its `.desc` file): its role in DEVS-DAMA, its
  ports and its registers. The children of a closed loop are named, and its
  project plots, when the configuration has them: `queue` (the clients of
  the real queue), `rate` (its service rate), `belief` (the believed arrival
  period, output of Omega_B), `period` (the period given to the supervisor
  by C), `decision-period` (T_d, output of Omega_pi) and `decisions` (their
  number). A state machine is not plotted directly, its sample holds its
  state and its registers: the values it sends are recorded by counters in
  `last-value` mode, added after the other children so that the results of
  the campaigns do not change.

- `stats`: the tables of the article from the CSV, without simulation (see
  below).

The tests of `test/dama.cpp` run short replications of each part.

## Models and couplings

```
 Environment
   gen_a  Exp(1) x 2.5 ----------------------+--> queue.in      queue: single_server_queue
   gen_b  Exp(1) x 2.5 (on [500, 1000)) -----+      ^ rate      Exp(1) / rate, starts at mu1
     ^ x_t: stop_b0 (1e9 at 0), restart_b (Exp(0.4) at 500), stop_b1 (1e9 at 1000)

 Agent
   gen_a, gen_b --> omega_b.x0
   omega_b.y0 (belief) --> c.x0      omega_b.y1 (p_w) --> c.x1
   c.y0 (period) --> psi_delta.x[2 + lambda]
   gen_a, gen_b --> count.x0      queue.y0 --> count.x1
   count.y0 (n_B) --> psi_delta.x[2 + n-b]
   clock (period T_d = 4, value d_r = 0.1) --> psi_delta.x0 (init), x1 (run)
   psi_delta.y[mu] --> queue.rate, decisions counter
```

- **Arrivals.** Two Poisson processes of rate 0.4 superpose to the
  piecewise process 0.4, 0.8 on [500, 1000), then 0.4. B is stopped at
  t = 0 by a constant on its `x_t` port. At t = 500, a generator whose time
  advance reads the constant source {500, 1e9} and whose value is Exp(0.4)
  restarts B after an exponential delay, so B stays a Poisson process. A
  second constant stops B at t = 1000. A constant must be finite: 1e9 means
  never.
- **Queue.** The `rate` port (x[1]) applies the chosen mu to the services
  not started: the waiting clients keep their draws, scaled by the ratio of
  the rates.

## The components of the agent

- **Psi + Delta**: the `simulation_wrapper` of the supervisor of
  `run_supervisor`: mu in {0.6, 1.2} linked to the cost {0, 3}, criteria
  `time-mean` on the number of clients and on the cost, `weighted_sum` with
  `norm none` and the weights (0.6, 0.4), R = 10 replications, horizon
  h = 50, lambda injected as a period (prior 2.5). Restart and project: the
  clock sends init and run in the same bag, the `complete` run type sends
  the results after the value of the run message, d_r = 0.1.
- **n_B** (HSM, register i1): counts the arrivals (x0) and the departures
  (x1) of the environment and sends the number of clients believed present
  after each change. In the projected model, the constant `n-b` (a factor,
  its value is n_B) sends n_B at t = 0 to the `batch` port of the queue: the
  projections start with n_B clients, their services drawn as the others.
  Configuration `dama_empty` keeps the old projections from an empty queue.
- **Omega_B** (HSM, registers r1 belief, i1 count): arms a timer of
  W = 25 (about 10 arrivals at lambda = 0.4), counts the arrivals in the
  `else` branch of the waiting state (the timer keeps running), then at the
  wake up: no arrival, a new window; otherwise p_w = W / count goes out on
  y1, and the belief is replaced by p_w if |p_w - belief| > epsilon_0 = 0.25
  (filtered revision, the chain of `omega_b_revision_cycle`). The belief goes
  out on y0 after each window.
- **C with Omega_theta** (HSM, register r1 slow estimate): receives the
  belief and p_w in the same bag, moves the slow estimate
  p_hat += eta_w (p_w - p_hat), fuses 0.8 belief + 0.2 p_hat, bounds the
  result in [1/5, 1/0.05] (Theta) and sends it to the factor lambda. With
  two real registers, 0.2 p_hat is added by scaling r1, adding it and
  dividing it back.

## Simplifications

- **No clock in a HSM.** An inter-arrival cannot be measured: Omega_B uses
  the count of a window of fixed duration instead of the last 10 arrivals,
  and Omega_theta moves once per window with eta_w = 1 - 0.95^10 = 0.40,
  the weight of 10 arrivals with eta = 0.05.
- **Omega_theta lives in the HSM of C**: it needs p_w and its own register;
  a separate HSM would reach C one bag after the belief.
- **Omega_pi is a variant** (`halving_*`, see the experiments of the
  review): T_d = 4 stays fixed otherwise. The anticipation error compares the
  number of clients counted at a decision with the L predicted at the
  previous one, not the observed L of an episode, a time integral out of
  reach of a HSM without clock.
- **The client in service of the environment** is projected as a new
  client: its remaining service is drawn again (exact for an exponential
  service).
- **Common random numbers through time**: the replication r of every
  decision uses the same seed; the decisions of a run are correlated.

## Baselines and ablation

`irritator-dama closed-loop` runs them on the seeds 1 to 30 (table 11 of the
article); `dama_empty`, `no_omega_b`, `no_omega_theta`, `mu1`, `mu2`,
`hysteresis_5_2` and `hysteresis_8_3` run on the seeds 1 to 100 for the
second review, the seeds 1 to 30 are unchanged.

| configuration | construction |
|---|---|
| `mu1`, `mu2` | no agent, constant rate |
| `hysteresis_up_down` | a HSM counts n (arrivals on x0, departures on x1) and the mode: mu2 if n > up, back to mu1 if n < down; (3, 1), (5, 2) and (8, 3) |
| `dama_empty` | projections from an empty queue |
| `dama_W10`, `dama_W50` | window W of Omega_B of 10 and 50 |
| `no_omega_b` | epsilon_0 = 1e9: the belief stays at 2.5 |
| `no_omega_theta` | eta_w = 0: the slow estimate stays at 2.5 |
| `no_bounds` | the bounds of C are [0, 1e30] |
| `dama_no_omega_theta` | the merge of C weights the belief 1 and the slow estimate 0: the projected belief alone (seeds 1 to 100) |

## Measures

For each replication of 2000: L in total and by phase, the fraction of time
in mu2, the cost 3 x fraction, U = 0.6 L + 0.4 cost, the switches of mode,
the delay from t = 500 to the first time in mu2 and from t = 1000 to the
first time in mu1 (0 if already there), the decisions and the computation
time. The seeds 1 to 30 are the same for all the configurations. The
campaign ends with the paired differences of U with the best hysteresis.

## Threshold policies as candidate actions (`dama_policy`)

The actions of the wrapper are threshold pairs (n_up, n_down) applied at
each event by a policy HSM, in the projected model and in the environment,
until the next decision:

- **policy** (HSM, i1 = n, i2 = mode 0 mu1, 1 mu2, -1 unknown): n arrives on
  x0, the thresholds on x2 and x3. Each message evaluates the policy: mu2 if
  n > n_up and the mode is not mu2, mu1 if n < n_down and the mode is not
  mu1. The comparisons are strict: (1e9, 1e9) is always mu1, (-1, -2)
  always mu2. n comes from a counter HSM: a HSM has 4 ports and could not
  tell a departure from new thresholds, the bits of the ports stay set.
- **projected model**: the arrivals (factor lambda), the queue, the
  constant `n-b` (batch of the queue and initial value of the counter on
  its x2), the constant `mode0` (the current rate of the real queue, on the
  rate port), the constants `n-up` and `n-down` (linked factors: (1e9,
  1e9), (-1, -2), (3, 1), (5, 2), (8, 3)), a counter HSM, the policy HSM
  (mode unknown at start: the queue keeps `mode0` between the thresholds)
  and a counter `rate` in `last_value` fed by `mode0` and the policy.
- **criteria**: the time means of n (weight 0.6) and of the rate
  (weight 2): 0.6 L + 2 mean(mu) = U + 1.2, since the cost is
  3 (mean(mu) - 0.6) / 0.6.
- **environment**: the counter n_B feeds the real policy and the factor
  `n-b`, the real policy feeds the rate of the queue and the factor
  `mode0`, the outputs `n-up` and `n-down` of the wrapper feed the ports x2
  and x3 of the real policy (always mu1 until the first decision).
- 5 policies x 10 replications: 50 sub-simulations by decision.

Configurations: `dama_policy` (T_d = 4), `dama_policy_T16` (T_d = 16) and
`dama_policy_no_omega_b` (epsilon_0 = 1e9). The ablations of the second
review, T_d = 4 and seeds 1 to 100: `dama_policy_no_nbel` (the factor `n-b`
is not connected and keeps 0: the projections start from an empty queue),
`dama_policy_no_omega_theta` (merge weights 1 and 0), `dama_policy_R30`
(R = 30), `dama_policy_h20` and `dama_policy_h200` (h = 20 and 200). The CSV
gives the choices of the
threshold pairs by phase (columns `choices_*`: mu1, mu2, (3,1), (5,2),
(8,3)).

## Experiments of the review

`irritator-dama closed-loop` runs:

- **belief_threshold**: Omega_B (W = 25, epsilon_0 = 0.25, prior period
  2.5) without simulation. A selector HSM sends to the real threshold policy
  always mu2 (-1, -2) while the believed rate is above mu1 (period
  < 1 / 0.6), otherwise (3, 1), or the best pair of the grid for
  `belief_threshold_best`.
- **the grid**: the hysteresis (up, down) for up in {1, 2, 3, 4, 5, 6, 8}
  and down < up on the seeds 1 to 30. The comparisons are strict: mu2 if
  n > up, mu1 if n < down. (1, 0) switches to mu2 as soon as n >= 2 and
  never comes back: n < 0 is impossible, every (up, 0) never returns to mu1.
  `dama_policy_grid` has the actions mu1, mu2 and the 3 best pairs, and is
  evaluated on the seeds 31 to 130.
- **the gradient of Omega_theta**: lambda -= eta 2 (a - 1/lambda) /
  lambda^2 at each inter-arrival a, eta = 0.01, lambda = 0.4 at start. A HSM
  has no clock: a timer armed at 1e6 is a stopwatch, a = 1e6 - the remaining
  time read in the `else` branch of the waiting state. The step is computed
  as (a lambda - 1) / lambda^3 with the existing actions.
  - `grad_with_C`, as in the article, is one HSM: from the last decision
    theta of C, lambda_o = theta - eta 2 (a - 1/theta) / theta^2, then
    theta = proj([0.05, 5], 0.8 lambda_B + 0.2 lambda_o) and lambda <- theta:
    the state of the gradient never leaves [0.05, 5]. The active
    projections are counted, lambda_o is read in the messages of the HSM.
    The stopwatch is a super state: its sub state consumes the beliefs of
    Omega_B (they keep the timer), an arrival reaches the super state which
    reads the remaining time.
  - `grad_without_C` sends 1 / lambda to the factor. A negative or infinite
    period fails `generator::initialize()` (`lib/include/irritator/core.hpp`)
    with `simulation_errc::ta_abnormal` in the sub-simulation; the wrapper
    replaces it in `embedded_sims_init()` (`lib/src/embedded-simulation.cpp`)
    by `simulation_wrapper_embedded_simulation_initialization_error`. A null
    period (lambda infinite) is accepted: its time advance is 0.
- **Omega_pi**: a clock HSM (period r1 = T_d, a tick of value 0: d_r = 0)
  and a HSM which measures at each tick the anticipation error
  e = |n observed - L predicted by the last decision for its action| (the
  output of the selection of the queue of the wrapper). The mean of e on
  blocks of K = 3 decisions (a block, not a sliding window: no register
  left) halves T_d above A_high = 2 and doubles it below A_low = 0.5. C
  bounds T_d in [1, 16] (`halving_with_C`) or not (`halving_without_C`).
  The model of theorem 3.9(b) (an environment sends 1 at each unit, the
  prediction is 0) is the test `Omega_pi without C on the model of theorem
  3.9(b)`.
- **the guard**: a replication stops after 2e6 steps or 30 s of wall clock.

The measures of the decisions come from `embedded_simulation::stats`: the
copies of the sub-simulations at the initialization, the reset (factors and
initialization) and the run of each decision, the evaluation of the
objective, and the internal transitions (imminent models of the steps of the
sub-simulations). The replications run one after the other on one thread.

## Statistics of the article

`irritator-dama stats` reads the CSV of the campaigns and prints the tables
of the article without any simulation: anyone can redo the analysis from the
archived CSV.

### Which command gives which table

| table of the article | campaign that writes the CSV | `stats` reads |
|---|---|---|
| 9: reliability of the supervisor | `irritator-dama reliability reliability.csv` | `--reliability reliability.csv` |
| 10: configurations of the closed loop | `irritator-dama closed-loop closed-loop.csv` | `closed-loop.csv` |
| 11: ablations and fixed policies, seeds 1 to 30 | `irritator-dama closed-loop closed-loop.csv` | `closed-loop.csv` |
| 12: grid of thresholds | `irritator-dama closed-loop closed-loop.csv --grid grid.csv` | `--grid grid.csv` |
| 13: planned paired comparisons | `irritator-dama closed-loop closed-loop.csv` | `closed-loop.csv` |
| 14: policies chosen by phase | `irritator-dama closed-loop closed-loop.csv` | `closed-loop.csv` |
| 15: failures of the gradient and of Omega_pi | `irritator-dama closed-loop closed-loop.csv` | `closed-loop.csv` |
| 16: durations of the decisions | `irritator-dama closed-loop closed-loop.csv` | `closed-loop.csv` |

`stats` prints the tables in the order 10, 11, 13, 14, 15, 16, the
distributions of the differences of table 13, the ablations on 100
replications and their comparisons, then 12 with `--grid`, 9 and its Wilson
intervals with `--reliability`. In table 11, `dama`, `hysteresis_3_1`
and `halving_with_C` are their replications of seeds 1 to 30.

Tables 7 and 8 validate the inner model and the wrapper; the tests print
them:

- **Table 7**: `test-external-sources "simulation: single_server_queue is a
  M/M/1 queue"`.
- **Table 8**: `test-dama "simulation_wrapper: the DEVS-DAMA supervisor of a
  M/M/1 queue"`.

Not every value of the article comes from `stats`:

- **Table 15**: `stats` gives the failed runs, their codes and times, the
  range of lambda of the gradient, the active projections and the lowest T_d.
  The largest T_d of the 5 runs of `halving_without_C` that do not fail
  (`td_end`) is printed by `irritator-dama closed-loop` only, it is not in the
  CSV. The rows of the model of theorem 3.9(b) come from the test
  `closed_loop: Omega_pi without C on the model of theorem 3.9(b)` of
  `test-dama`.
- **Table 16**: the column of the sub-simulations is |A| R, 2 x 10 for the
  mode agents and 5 x 10 for the policy agents; it is not in the CSV. Tables 12, 13, 14 and 15 and the columns
U, L, `frac_mu2` and switches of table 10 do not depend on the machine; the
durations of tables 9, 10 and 16 do.

### The archived CSV

`test/data/dama/d8c1bdb8/` holds `dama-reliability.csv`,
`dama-closed-loop.csv` and `dama-grid.csv`, the CSV of the tables of the
article written by `irritator-dama reliability` and
`irritator-dama closed-loop --grid` of commit d8c1bdb8. Out of the durations,
they are those of the first version of the article (commit 0abc79ba), except
the two replications stopped by the guard of 30 s of wall clock
(`grad_without_C` seed 8, `halving_without_C` seed 3), which enter no
comparison; the ablations of table 11 give the same replications as the test
`closed_loop: the experiment of the article` of commit cbf769c9. The CSV of
0abc79ba and of 71508e6e are archived in commit 1addc2c2.

To recompute the tables from the archive:

```
irritator-dama stats test/data/dama/d8c1bdb8/dama-closed-loop.csv \
  --grid test/data/dama/d8c1bdb8/dama-grid.csv \
  --reliability test/data/dama/d8c1bdb8/dama-reliability.csv
```

`test-dama-stats` checks values of tables 9 to 13 and 15 on these CSV.

`test/data/dama/15735315/` holds the CSV of the second review, written by
the same campaigns at commit 15735315: they add the ablations on 100
replications. The rows of d8c1bdb8 are unchanged out of the durations and
of the two replications stopped by the guard of 30 s of wall clock: on an
unloaded machine `grad_without_C` seed 8 ends before the guard (19 failures
out of 30 instead of 20 in table 15) and `halving_without_C` seed 3 makes
more decisions before it. The tables of the first review stay those of
d8c1bdb8. `test-dama-stats` checks the ablations on these CSV.

### Methods

The columns are found by their names. An empty field or `nan` is a missing
value, excluded from the means. The CSV follow RFC 4180; in the CSV written
before 71508e6e (such as those of 0abc79ba) the column `parameter` is not
quoted and can hold commas: the
extra fields of a row are merged back into `parameter`.

- **Table 10**: the configurations without failure with more than 30
  replications, out of the ablations of the second review, U with the half width
  of the 95 % interval t(0.975, n - 1) s / sqrt(n), the means of L by phase,
  of `frac_mu2`, of the switches and of the duration of a decision.
- **Table 13**: the ten planned paired comparisons on the common seeds,
  dU = U(first) - U(second), `better` the replications where the first has
  the lower U, the paired t test, the exact sign test without the ties
  (2 sum_{i <= k} C(nz, i) / 2^nz, in log space) and Holm-Bonferroni on the
  ten p values of the t test. For each comparison, the distribution of the
  differences: median and quartiles (linear between the order statistics,
  type 7 of Hyndman and Fan), the Wilcoxon signed-rank test (zeros excluded,
  mean ranks for the ties, normal approximation with the tie correction
  n(n+1)(2n+1)/24 - sum (t^3 - t)/48, no continuity correction, two-sided)
  and the percentile bootstrap 95 % interval of the mean (10 000 resamples,
  indices drawn by splitmix64 from the seed 20261202).
- **Ablations**: the 13 configurations of the second review on all their
  seeds and ten paired comparisons, a second family with its own
  Holm-Bonferroni adjustment: `dama_policy` against `dama_policy_no_nbel`,
  `dama_policy_no_omega_theta`, `dama_policy_R30`, `dama_policy_h20`,
  `dama_policy_h200` and `dama_policy_T16`, `dama` against `dama_empty`,
  `no_omega_b`, `no_omega_theta` and `dama_no_omega_theta`.
  `dama_policy - dama_policy_no_omega_b` stays in the family of table 13.
- **Table 14**: the policies chosen in % of the decisions of each phase.
- **Table 15**: the failures of `grad_*` and `halving_*` by error code
  (`inner_error_code`, otherwise `error_code`) with the range of their
  `failure_time` and their lowest `td_min`; over all the runs, the range of
  `lambda_min` and `lambda_max`, the mean and the range of
  `active_projections`, and the lowest `td_min` of the runs not failed.
- **Table 16**: the durations of the decisions, on the seeds 1 to 30 for
  the configurations extended from 30 to 100 replications and without the
  new ablations. The mean and the deviation of
  all the decisions come from those of the replications weighted by their
  decisions: var = (sum (n_i - 1) s_i^2 + sum n_i (m_i - m)^2) / (N - 1).
- **Table 12**: U by pair of thresholds, increasing.
- **Table 9**: for each (lambda, h), the rate of correct decisions for
  R = 1, 10, 30 and 100, dU = U(mu1) - U(mu2) with its 95 % interval for
  R = 100, the loss of a decision with R = 1, (1 - rate) |dU|, the inner
  transitions by sub-simulation (mean of the two modes, R = 30) and the time
  of a decision measured in the wrapper (R = 30). It also gives the largest
  ratios of the deviation and of the maximum of a decision to its mean for
  R >= 10. The Wilson 95 % score interval of each rate of correct decisions,
  out of the `runs` decisions of the cell (50).

The Student law uses the regularized incomplete beta function (continued
fraction of Lentz): P(|T| > |t|) = I_x(df / 2, 1 / 2) with
x = df / (df + t^2); the quantile is found by bisection.
