# DEVS-DAMA, revision 1 of the article (JOS): the raw results

All the tables of the article computed from simulations come from the
files of this directory and from one command, `irritator-dama stats`.

## Code

- Commit that wrote these files:
  `dc52c6181cc3c9cb977fc6ab4241a89bc71a4534`. The commit that adds this
  directory has the same `tools/dama` and `lib`
  (`git diff --stat dc52c618 <commit> -- tools/dama lib` is empty).
- Submodules: fmt `1be298e1bd68957e4cd352e1f676f00e07dcfb57` (12.2.0),
  rapidjson `24b5e7a8b27f42fa16b96fc70aade9106cf7102f`, ut
  `f923e6fe4b7542d75e0c4ee54ad0af6a5382a87c`.

## Build and machine

- Compiler: g++-13 (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0, CMake 3.28.3,
  generator Unix Makefiles.
- Configuration: `CMAKE_BUILD_TYPE=RelWithDebInfo`, `WITH_NATIVE_ARCH=ON`:
  `-O2 -g -DNDEBUG -std=gnu++20 -pipe -march=native`. The archives this
  directory replaces were written with the same build directory and the
  same options.
- Machine: Intel Core Ultra 7 265 (20 cores), 62 GiB, Ubuntu 24.04.5 LTS,
  Linux 6.17.0-1033-oem. Nothing else ran during the campaigns.
- Date: 2026-12-03, from 10:36:07 to 10:50:19 (+01:00); the reliability
  campaign took 11.7 s, the closed loop and the grid 14 min 0 s.

## Commands

```
irritator-dama reliability reliability.csv
irritator-dama closed-loop closed-loop.csv --grid grid.csv > closed-loop.log
irritator-dama stats closed-loop.csv --grid grid.csv --reliability reliability.csv
```

`closed-loop.log` is the standard output of `closed-loop`: the mean and the
95 % interval of each configuration, the paired comparisons, the choices,
the durations, and the list of the runs of `grad_*` and `halving_*`.

## Tables of the article

The sections of `stats` keep the numbers of the first version of the
article.

| table | content | file | source |
|---|---|---|---|
| 7 | inner model against the M/M/1 formulas | none | `test-external-sources "simulation: single_server_queue is a M/M/1 queue"` |
| 8 | decisions of the wrapper | none | `test-dama "simulation_wrapper: the DEVS-DAMA supervisor of a M/M/1 queue"` |
| 9 | reliability of the decisions | `reliability.csv` | `stats --reliability`: sections "Table 9" and "Table 9, Wilson" |
| 10 | closed-loop results | `closed-loop.csv` | `stats`: section "Table 10" |
| 11 | ablations, sensitivity, fixed policies | `closed-loop.csv` | `stats`: section "Ablations: 100 replications"; the references are rows of "Table 10"; the row T_d in [1, 16] (30 replications) is `halving_with_C` of "Table 11" |
| 12 | paired comparisons of the ablations | `closed-loop.csv` | `stats`: section "Ablations: paired comparisons" (and "Ablations: distributions") |
| 13 | grid of the thresholds | `grid.csv` | `stats --grid`: section "Table 12" |
| 14 | planned paired comparisons | `closed-loop.csv` | `stats`: section "Table 13" (and "Table 13, distributions") |
| 15 | policies chosen | `closed-loop.csv` | `stats`: section "Table 14" |
| 16 | learning rules outside the admissible sets | `closed-loop.csv` | `stats`: section "Table 15", with the range of the final T_d ("T_d rises to 16-64": `td_end`, also in `closed-loop.log`); the two rows of the model of theorem 3.9(b) come from `test-dama "closed_loop: Omega_pi without C on the model of theorem 3.9(b)"` |
| 17 | durations of the decisions | `closed-loop.csv` | `stats`: section "Table 16"; the column Sub-sims is \|A\| R (2 x 10, 5 x 10), constant by construction |

## Comparison with the archives replaced

The archives `test/data/dama/d8c1bdb8/` (written by commit
`d8c1bdb8`, the first version of the article) and
`test/data/dama/15735315/` (written by commit
`15735315f3d0ccdacebb650fdaf490ab88b3e9a5`, the ablations on 100
replications) are in the history up to commit
`dba0bdadf3e812f94e76c7f08dd0f7c85c0b02d0`.

Rows compared on (configuration, parameter, replication, seed), every
column but the durations compared as text. Durations:
`total_ms`, `ms_per_decision`, `reset_ms_per_decision`,
`run_ms_per_decision`, `eval_ms_per_decision`, `decision_ms_mean`,
`decision_ms_sd`, `decision_ms_max` in the closed loop; the columns
`*_ms_*`, `run_us_per_sub_simulation` and `wrapper_decision_ms_mean` in the
reliability. `td_end` is new.

| file | archive | rows compared | rows different | values different |
|---|---|---:|---:|---:|
| reliability | d8c1bdb8 | 64 | 0 | 0 |
| grid | d8c1bdb8 | 870 | 0 | 0 |
| closed loop | d8c1bdb8 | 1590 (of 2680) | 2 | 9 |
| reliability | 15735315 | 64 | 0 | 0 |
| grid | 15735315 | 870 | 0 | 0 |
| closed loop | 15735315 | 2680 | 2 | 13 |

The two rows are the replications stopped by the guard of 30 s of wall
clock, whose results depend on the speed of the machine:

- `grad_without_C` seed 8: stopped by the guard at t = 1948 (1896 in
  d8c1bdb8; in 15735315 it ended before the guard): `failed`,
  `error_code`, `failure_time`, `L`, `L_after`, `frac_mu2`, `cost`, `U`,
  `decisions` (486; 473 and 499), `inner_transitions_per_decision`.
- `halving_without_C` seed 3: stopped by the guard at t = 925 in all three:
  `decisions` (19122; 19441 and 19525), `inner_transitions_per_decision`,
  `choices_burst`.

Neither enters a comparison; in table 16 `grad_without_C` has 20 failures
out of 30, as in d8c1bdb8 (19 in 15735315).

Mean of `ms_per_decision` by configuration (for the configurations with 30
replications in d8c1bdb8, the difference with d8c1bdb8 is on seeds 1 to 30;
the jos-r1 column is on all the seeds):

| configuration | d8c1bdb8 | 15735315 | jos-r1 | vs d8c1bdb8 | vs 15735315 |
|---|---:|---:|---:|---:|---:|
| `dama` | 0.1120 | 0.1130 | 0.1149 | +2.7 % | +1.7 % |
| `dama_policy` | 0.9215 | 0.9185 | 0.9451 | +2.6 % | +2.9 % |
| `dama_policy_T16` | 0.9387 | 0.9441 | 0.9588 | +2.1 % | +1.6 % |
| `dama_policy_no_omega_b` | 0.8067 | 0.8014 | 0.8156 | +1.1 % | +1.8 % |
| `grad_with_C` | 0.1284 | 0.1275 | 0.1296 | +0.9 % | +1.7 % |
| `dama_policy_grid` | 0.9391 | 0.9328 | 0.9530 | +1.5 % | +2.2 % |
| `grad_without_C` | 3.8977 | 3.6961 | 3.8126 | -2.2 % | +3.2 % |
| `halving_with_C` | 1.1067 | 1.0987 | 1.1234 | +1.5 % | +2.2 % |
| `halving_without_C` | 1.2780 | 1.2603 | 1.2938 | +1.2 % | +2.7 % |
| `dama_empty` | 0.1079 | 0.1055 | 0.1102 | +3.2 % | +4.5 % |
| `dama_W10` | 0.1117 | 0.1091 | 0.1141 | +2.2 % | +4.6 % |
| `dama_W50` | 0.1153 | 0.1137 | 0.1168 | +1.3 % | +2.7 % |
| `no_omega_b` | 0.1007 | 0.0983 | 0.1017 | +0.6 % | +3.5 % |
| `no_omega_theta` | 0.1103 | 0.1069 | 0.1104 | +1.2 % | +3.3 % |
| `no_bounds` | 0.1158 | 0.1135 | 0.1154 | -0.3 % | +1.7 % |
| `dama_no_omega_theta` | — | 0.1143 | 0.1159 | — | +1.4 % |
| `dama_policy_no_nbel` | — | 0.8972 | 0.9145 | — | +1.9 % |
| `dama_policy_no_omega_theta` | — | 0.9424 | 0.9604 | — | +1.9 % |
| `dama_policy_R30` | — | 2.8782 | 2.9546 | — | +2.7 % |
| `dama_policy_h20` | — | 0.4432 | 0.4505 | — | +1.7 % |
| `dama_policy_h200` | — | 3.3477 | 3.4237 | — | +2.3 % |

Mean of `wrapper_decision_ms_mean` (mu = 0.6 row) by cell of the reliability:

| lambda, h, R | d8c1bdb8 | 15735315 | jos-r1 | vs d8c1bdb8 | vs 15735315 |
|---|---:|---:|---:|---:|---:|
| 0.4, 20, 1 | 0.0123 | 0.0122 | 0.0115 | -6.5 % | -5.7 % |
| 0.4, 20, 10 | 0.0699 | 0.0702 | 0.0714 | +2.1 % | +1.7 % |
| 0.4, 20, 30 | 0.2050 | 0.2064 | 0.2047 | -0.1 % | -0.8 % |
| 0.4, 20, 100 | 0.7647 | 0.7468 | 0.7864 | +2.8 % | +5.3 % |
| 0.4, 50, 1 | 0.0159 | 0.0159 | 0.0162 | +1.9 % | +1.9 % |
| 0.4, 50, 10 | 0.1171 | 0.1157 | 0.1148 | -2.0 % | -0.8 % |
| 0.4, 50, 30 | 0.3480 | 0.3471 | 0.3520 | +1.1 % | +1.4 % |
| 0.4, 50, 100 | 1.2546 | 1.2390 | 1.2737 | +1.5 % | +2.8 % |
| 0.4, 200, 1 | 0.0394 | 0.0388 | 0.0393 | -0.3 % | +1.3 % |
| 0.4, 200, 10 | 0.3634 | 0.3613 | 0.3630 | -0.1 % | +0.5 % |
| 0.4, 200, 30 | 1.0614 | 1.0543 | 1.0976 | +3.4 % | +4.1 % |
| 0.4, 200, 100 | 3.5839 | 3.5849 | 3.7113 | +3.6 % | +3.5 % |
| 0.4, 2000, 1 | 0.3215 | 0.3073 | 0.3186 | -0.9 % | +3.7 % |
| 0.4, 2000, 10 | 3.0425 | 2.9965 | 3.0629 | +0.7 % | +2.2 % |
| 0.4, 2000, 30 | 8.9177 | 8.9931 | 9.1776 | +2.9 % | +2.1 % |
| 0.4, 2000, 100 | 31.8694 | 31.4189 | 32.0072 | +0.4 % | +1.9 % |
| 0.8, 20, 1 | 0.0138 | 0.0135 | 0.0142 | +2.9 % | +5.2 % |
| 0.8, 20, 10 | 0.0959 | 0.0942 | 0.0969 | +1.0 % | +2.9 % |
| 0.8, 20, 30 | 0.2863 | 0.2847 | 0.2955 | +3.2 % | +3.8 % |
| 0.8, 20, 100 | 1.0474 | 1.0414 | 1.1053 | +5.5 % | +6.1 % |
| 0.8, 50, 1 | 0.0230 | 0.0232 | 0.0231 | +0.4 % | -0.4 % |
| 0.8, 50, 10 | 0.1903 | 0.1864 | 0.1944 | +2.2 % | +4.3 % |
| 0.8, 50, 30 | 0.5546 | 0.5502 | 0.5703 | +2.8 % | +3.7 % |
| 0.8, 50, 100 | 1.9238 | 1.9047 | 2.0292 | +5.5 % | +6.5 % |
| 0.8, 200, 1 | 0.0670 | 0.0664 | 0.0688 | +2.7 % | +3.6 % |
| 0.8, 200, 10 | 0.6281 | 0.6174 | 0.6302 | +0.3 % | +2.1 % |
| 0.8, 200, 30 | 1.8613 | 1.8478 | 1.9217 | +3.2 % | +4.0 % |
| 0.8, 200, 100 | 6.3990 | 6.2106 | 6.4632 | +1.0 % | +4.1 % |
| 0.8, 2000, 1 | 0.5798 | 0.5984 | 0.5838 | +0.7 % | -2.4 % |
| 0.8, 2000, 10 | 5.7250 | 5.4189 | 5.6679 | -1.0 % | +4.6 % |
| 0.8, 2000, 30 | 16.8872 | 16.1598 | 16.8956 | +0.0 % | +4.6 % |
| 0.8, 2000, 100 | 57.6876 | 54.5640 | 56.6640 | -1.8 % | +3.8 % |
