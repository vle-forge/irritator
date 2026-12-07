// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "dama.hpp"

namespace irt::dama {

namespace {

/// The directory @a name of the registered path of the system components.
irt::dir_path_id make_dir(irt::modeling&               mod,
                          const irt::registred_path_id reg,
                          const std::string_view       name) noexcept
{
    return mod.files.write([&](auto& fs) {
        const auto id               = fs.alloc_dir(reg);
        fs.dir_paths.get(id).parent = reg;
        fs.dir_paths.get(id).path   = name;
        (void)fs.create_directories(id);
        return id;
    });
}

/// The children of a closed loop plotted by its project, when present.
constexpr std::string_view observed_children[] = {
    "queue", "rate", "belief", "period", "decision-period", "decisions",
};

/// The project of the closed loop @a top: the horizon of the experiments and
/// one plot by observed child.
irt::status save_project(irt::modeling&          mod,
                         const irt::dir_path_id  dir_id,
                         const irt::component_id top) noexcept
{
    const auto file = mod.files.write([&](auto& fs) {
        return fs.alloc_file(dir_id, "closed-loop.pirt",
                             irt::file_type::project_file);
    });

    return mod.ids.read([&](const auto& ids, auto) {
        return mod.files.read([&](const auto& fs, auto) -> irt::status {
            irt::project pj;
            pj.project_file = file;
            pj.sim.limits.set_bound(irt::time_domain::zero, irt::time{ 2000 });
            irt_check(pj.set(ids, fs, top));

            for (const auto child : observed_children) {
                irt::unique_id_path path;
                path.emplace_back(child);
                const auto mdl = pj.get_model_path(path);
                if (not mdl)
                    continue;

                if (not pj.variable_observers.can_alloc(1) and
                    not pj.variable_observers.grow<2, 1>())
                    return irt::make_error(irt::project_errc::memory_error);

                auto& obs = pj.alloc_variable_observer();
                obs.name  = child;
                obs.push_back(mdl->first, mdl->second,
                              irt::color{ 0.5f, 0.5f, 0.5f, 0.f },
                              irt::plot_type_options::line, child);
            }

            return pj.save(fs, ids);
        });
    });
}

} // namespace

irt::status generate(const std::string_view dir) noexcept
{
    using P = closed_loop_parameters;

    {
        irt::modeling mod;
        const auto    reg = mod.files.write([&](auto& fs) {
            const auto id = fs.alloc_registred("system", 0);
            fs.registred_paths.get(id).path = dir;
            (void)fs.create_directories(id);
            return id;
        });

        // The supervisor of the open loop: the projected model, its project
        // and the simulation component with the factors and the objective.
        const irt::real mu[]   = { P::mu1, P::mu2 };
        const irt::real cost[] = { 0.0, 3.0 };
        (void)build_supervisor(mod, make_dir(mod, reg, "dama-supervisor"),
                               { .mu           = mu,
                                 .cost         = cost,
                                 .horizon      = 50,
                                 .criteria     = irt::criteria_type::time_mean,
                                 .norm         = irt::norm_type::none,
                                 .replications = 10u,
                                 .initial_clients = true });
    }

    struct exported {
        std::string_view   dir;
        closed_loop_config cfg;
    };

    // The project of halving_with_C is the last file written: the build
    // waits for it.
    const exported configurations[] = {
        { "dama-mode",
          { .name        = "dama",
            .description = "DEVS-DAMA mode agent in closed loop with a M/M/1 "
                           "queue whose arrival rate doubles on [500, 1000). "
                           "Every T_d = 4, the supervisor simulates the two "
                           "service modes from the believed state and sets "
                           "the rate of the queue. Plots: clients in the "
                           "queue, service rate, believed arrival period, "
                           "period given to the supervisor, decisions." } },
        { "dama-policy",
          { .name        = "dama_policy",
            .policies    = true,
            .description = "DEVS-DAMA policy agent in closed loop with a "
                           "M/M/1 queue whose arrival rate doubles on "
                           "[500, 1000). Every T_d = 4, the supervisor "
                           "simulates five threshold policies (always mu1, "
                           "always mu2, (3,1), (5,2), (8,3)) and sends the "
                           "best one to the policy that drives the queue at "
                           "every event. Plots: clients, service rate, "
                           "believed arrival period, period given to the "
                           "supervisor, decisions." } },
        { "dama-belief-threshold",
          { .name        = "belief_threshold",
            .policy      = closed_loop_policy::belief_threshold,
            .up          = 3,
            .down        = 1,
            .description = "Control without simulation: the belief revision "
                           "of the agent selects always mu2 when the believed "
                           "arrival rate exceeds mu1, otherwise the "
                           "hysteresis (3, 1). Plots: clients, service rate, "
                           "believed arrival period." } },
        { "dama-hysteresis",
          { .name        = "hysteresis_3_1",
            .policy      = closed_loop_policy::hysteresis,
            .up          = 3,
            .down        = 1,
            .description = "Baseline without agent: the hysteresis (3, 1) "
                           "switches to mu2 when more than 3 clients are "
                           "present and back to mu1 below 1. Plots: clients "
                           "and service rate." } },
        { "dama-grad-with-c",
          { .name        = "grad_with_C",
            .theta       = closed_loop_theta::gradient_with_c,
            .description = "Mode agent whose parameter layer is a gradient "
                           "step on the arrival rate, kept admissible by the "
                           "arbiter C (projection on [0.05, 5]). Plots: "
                           "clients, service rate, believed arrival period, "
                           "period given to the supervisor, decisions." } },
        { "dama-halving-with-c",
          { .name        = "halving_with_C",
            .policies    = true,
            .halving     = true,
            .description = "Policy agent whose decision period T_d is halved "
                           "or doubled by Omega_pi from the anticipation "
                           "errors, kept in [1, 16] by the arbiter C. Plots: "
                           "clients, service rate, believed arrival period, "
                           "period given to the supervisor, T_d, "
                           "decisions." } },
    };

    for (const auto& e : configurations) {
        irt::modeling mod;
        const auto    reg = mod.files.write([&](auto& fs) {
            const auto id = fs.alloc_registred("system", 0);
            fs.registred_paths.get(id).path = dir;
            (void)fs.create_directories(id);
            return id;
        });

        const auto dir_id = make_dir(mod, reg, e.dir);
        const auto top    = build_closed_loop(mod, dir_id, e.cfg);

        mod.ids.write(
          [&](auto& ids) { ids.components[top].name = e.cfg.name; });

        irt_check(save_project(mod, dir_id, top));
    }

    return irt::success();
}

} // namespace irt::dama
