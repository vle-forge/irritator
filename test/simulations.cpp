// Copyright (c) 2020 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/core.hpp>

#include "utils.hpp"

#include <fmt/format.h>

#include <cstdio>

#include <boost/ut.hpp>

struct neuron {
    irt::model_id sum;
    irt::model_id prod;
    irt::model_id integrator;
    irt::model_id constant;
    irt::model_id cross;
    irt::model_id constant_cross;
};

struct synapse {
    irt::model_id sum_pre;
    irt::model_id prod_pre;
    irt::model_id integrator_pre;
    irt::model_id cross_pre;

    irt::model_id sum_post;
    irt::model_id prod_post;
    irt::model_id integrator_post;
    irt::model_id cross_post;

    irt::model_id constant_syn;
    irt::model_id accumulator_syn;
};

int main()
{
    using namespace boost::ut;

    "song_1_simulation"_test = [] {
#if 0
        const int N = 4;

        irt::simulation sim(irt::simulation_reserve_definition{
          .models         = N * N * 8,
          .connections    = N * N * N,
          .hsms           = 0,
          .dated_messages = 0,
        });

        expect(sim.can_alloc(N + 2u * N * N + 2u * N * N + 4u * N * N + N +
                             2u * N * N));

        std::vector<struct neuron> neurons;
        for (int i = 0; i < N; i++) {
            struct neuron neuron_model = make_neuron(&sim);
            neurons.emplace_back(neuron_model);
        }

        std::vector<struct synapse> synapses;
        for (int i = 0; i < N; i++) {
            for (int j = 0; j < N; j++) {
                struct synapse synapse_model =
                  make_synapse(&sim,
                               i,
                               j,
                               sim.models.get(neurons[i].cross),
                               1,
                               sim.models.get(neurons[j].cross),
                               1);
                synapses.emplace_back(synapse_model);
            }
        }

        sim.limits.set_bound(0_t, 30_t);
        expect(!!sim.initialize());

        do {
            expect(!!sim.run());
        } while (not sim.current_time_expired());
    };
#endif
    };

    "bouncing-ball"_test = [] {
        irt::simulation sim;

        expect(fatal(sim.can_alloc(28)));
        expect(fatal(sim.hsms.can_alloc(3)));

        auto& mdl_0 = sim.alloc<irt::qss3_integrator>();
        sim.parameters[sim.get_id(mdl_0)].reals = {
            0.575, 0.0100000000000000, 0.00000000000000000, 0.00000000000000000
        };

        auto& mdl_1 = sim.alloc<irt::qss3_integrator>();
        sim.parameters[sim.get_id(mdl_1)].reals = { 0.50000000000000000,
                                                    0.01000000000000000,
                                                    0.00000000000000000,
                                                    0.00000000000000000 };

        auto& mdl_2                             = sim.alloc<irt::constant>();
        sim.parameters[sim.get_id(mdl_2)].reals = { -0.10000000000000001,
                                                    0.00000000000000000,
                                                    0.00000000000000000,
                                                    0.00000000000000000 };

        auto& mdl_3 = sim.alloc<irt::qss3_multiplier>();
        sim.parameters[sim.get_id(mdl_3)].reals = { 0.00000000000000000,
                                                    0.00000000000000000,
                                                    0.00000000000000000,
                                                    0.00000000000000000 };

        auto& mdl_4 = sim.alloc<irt::qss3_integrator>();
        sim.parameters[sim.get_id(mdl_4)].reals = { 0.00000000000000000,
                                                    0.01000000000000000,
                                                    0.00000000000000000,
                                                    0.00000000000000000 };

        auto& mdl_5 = sim.alloc<irt::qss3_integrator>();
        sim.parameters[sim.get_id(mdl_5)].reals = { 10.50000000000000000,
                                                    0.00010000000000000,
                                                    0.00000000000000000,
                                                    0.00000000000000000 };

        auto& mdl_6 = sim.alloc<irt::qss3_multiplier>();
        sim.parameters[sim.get_id(mdl_6)].reals = { 0.00000000000000000,
                                                    0.00000000000000000,
                                                    0.00000000000000000,
                                                    0.00000000000000000 };

        auto& mdl_7                             = sim.alloc<irt::constant>();
        sim.parameters[sim.get_id(mdl_7)].reals = { 9.81000000000000050,
                                                    0.00000000000000000,
                                                    0.00000000000000000,
                                                    0.00000000000000000 };

        auto& mdl_8                             = sim.alloc<irt::qss3_wsum_3>();
        sim.parameters[sim.get_id(mdl_8)].reals = { -1.00000000000000000,
                                                    1.00000000000000000,
                                                    -1.00000000000000000,
                                                    0.00000000000000000 };

        auto& mdl_9 = sim.alloc<irt::qss3_multiplier>();
        sim.parameters[sim.get_id(mdl_9)].reals = { 0.00000000000000000,
                                                    0.00000000000000000,
                                                    0.00000000000000000,
                                                    0.00000000000000000 };

        auto& mdl_10                             = sim.alloc<irt::constant>();
        sim.parameters[sim.get_id(mdl_10)].reals = { 30.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000 };

        auto& mdl_11                             = sim.alloc<irt::constant>();
        sim.parameters[sim.get_id(mdl_11)].reals = { 100000.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000 };

        auto& mdl_12 = sim.alloc<irt::qss3_multiplier>();
        sim.parameters[sim.get_id(mdl_12)].reals = { 0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000 };

        auto& mdl_13 = sim.alloc<irt::qss3_wsum_2>();
        sim.parameters[sim.get_id(mdl_13)].reals = { 1.00000000000000000,
                                                     -1.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000 };

        auto& mdl_14 = sim.alloc<irt::qss3_wsum_2>();
        sim.parameters[sim.get_id(mdl_14)].reals = { 1.00000000000000000,
                                                     -1.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000 };

        auto& mdl_15                             = sim.alloc<irt::constant>();
        sim.parameters[sim.get_id(mdl_15)].reals = { 10.50000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000 };

        auto& mdl_16 = sim.alloc<irt::qss3_quantizer>();
        sim.parameters[sim.get_id(mdl_16)].reals = { 1.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000 };

        auto& mdl_17                             = sim.alloc<irt::qss3_sum_2>();
        sim.parameters[sim.get_id(mdl_17)].reals = { 0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000 };

        auto& mdl_18                             = sim.alloc<irt::qss3_cross>();
        sim.parameters[sim.get_id(mdl_18)].reals = { 0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000 };

        auto& mdl_19 = sim.alloc<irt::qss3_flipflop>();
        sim.parameters[sim.get_id(mdl_19)].reals = { 0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000 };

        auto& mdl_20                             = sim.alloc<irt::constant>();
        sim.parameters[sim.get_id(mdl_20)].reals = { 0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000 };

        auto& mdl_21                             = sim.alloc<irt::constant>();
        sim.parameters[sim.get_id(mdl_21)].reals = { 1.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000 };

        auto& mdl_22 = sim.alloc<irt::qss3_flipflop>();
        sim.parameters[sim.get_id(mdl_22)].reals = { 0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000 };

        auto& mdl_23 = sim.alloc<irt::qss3_multiplier>();
        sim.parameters[sim.get_id(mdl_23)].reals = { 0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000 };

        auto& mdl_24                             = sim.alloc<irt::constant>();
        sim.parameters[sim.get_id(mdl_24)].reals = { 1.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000 };

        auto& mdl_25 = sim.alloc<irt::qss3_multiplier>();
        sim.parameters[sim.get_id(mdl_25)].reals = { 0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000 };

        auto& mdl_26                             = sim.alloc<irt::counter>();
        sim.parameters[sim.get_id(mdl_26)].reals = { 0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000 };

        auto& mdl_27                             = sim.alloc<irt::counter>();
        sim.parameters[sim.get_id(mdl_27)].reals = { 0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000,
                                                     0.00000000000000000 };

        expect(sim.connect_dynamics(mdl_0, 0, mdl_14, 1).has_value());
        expect(sim.connect_dynamics(mdl_1, 0, mdl_0, 0).has_value());
        expect(sim.connect_dynamics(mdl_1, 0, mdl_3, 1).has_value());
        expect(sim.connect_dynamics(mdl_2, 0, mdl_3, 0).has_value());
        expect(sim.connect_dynamics(mdl_2, 0, mdl_6, 0).has_value());
        expect(sim.connect_dynamics(mdl_3, 0, mdl_1, 0).has_value());
        expect(sim.connect_dynamics(mdl_4, 0, mdl_5, 0).has_value());
        expect(sim.connect_dynamics(mdl_4, 0, mdl_6, 1).has_value());
        expect(sim.connect_dynamics(mdl_4, 0, mdl_9, 1).has_value());
        expect(sim.connect_dynamics(mdl_5, 0, mdl_13, 0).has_value());
        expect(sim.connect_dynamics(mdl_6, 0, mdl_8, 1).has_value());
        expect(sim.connect_dynamics(mdl_7, 0, mdl_8, 0).has_value());
        expect(sim.connect_dynamics(mdl_8, 0, mdl_4, 0).has_value());
        expect(sim.connect_dynamics(mdl_9, 0, mdl_17, 0).has_value());
        expect(sim.connect_dynamics(mdl_10, 0, mdl_9, 0).has_value());
        expect(sim.connect_dynamics(mdl_11, 0, mdl_12, 0).has_value());
        expect(sim.connect_dynamics(mdl_12, 0, mdl_17, 1).has_value());
        expect(sim.connect_dynamics(mdl_13, 0, mdl_12, 1).has_value());
        expect(sim.connect_dynamics(mdl_13, 0, mdl_18, 0).has_value());
        expect(sim.connect_dynamics(mdl_14, 0, mdl_16, 0).has_value());
        expect(sim.connect_dynamics(mdl_15, 0, mdl_14, 0).has_value());
        expect(sim.connect_dynamics(mdl_16, 0, mdl_13, 1).has_value());
        expect(sim.connect_dynamics(mdl_17, 0, mdl_25, 1).has_value());
        expect(sim.connect_dynamics(mdl_18, 0, mdl_19, 1).has_value());
        expect(sim.connect_dynamics(mdl_18, 1, mdl_22, 1).has_value());
        expect(sim.connect_dynamics(mdl_19, 0, mdl_23, 0).has_value());
        expect(sim.connect_dynamics(mdl_19, 0, mdl_26, 0).has_value());
        expect(sim.connect_dynamics(mdl_20, 0, mdl_19, 0).has_value());
        expect(sim.connect_dynamics(mdl_21, 0, mdl_22, 0).has_value());
        expect(sim.connect_dynamics(mdl_22, 0, mdl_23, 0).has_value());
        expect(sim.connect_dynamics(mdl_22, 0, mdl_27, 0).has_value());
        expect(sim.connect_dynamics(mdl_23, 0, mdl_25, 0).has_value());
        expect(sim.connect_dynamics(mdl_24, 0, mdl_23, 1).has_value());
        expect(sim.connect_dynamics(mdl_25, 0, mdl_8, 2).has_value());
        sim.limits.set_bound(0_t, 10_t);
        expect(fatal(sim.srcs.prepare().has_value()));
        expect(fatal(sim.initialize().has_value()));

        do {
            expect(sim.run().has_value());
        } while (not sim.current_time_expired());

        expect(ge(mdl_26.event_number, static_cast<irt::i64>(18))); // 20
        expect(eq(mdl_26.last_value, 0));

        expect(ge(mdl_27.event_number, static_cast<irt::i64>(17))); // 19
        expect(eq(mdl_27.last_value, 1));
    };
}
