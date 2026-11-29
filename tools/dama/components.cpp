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

/// The project of the closed loop @a top: the horizon of the experiments.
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
            pj.sim.limits.set_bound(0, 2000);
            irt_check(pj.set(ids, fs, top));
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
        { "dama-mode", { .name = "dama" } },
        { "dama-policy", { .name = "dama_policy", .policies = true } },
        { "dama-belief-threshold",
          { .name   = "belief_threshold",
            .policy = closed_loop_policy::belief_threshold,
            .up     = 3,
            .down   = 1 } },
        { "dama-hysteresis",
          { .name   = "hysteresis_3_1",
            .policy = closed_loop_policy::hysteresis,
            .up     = 3,
            .down   = 1 } },
        { "dama-grad-with-c",
          { .name  = "grad_with_C",
            .theta = closed_loop_theta::gradient_with_c } },
        { "dama-halving-with-c",
          { .name = "halving_with_C", .policies = true, .halving = true } },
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
