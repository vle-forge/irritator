// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <boost/ut.hpp>

#include "world.hpp"

#include <irritator/helpers.hpp>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <random>

namespace ut = boost::ut;

using namespace wtest;

namespace {

// A valid dump of the test world needs 33 KB: a corrupted input must not
// get more than a few times that (and the tests stay fast).
constexpr std::size_t fuzz_limit = 256u * 1024u;

bool load_dump(simulation& sim, const bytes& b, std::size_t limit = 0) noexcept
{
    binary_reader r(b);
    if (limit != 0)
        r.set_allocation_limit(limit);

    return read_simulation(r, sim).has_value();
}

bool load_snapshot(simulation&  sim,
                   const bytes& b,
                   std::size_t  limit = 0) noexcept
{
    binary_reader r(b);
    if (limit != 0)
        r.set_allocation_limit(limit);

    return read_snapshot(r, sim).has_value();
}

bool is_empty(const simulation& sim) noexcept
{
    return sim.models.size() == 0 and sim.observers.size() == 0 and
           sim.nodes.size() == 0 and sim.output_ports.size() == 0 and
           sim.dated_messages.size() == 0 and sim.sched.empty();
}

// The compiler assumes that a pointer to an over-aligned type is aligned (it
// folds @c address % alignment to 0): look at the address through a function
// that only sees a @c void*.
#if defined(_MSC_VER)
__declspec(noinline)
#else
__attribute__((noinline))
#endif
bool is_aligned(const void* p, std::size_t alignment) noexcept
{
    return reinterpret_cast<std::uintptr_t>(p) % alignment == 0;
}

struct alignas(64) over_aligned_column {
    double value = 0.0;
};

enum class over_aligned_id : std::uint32_t;

error_code error_of(const status& s) noexcept { return s.error(); }

/// A simulation wrapper and its embedded simulation. The original simulation
/// is a generator and two counters observed by the selections, the time advance
/// of the generator is the factor (0.5, 1 or 2): three copies. A generator of
/// the root simulation sends the time to run (1, 2, 3...) to the wrapper every
/// 5 time units (the wrapper sends its results before the next message).
struct wrapper_world {
    model_id               wrapper  = undefined<model_id>();
    model_id               best     = undefined<model_id>();
    embedded_simulation_id embedded = undefined<embedded_simulation_id>();
};

void build_wrapper_world(simulation&                        sim,
                         const simulation_wrapper::run_type run,
                         wrapper_world&                     w) noexcept
{
    debug::ensure(sim.sims.reserve(1));
    auto& e    = sim.sims.alloc();
    w.embedded = sim.sims.get_id(e);

    auto& orig = e.sim;
    orig.limits.set_bound(0_t, 10_t);
    auto& o_gen  = orig.alloc<generator>();
    auto& o_cnt1 = orig.alloc<counter>();
    auto& o_cnt2 = orig.alloc<counter>();
    orig.parameters[get_index(orig.get_id(o_gen))].clear().set_generator_ta(
      1.0);
    debug::ensure(orig.connect_dynamics(o_gen, 0, o_cnt1, 0));
    debug::ensure(orig.connect_dynamics(o_gen, 0, o_cnt2, 0));

    debug::ensure(e.factors.reserve(1) and e.selections.reserve(2));

    const auto f                  = e.factors.alloc_id();
    e.factors.get<model_id>(f)    = orig.get_id(o_gen);
    e.factors.get<name_str>(f)    = "ta";
    e.factors.get<factor_type>(f) = factor_type::fixed;
    auto& values                  = e.factors.get<fixed_factor>(f).values;
    debug::ensure(values.resize(3));
    values[0] = 0.5;
    values[1] = 1.0;
    values[2] = 2.0;

    for (const auto& [cnt, c] :
         { std::pair{ orig.get_id(o_cnt1), criteria_type::max },
           std::pair{ orig.get_id(o_cnt2), criteria_type::min_last } }) {
        const auto s                       = e.selections.alloc_id();
        e.selections.get<model_id>(s)      = cnt;
        e.selections.get<name_str>(s)      = "events";
        e.selections.get<criteria_type>(s) = c;
    }

    e.objective.method                = optimization_method::simple;
    e.objective.type                  = optimization_type::maximize;
    e.objective.simple_params.primary = *e.selections.begin();

    // the root simulation

    sim.limits.set_bound(0_t, 20_t);

    const real times[] = { 1, 2, 3, 4, 5, 6 };
    debug::ensure(sim.srcs.constant_sources.reserve(1));
    auto& cst = sim.srcs.constant_sources.alloc(times);

    auto& gen = sim.alloc<generator>();
    sim.parameters[get_index(sim.get_id(gen))]
      .clear()
      .set_generator_ta(5.0)
      .set_generator_value(source_type::constant,
                           sim.srcs.constant_sources.get_id(cst));

    auto& wrp = sim.alloc<simulation_wrapper>();
    w.wrapper = sim.get_id(wrp);
    debug::ensure(wrp.x.resize(3) and wrp.y.resize(3));

    auto& p = sim.parameters[get_index(w.wrapper)];
    p.integers[simulation_wrapper_tag::run] = ordinal(run);
    p.integers[simulation_wrapper_tag::id]  = ordinal(w.embedded);

    // with the complete mode, each message initializes and runs the copies
    if (run == simulation_wrapper::run_type::complete)
        debug::ensure(sim.connect_dynamics(gen, 0, wrp, 0));

    debug::ensure(sim.connect_dynamics(gen, 0, wrp, 1));

    for (int i = 0; i != 3; ++i) {
        auto& c = sim.alloc<counter>();
        if (i == 0)
            w.best = sim.get_id(c);

        debug::ensure(sim.connect_dynamics(wrp, i, c, 0));
    }
}

/// A chain of embedded simulations: the root simulation contains an embedded
/// simulation of depth 1 that contains an embedded simulation of depth 2...
void build_embedded_chain(simulation& sim, const int depth) noexcept
{
    simulation* current = &sim;

    for (int i = 0; i != depth; ++i) {
        debug::ensure(current->sims.reserve(1));
        current = &current->sims.alloc().sim;
    }
}

} // namespace

ut::suite<"irt::binary simulation"> simulation_suite = [] {
    using namespace ut;
    using namespace ut::literals;

    "snapshot: the run after a rollback is the run that was rolled back"_test =
      [] {
          simulation sim;
          world      w;
          build_world(sim, w);
          expect(start(sim));
          expect(run_steps(sim, 100));

          const auto at_100 = snapshot(sim);
          expect(not at_100.empty());

          expect(run_steps(sim, 200));
          const auto original = dump(sim);
          expect(not original.empty());

          // the same simulation, back in time

          expect(load_snapshot(sim, at_100));
          expect(same(snapshot(sim), at_100, "fixed point"))
            << "the snapshot is a fixed point";

          expect(run_steps(sim, 200));
          expect(same(dump(sim), original, "rollback"))
            << "same models, same observers";

          // and again, from the same snapshot

          expect(load_snapshot(sim, at_100));
          expect(run_steps(sim, 200));
          expect(same(dump(sim), original, "rollback 2"));
      };

    "snapshot: a simulation built the same way replays the same run"_test = [] {
        simulation a;
        world      wa;
        build_world(a, wa);
        expect(start(a));
        expect(run_steps(a, 100));
        const auto at_100 = snapshot(a);
        expect(run_steps(a, 200));

        simulation b;
        world      wb;
        build_world(b, wb);
        expect(start(b));
        expect(run_steps(b, 7)); // another time, other models state

        expect(load_snapshot(b, at_100));
        expect(run_steps(b, 200));
        expect(same(dump(a), dump(b), "built the same way"));
    };

    "dump: a new simulation replays the same run"_test = [] {
        simulation sim;
        world      w;
        build_world(sim, w);
        expect(start(sim));
        expect(run_steps(sim, 100));

        const auto at_100 = dump(sim);
        expect(not at_100.empty());
        expect(run_steps(sim, 200));

        simulation fresh;
        expect(load_dump(fresh, at_100));
        expect(same(dump(fresh), at_100, "dump fixed point"))
          << "the dump is a fixed point";
        expect(fresh.current_time() == sim.limits.begin() or
               fresh.current_time() > 0.0_t);

        expect(run_steps(fresh, 200));
        expect(same(dump(fresh), dump(sim), "fresh"));
    };

    "dump: the models keep their identifiers and the next identifiers"_test =
      [] {
          simulation sim;
          world      w;
          build_world(sim, w);
          expect(start(sim));
          expect(run_steps(sim, 50));

          // a hole in the models

          sim.deallocate(w.cnt_hsm);
          const auto bytes_with_hole = dump(sim);
          expect(not bytes_with_hole.empty());

          simulation fresh;
          expect(load_dump(fresh, bytes_with_hole));

          expect(fresh.models.exists(w.integ));
          expect(fresh.models.exists(w.hsm_model));
          expect(not fresh.models.exists(w.cnt_hsm));
          expect(fresh.models.size() == sim.models.size());

          auto& a = sim.alloc<counter>();
          auto& b = fresh.alloc<counter>();
          expect(sim.get_id(a) == fresh.get_id(b))
            << "the next identifier is the one of the original";
      };

    "dump: two identical runs give identical bytes"_test = [] {
        simulation a, b;
        world      wa, wb;
        build_world(a, wa);
        build_world(b, wb);
        expect(start(a) and start(b));
        expect(run_steps(a, 120) and run_steps(b, 120));

        expect(same(dump(a), dump(b), "identical runs"));
        expect(same(snapshot(a), snapshot(b), "identical runs, snapshot"));
        expect(same(dump(a), dump(a), "twice"))
          << "writing does not change the simulation";
    };

    "dump: the buffers of the sources are bound again"_test = [] {
        simulation sim;
        world      w;
        build_world(sim, w);
        expect(start(sim));
        expect(run_steps(sim, 60));

        simulation fresh;
        expect(load_dump(fresh, dump(sim)));

        auto* gr = fresh.models.try_to_get(w.gen_rnd);
        auto* gc = fresh.models.try_to_get(w.gen_cst);
        expect(gr != nullptr and gc != nullptr);

        auto& rnd = get_dyn<generator>(*gr);
        auto& cst = get_dyn<generator>(*gc);

        // each source of the generator owns its state
        expect(rnd.source_ta.buffer.data() ==
               rnd.src_data_ta.chunk_real.data());
        expect(rnd.source_ta.buffer.size() == 2u);
        expect(rnd.source_value.buffer.data() ==
               rnd.src_data_value.chunk_real.data());

        const auto* c = fresh.srcs.constant_sources.try_to_get(w.cst);
        expect(c != nullptr);
        expect(cst.source_ta.buffer.data() == c->buffer.data());
        expect(cst.source_ta.buffer.size() == 3u);

        // and the same as the original

        auto& orig = get_dyn<generator>(*sim.models.try_to_get(w.gen_cst));
        expect(cst.source_ta.index == orig.source_ta.index);
        auto& orig_rnd = get_dyn<generator>(*sim.models.try_to_get(w.gen_rnd));
        expect(rnd.src_data_ta.chunk_id == orig_rnd.src_data_ta.chunk_id);
        expect(rnd.src_data_value.chunk_id == orig_rnd.src_data_value.chunk_id);
    };

    "dump: file"_test = [] {
        simulation sim;
        world      w;
        build_world(sim, w);
        expect(start(sim));
        expect(run_steps(sim, 80));

        const auto tmp    = std::filesystem::temp_directory_path();
        const auto name_p = (tmp / "irt-binary-simulation-test.bin").string();
        const path p(name_p);
        expect(save_simulation(p, sim).has_value());

        simulation fresh;
        expect(load_simulation(p, fresh).has_value());
        expect(same(dump(fresh), dump(sim), "file"));

        simulation limited;
        const auto ret = load_simulation(p, limited, 64);
        expect(not ret.has_value()) << "allocation limit";
        expect(is_empty(limited));

        const auto name_m = (tmp / "irt-binary-simulation-test-missing.bin")
                              .string();
        const path missing(name_m);
        simulation nothing;
        expect(not load_simulation(missing, nothing).has_value());
    };

    "refuse to write an inconsistent simulation"_test = [] {
        {
            simulation sim;
            world      w;
            build_world(sim, w);
            expect(start(sim));

            auto* mdl = sim.models.try_to_get(w.gain);
            expect(mdl != nullptr);

            // the handle of a model must designate its own node

            const auto handle = mdl->handle;
            mdl->handle       = 4000u;
            binary_writer wr;
            const auto    ret = write_snapshot(wr, sim);
            expect(not ret.has_value());
            expect(error_of(ret) == make_error(simulation_errc::range_error));
            mdl->handle = handle;

            expect(not dump(sim).empty());

            // an observer must point to its own model

            auto* a = sim.models.try_to_get(w.cnt_cst);
            auto* b = sim.models.try_to_get(w.cnt_queue);
            std::swap(a->obs_id, b->obs_id);
            expect(dump(sim).empty());
            std::swap(a->obs_id, b->obs_id);
            expect(not dump(sim).empty());

            // a model that references something that does not exist

            auto& g = get_dyn<generator>(*sim.models.try_to_get(w.gen_cst));
            const auto old = g.y[0];
            g.y[0]         = static_cast<output_port_id>(0x700000009ull);
            expect(dump(sim).empty());
            g.y[0] = old;
            expect(not dump(sim).empty());
        }

        {
            // a value the writer can not write

            simulation sim;
            world      w;
            build_world(sim, w);
            expect(start(sim));

            sim.srcs.constant_sources.get(w.cst).length = 513;
            expect(dump(sim).empty()) << "more values than the buffer holds";
            sim.srcs.constant_sources.get(w.cst).length = 3;
            expect(not dump(sim).empty());

            auto*      mdl  = sim.models.try_to_get(w.integ);
            const auto type = mdl->type;
            mdl->type       = static_cast<dynamics_type>(250);
            expect(dump(sim).empty());
            expect(snapshot(sim).empty());
            mdl->type = type;
            expect(not dump(sim).empty());
        }

        {
            // a list of blocks that loops

            simulation sim;
            expect(sim.nodes.can_alloc(1));
            auto& block = sim.nodes.alloc();
            block.next  = sim.nodes.get_id(block);
            auto& port  = sim.output_ports.alloc();
            port.next   = sim.nodes.get_id(block);
            expect(dump(sim).empty());

            block.next = undefined<block_node_id>();
            expect(not dump(sim).empty());
        }
    };

    "the reader refuses what the writer lets through"_test = [] {
        auto refused = [](auto&& mutate) {
            simulation sim;
            world      w;
            build_world(sim, w);
            expect(start(sim));
            expect(run_steps(sim, 20));
            mutate(sim, w);

            const auto b = dump(sim);
            expect(not b.empty());

            simulation fresh;
            expect(not load_dump(fresh, b));
            expect(is_empty(fresh));
            expect(fresh.srcs.random_sources.size() == 0u);
        };

        refused([](simulation& sim, world& w) {
            sim.hsms.get(w.machine).states[1].if_transition = 254;
        });

        refused([](simulation& sim, world& w) {
            get_dyn<hsm_wrapper>(*sim.models.try_to_get(w.hsm_model))
              .exec.messages = 9;
        });

        refused([](simulation& sim, world& w) {
            get_dyn<hsm_wrapper>(*sim.models.try_to_get(w.hsm_model))
              .exec.current_state = 254;
        });

        refused([](simulation& sim, world& w) {
            sim.srcs.random_sources.get(w.rnd)
              .distribution = static_cast<distribution_type>(200);
        });

        refused([](simulation& sim, world& w) {
            get_dyn<generator>(*sim.models.try_to_get(w.gen_cst))
              .source_ta.type = static_cast<source_type>(9);
        });

        refused([](simulation& sim, world& w) {
            // a source that views a buffer that does not exist
            get_dyn<generator>(*sim.models.try_to_get(w.gen_cst))
              .source_ta.id = constant_source_id{ 0x30007u };
        });

        refused([](simulation& sim, world& w) {
            // the position is outside of the buffer
            get_dyn<generator>(*sim.models.try_to_get(w.gen_cst))
              .source_ta.index = 44;
        });
    };

    "truncated input: every strict prefix is refused and leaves nothing"_test =
      [] {
          simulation sim;
          world      w;
          build_world(sim, w);
          expect(start(sim));
          expect(run_steps(sim, 60));

          const auto d = dump(sim);
          const auto s = snapshot(sim);
          expect(not d.empty() and not s.empty());

          simulation target;
          world      wt;
          build_world(target, wt);
          expect(start(target));

          int accepted = 0;
          for (std::size_t n = 0; n != d.size(); ++n) {
              const bytes prefix(d.begin(), d.begin() + static_cast<long>(n));
              if (load_dump(target, prefix) or not is_empty(target))
                  ++accepted;
          }
          expect(accepted == 0_i) << "prefixes of the dump";

          accepted = 0;
          for (std::size_t n = 0; n != s.size(); ++n) {
              const bytes prefix(s.begin(), s.begin() + static_cast<long>(n));
              if (load_snapshot(target, prefix) or not is_empty(target))
                  ++accepted;
          }
          expect(accepted == 0_i) << "prefixes of the snapshot";

          // the reader stops after the record

          bytes more = d;
          more.push_back(0xAA);
          more.push_back(0xBB);
          binary_reader r(more);
          expect(read_simulation(r, target).has_value());
          expect(r.remaining() == 2_u);
      };

    "corrupted input: refused, or accepted as a consistent state"_test = [] {
        simulation sim;
        world      w;
        build_world(sim, w);
        expect(start(sim));
        expect(run_steps(sim, 60));

        const auto d = dump(sim);
        const auto s = snapshot(sim);

        simulation target, other;

        const bool full = std::getenv("IRT_FUZZ_FULL") != nullptr;

        auto probe = [&](const bytes& original, auto&& load, auto&& write,
                         std::size_t step, u8 mask) {
            int bad = 0, accepted = 0;

            for (std::size_t i = 0; i < original.size(); i += step) {
                bytes b = original;
                b[i] ^= mask;

                if (load(target, b)) {
                    ++accepted;

                    // the fixed point costs three more passes: one accepted
                    // state out of four by default, all with IRT_FUZZ_FULL.
                    if (not full and accepted % 4 != 1)
                        continue;

                    // a state that is accepted is a state that can be written
                    // and read again, and that is a fixed point.

                    const auto again = write(target);
                    if (again.empty() or not load(other, again) or
                        write(other) != again)
                        ++bad;
                } else if (not is_empty(target)) {
                    ++bad;
                }
            }

            return std::pair{ bad, accepted };
        };

        auto load_d = [](simulation& sim_, const bytes& b) {
            return load_dump(sim_, b, fuzz_limit);
        };
        auto load_s = [](simulation& sim_, const bytes& b) {
            return load_snapshot(sim_, b, fuzz_limit);
        };
        auto write_d = [](const simulation& sim_) { return dump(sim_); };
        auto write_s = [](const simulation& sim_) { return snapshot(sim_); };

        // the snapshot is read in a simulation of the same shape

        build_world(other, *std::make_unique<world>());
        expect(start(other));
        build_world(target, *std::make_unique<world>());
        expect(start(target));

        int bad = 0, accepted = 0;
        // Two masks by default (the lowest bit, then every bit). Set the
        // environment variable IRT_FUZZ_FULL for an exhaustive run.
        const std::vector<u8> masks = full ? std::vector<u8>{ 0x01, 0x80, 0xff }
                                           : std::vector<u8>{ 0x01, 0xff };

        for (const u8 mask : masks) {
            auto [b1, a1] = probe(d, load_d, write_d, 1, mask);
            auto [b2, a2] = probe(s, load_s, write_s, 1, mask);
            bad += b1 + b2;
            accepted += a1 + a2;
        }

        expect(bad == 0_i);
        std::printf("corrupted inputs: %d accepted as a consistent state\n",
                    accepted);
    };

    "allocation limit"_test = [] {
        simulation sim;
        world      w;
        build_world(sim, w);
        expect(start(sim));
        expect(run_steps(sim, 30));
        const auto d = dump(sim);

        simulation target;
        expect(not load_dump(target, d, 100));
        expect(is_empty(target));
        expect(load_dump(target, d, 100u * 1024u * 1024u));
        expect(same(dump(target), d, "limit"));
    };

    "rollback to several points, in any order"_test = [] {
        simulation sim;
        world      w;
        build_world(sim, w);
        expect(start(sim));

        std::vector<bytes> snaps, finals;
        for (int i = 0; i != 6; ++i) {
            expect(run_steps(sim, 40));
            snaps.push_back(snapshot(sim));
        }

        // what each snapshot leads to, 50 steps after

        for (const auto& sn : snaps) {
            expect(load_snapshot(sim, sn));
            expect(run_steps(sim, 50));
            finals.push_back(dump(sim));
        }

        std::mt19937 rng(7);
        for (int k = 0; k != 30; ++k) {
            const auto i = rng() % snaps.size();
            expect(load_snapshot(sim, snaps[i]));
            expect(run_steps(sim, 50));
            expect(same(dump(sim), finals[i], "any order"));
        }
    };

    "heap: any legal sequence of scheduler operations gives a state the "
    "writer accepts and the reader restores"_test = [] {
        simulation sim;
        world      w;
        build_world(sim, w);

        std::vector<model_id> ids;
        for (int i = 0; i != 150; ++i)
            ids.push_back(sim.get_id(sim.alloc<irt::constant>()));

        expect(start(sim));

        std::mt19937                           rng(42);
        std::uniform_real_distribution<double> dist(0.0, 50.0);
        irt::vector<model_id>                  popped;
        std::vector<model_id>                  detached;
        int                                    refused = 0, bad = 0;

        simulation other;
        build_world(other, *std::make_unique<world>());

        for (int step = 0; step != 4000; ++step) {
            const auto k = rng() % 6;

            if (k == 0 or k == 1) { // update a model in the tree
                auto id = ids[rng() % ids.size()];
                if (auto* m = sim.models.try_to_get(id);
                    m and sim.sched.is_in_tree(m->handle)) {
                    // the preconditions of the scheduler compare with
                    // model::tn, so keep it above any new date.
                    const auto tn = irt::time_domain::from_real(dist(rng));
                    m->tn         = 1e9_t;
                    if (tn < sim.sched.tn(m->handle))
                        sim.sched.decrease(*m, tn);
                    else
                        sim.sched.increase(*m, tn);
                    m->tn = tn;
                }
            } else if (k == 2) { // remove
                auto id = ids[rng() % ids.size()];
                if (auto* m = sim.models.try_to_get(id);
                    m and sim.sched.is_in_tree(m->handle)) {
                    sim.sched.remove(*m);
                    detached.push_back(id);
                }
            } else if (k == 3 or k == 4) { // reintegrate
                if (not detached.empty()) {
                    const auto i = rng() % detached.size();
                    auto*      m = sim.models.try_to_get(detached[i]);
                    if (m) {
                        m->tn = irt::time_domain::from_real(dist(rng));
                        sim.sched.reintegrate(*m, m->tn);
                    }
                    detached[i] = detached.back();
                    detached.pop_back();
                }
            } else if (not sim.sched.empty()) { // pop all the earliest
                popped.clear();
                sim.sched.pop(popped);
                for (auto id : popped)
                    detached.push_back(id);
            }

            if (step % 7 == 0) {
                const auto d = dump(sim);
                if (d.empty()) {
                    ++refused;
                    continue;
                }

                if (not load_dump(other, d) or dump(other) != d)
                    ++bad;
            }
        }

        expect(refused == 0_i) << "the writer refuses a legal heap";
        expect(bad == 0_i) << "the reader rejects or changes a legal heap";
    };

    "dynamics: the priority model survives a dump"_test = [] {
        simulation sim;
        auto&      prio = sim.alloc<qss3_priority_4>();
        sim.parameters[get_index(sim.get_id(prio))]
          .clear()
          .integers[3] = ordinal(priority_selection::mean);

        for (int i = 0; i != 4; ++i) {
            auto& cst = sim.alloc<irt::constant>();
            sim.parameters[get_index(sim.get_id(cst))].clear().set_constant(
              i + 1.0, 1.0);
            ut::expect(sim.connect_dynamics(cst, 0, prio, 3).has_value());
        }

        ut::expect(start(sim));
        ut::expect(run_steps(sim, 2));
        ut::expect(ut::eq(prio.value[0], 2.5));

        const auto d = dump(sim);
        simulation fresh;
        ut::expect(ut::fatal(load_dump(fresh, d)));

        const auto& mdl = fresh.models.get(sim.get_id(prio));
        ut::expect(ut::fatal(mdl.type == dynamics_type::qss3_priority_4));
        const auto& read = get_dyn<qss3_priority_4>(mdl);
        ut::expect(read.selections == prio.selections);
        ut::expect(read.value == prio.value);
        ut::expect(ut::eq(read.sigma, prio.sigma));
    };

    "dynamics: every byte of every dynamics is written"_test = [] {
        // The reader of a dump refuses nothing here: it is the writer that
        // must not omit a byte. A model whose bytes are all set to a
        // pattern must read back with the same bytes, padding excepted.

        simulation sim;
        world      w;
        build_world(sim, w);
        expect(start(sim));
        expect(run_steps(sim, 20));

        const auto d = dump(sim);
        expect(not d.empty());

        simulation fresh;
        expect(load_dump(fresh, d));

        // every model, byte by byte, with the padding cleared

        int different = 0, total = 0;
        for (const model* pa = nullptr; sim.models.next(pa);) {
            const model& a  = *pa;
            const auto   id = sim.models.get_id(a);
            const auto*  b  = fresh.models.try_to_get(id);
            ++total;
            if (not b or a.type != b->type) {
                ++different;
                continue;
            }

            dispatch(a, [&]<typename Dyn>(const Dyn& da) {
                const auto& db = get_dyn<Dyn>(*b);
                // Padding, and what the constructor leaves uninitialized,
                // differ between a construction in a storage filled with
                // 0x00 and one filled with 0xFF: those bytes are not
                // compared. Raw bytes: the copy constructors of the dynamics
                // skip fields.
                alignas(Dyn) unsigned char z0[sizeof(Dyn)], z1[sizeof(Dyn)];
                std::memset(z0, 0x00, sizeof(Dyn));
                std::memset(z1, 0xff, sizeof(Dyn));
                new (z0) Dyn();
                new (z1) Dyn();

                const auto* pa = reinterpret_cast<const unsigned char*>(&da);
                const auto* pb = reinterpret_cast<const unsigned char*>(&db);
                // the span of a source points into the buffers of its own
                // simulation: the addresses differ.
                bool skip[sizeof(Dyn)] = {};
                auto mark              = [&](const auto& src) {
                    const auto off = static_cast<std::size_t>(
                      reinterpret_cast<const unsigned char*>(&src) -
                      reinterpret_cast<const unsigned char*>(&da));
                    for (std::size_t k = 0; k != sizeof(src.buffer); ++k)
                        skip[off + k] = true;
                };
                if constexpr (requires { da.source_ta.buffer; })
                    mark(da.source_ta);
                if constexpr (requires { da.source_value.buffer; })
                    mark(da.source_value);

                for (std::size_t o = 0; o != sizeof(Dyn); ++o) {
                    if (not skip[o] and z0[o] == z1[o] and pa[o] != pb[o]) {
                        ++different;
                        break;
                    }
                }
            });
        }

        expect(total > 0_i);
        expect(different == 0_i);
    };

    "memory: the observers respect their alignment (shared_buffer is "
    "aligned on 64 bytes)"_test = [] {
        // Regression test: data_array allocated its items with the default
        // alignment (16) and clang -O2 used aligned stores to build the
        // observers.

        for (const int capacity : { 8, 100, 1000, 5000 }) {
            simulation sim;
            expect(sim.observers.reserve(capacity));

            int misaligned = 0;
            for (int i = 0; i != 4; ++i) {
                auto& mdl = sim.alloc<irt::constant>();
                expect(sim.observe(sim.models.get(sim.get_id(mdl)), 1.0_t)
                         .has_value());
            }

            for (const auto& obs : sim.observers)
                if (not is_aligned(&obs, alignof(observer)))
                    ++misaligned;

            expect(misaligned == 0_i) << "capacity" << capacity;
        }
    };

    "memory: the extra columns of an id_data_array respect their alignment"_test =
      [] {
          using array_type = id_data_array<
            int, over_aligned_id, allocator<new_delete_memory_resource>,
            over_aligned_column>;

          for (const int capacity : { 8, 100, 5000 }) {
              array_type  array(capacity);
              const void* base = array.get<over_aligned_column>().get();
              expect(is_aligned(base, alignof(over_aligned_column)))
                << "reserve" << capacity;

              // growing reallocates the columns
              expect(array.reserve(capacity * 2 + 1));
              base = array.get<over_aligned_column>().get();
              expect(is_aligned(base, alignof(over_aligned_column)))
                << "grow" << capacity;
          }
      };
};

ut::suite<"irt::binary embedded simulations"> embedded_suite = [] {
    using namespace ut;
    using namespace ut::literals;

    // A dump during the simulation: the loaded simulation runs as the
    // original simulation.
    for (const auto run : { simulation_wrapper::run_type::complete,
                            simulation_wrapper::run_type::until }) {
        const auto name = std::string(
                            "dump: the embedded simulations continue (") +
                          std::string(
                            simulation_wrapper::run_type_names[ordinal(run)]) +
                          ")";

        test(name) = [run] {
            simulation    sim;
            wrapper_world w;
            build_wrapper_world(sim, run, w);
            expect(start(sim) >> ut::fatal);
            expect(run_steps(sim, 7) >> ut::fatal);

            const auto middle = dump(sim);
            expect(not middle.empty() >> ut::fatal);

            simulation fresh;
            expect(load_dump(fresh, middle) >> ut::fatal);
            expect(same(dump(fresh), middle, "embedded fixed point"));

            const auto& e = *fresh.sims.try_to_get(w.embedded);
            expect(eq(e.embedded_sims.size(), 3u));
            expect(eq(e.input_parameters.size(), 1u));

            // with the until mode, the copies are dumped during their run
            if (run == simulation_wrapper::run_type::until) {
                const auto& sims    = e.embedded_sims.get<simulation>();
                auto        running = 0;

                for (const auto id : e.embedded_sims) {
                    const auto t = sims[get_index(id)].current_time();
                    running += (0.0_t < t and t < 10.0_t) ? 1 : 0;
                }

                expect(running > 0);
            }

            expect(run_steps(sim, 10));
            expect(run_steps(fresh, 10));
            expect(same(dump(fresh), dump(sim), "embedded continuation"));

            const auto& a = get_dyn<counter>(sim.models.get(w.best));
            const auto& b = get_dyn<counter>(fresh.models.get(w.best));
            expect(a.event_number > 0);
            expect(eq(a.event_number, b.event_number));
            expect(eq(a.sum_values, b.sum_values));
        };
    }

    "snapshot: rollback with embedded simulations"_test = [] {
        simulation    sim;
        wrapper_world w;
        build_wrapper_world(sim, simulation_wrapper::run_type::until, w);
        expect(start(sim) >> ut::fatal);
        expect(run_steps(sim, 5) >> ut::fatal);

        const auto at_5 = snapshot(sim);
        expect(not at_5.empty() >> ut::fatal);

        expect(run_steps(sim, 10));
        const auto original = dump(sim);

        expect(load_snapshot(sim, at_5) >> ut::fatal);
        expect(same(snapshot(sim), at_5, "embedded snapshot fixed point"));
        expect(run_steps(sim, 10));
        expect(same(dump(sim), original, "embedded rollback"));
    };

    "dump: the depth of the embedded simulations is limited"_test = [] {
        simulation deepest;
        build_embedded_chain(deepest, embedded_simulation_max_depth);

        const auto b = dump(deepest);
        expect(not b.empty());

        simulation fresh;
        expect(load_dump(fresh, b));

        simulation too_deep;
        build_embedded_chain(too_deep, embedded_simulation_max_depth + 1);
        expect(dump(too_deep).empty());
        expect(snapshot(too_deep).empty());
    };

    "dump: refuse an inconsistent simulation wrapper"_test = [] {
        {
            // an embedded simulation that does not exist

            simulation sim;
            auto&      wrp = sim.alloc<simulation_wrapper>();
            expect(not dump(sim).empty());

            wrp.sim_id = embedded_simulation_id{ 0x10001u };
            expect(dump(sim).empty());
            expect(snapshot(sim).empty());
        }

        {
            // the ports do not match the embedded simulation

            simulation    sim;
            wrapper_world w;
            build_wrapper_world(sim, simulation_wrapper::run_type::until, w);
            expect(start(sim) >> ut::fatal);
            expect(not dump(sim).empty());

            auto& wrp = get_dyn<simulation_wrapper>(sim.models.get(w.wrapper));
            expect(wrp.x.resize(4));
            expect(dump(sim).empty());
            expect(wrp.x.resize(3));

            auto& e = *sim.sims.try_to_get(w.embedded);
            e.selections.get<criteria_type>(
              *e.selections.begin()) = static_cast<criteria_type>(42);
            expect(dump(sim).empty());
        }
    };

    "dump: an embedded simulation in an untrusted input"_test = [] {
        simulation    sim;
        wrapper_world w;
        build_wrapper_world(sim, simulation_wrapper::run_type::until, w);
        expect(start(sim) >> ut::fatal);
        expect(run_steps(sim, 7) >> ut::fatal);

        const auto b = dump(sim);
        expect(not b.empty() >> ut::fatal);

        // every truncated input is refused and leaves an empty simulation
        for (std::size_t len = 0; len < b.size(); len += 97) {
            const bytes cut(b.begin(),
                            b.begin() + static_cast<std::ptrdiff_t>(len));

            simulation fresh;
            expect(not load_dump(fresh, cut)) << "length" << len;
            expect(is_empty(fresh) and fresh.sims.size() == 0u);
        }

        // flipped bytes never crash
        std::mt19937 rng(42);
        for (int i = 0; i != 2000; ++i) {
            auto corrupted = b;
            corrupted[rng() % corrupted.size()] ^= static_cast<u8>(1 +
                                                                   rng() % 255);

            simulation fresh;
            (void)load_dump(fresh, corrupted, 64u * 1024u * 1024u);
        }
    };
};

ut::suite<"irt::simulation live values"> live_values_suite = [] {
    using namespace ut;
    using namespace ut::literals;

    "send_value: a constant sends a new value in the next step"_test = [] {
        const auto no_break = std::exchange(irt::on_error_callback, nullptr);
        const auto restore  = irt::scope_exit(
          [&]() { irt::on_error_callback = no_break; });

        simulation sim;
        expect(sim.grow_models_to(2) >> ut::fatal);
        auto& cst = sim.alloc<irt::constant>();
        auto& cnt = sim.alloc<counter>();
        sim.parameters[get_index(sim.get_id(cst))].set_constant(1.0);
        expect(sim.connect_dynamics(cst, 0, cnt, 0).has_value() >> ut::fatal);

        expect(start(sim) >> ut::fatal);
        expect(run_steps(sim, 1) >> ut::fatal);
        expect(cnt.event_number == 1_i);
        expect(cnt.last_value == 1.0_d);

        expect(sim.send_value(undefined<model_id>(), 2.0).has_error());
        expect(sim.send_value(sim.get_id(cnt), 2.0).has_error());
        expect(
          sim
            .send_value(sim.get_id(cst), std::numeric_limits<real>::quiet_NaN())
            .has_error());

        // The constant is done: it sends again, at the same date.
        expect(sim.send_value(sim.get_id(cst), 4.0).has_value() >> ut::fatal);
        expect(run_steps(sim, 1) >> ut::fatal);
        expect(cnt.event_number == 2_i);
        expect(cnt.last_value == 4.0_d);
        expect(irt::time_domain::to_real(sim.current_time()) == 0.0_d);
    };

    "cross: a value that reaches the threshold going down is sent once"_test =
      [] {
          // X goes up to 6 then down: the integrator sends exactly 5 going
          // down, then the cross makes an internal transition at the same
          // date without new value.
          simulation sim;
          expect(sim.grow_models_to(3) >> ut::fatal);
          auto& cst = sim.alloc<irt::constant>();
          auto& itg = sim.alloc<qss1_integrator>();
          auto& crs = sim.alloc<qss1_cross>();
          sim.parameters[get_index(sim.get_id(cst))].set_constant(1.0);
          sim.parameters[get_index(sim.get_id(itg))].set_integrator(0.0, 0.01);
          sim.parameters[get_index(sim.get_id(crs))].set_cross(5.0, 1.0, -1.0);
          expect(sim.connect_dynamics(cst, 0, itg, 0).has_value() >> ut::fatal);
          expect(sim.connect_dynamics(itg, 0, crs, 0).has_value() >> ut::fatal);
          expect(sim.watch(sim.get_id(crs)).has_value() >> ut::fatal);

          expect(start(sim) >> ut::fatal);
          while (sim.current_time() < 6.0_t)
              expect(run_steps(sim, 1) >> ut::fatal);

          expect(sim.send_value(sim.get_id(cst), -2.0).has_value() >>
                 ut::fatal);
          while (sim.current_time() < 7.0_t)
              expect(run_steps(sim, 1) >> ut::fatal);

          // Down at 0, up at 5, down at 6.5: exactly with a fixed-point time,
          // a little later with a real after the sums of the quanta.
          const auto ev = sim.watched_events();
          expect(ev.size() == 3u >> ut::fatal) << "events" << ev.size();
          expect(ev[0].port == 1 and
                 irt::time_domain::to_real(ev[0].t) == 0.0_d);
          expect(ev[1].port == 0 and
                 irt::time_domain::to_real(ev[1].t) == 5.0_d);
          expect(ev[2].port == 1 and ev[2].t >= 6.5_t and ev[2].t < 6.53_t);
      };

    "watch: the outputs and the changes of the watched models"_test = [] {
        const auto no_break = std::exchange(irt::on_error_callback, nullptr);
        const auto restore  = irt::scope_exit(
          [&]() { irt::on_error_callback = no_break; });

        // cst -> cnt, and alone, without connection, which sends at t = 2.
        simulation sim;
        expect(sim.grow_models_to(3) >> ut::fatal);
        auto& cst   = sim.alloc<irt::constant>();
        auto& cnt   = sim.alloc<counter>();
        auto& alone = sim.alloc<irt::constant>();
        sim.parameters[get_index(sim.get_id(cst))].set_constant(1.0);
        sim.parameters[get_index(sim.get_id(alone))].set_constant(5.0, 2.0);
        expect(sim.connect_dynamics(cst, 0, cnt, 0).has_value() >> ut::fatal);

        const auto cst_id   = sim.get_id(cst);
        const auto cnt_id   = sim.get_id(cnt);
        const auto alone_id = sim.get_id(alone);

        expect(sim.watch(undefined<model_id>()).has_error());
        expect(sim.watch(cnt_id).has_value() >> ut::fatal);
        expect(sim.watch(alone_id).has_value() >> ut::fatal);
        expect(sim.watch(alone_id).has_value()); // twice: the same watch
        expect(sim.is_watched(cnt_id) and sim.is_watched(alone_id));
        expect(not sim.is_watched(cst_id));

        expect(start(sim) >> ut::fatal);
        const auto at_start = snapshot(sim);
        expect(not at_start.empty() >> ut::fatal);

        const auto check = [&](const std::span<const watched_event> ev) {
            expect(ev.size() == 2u >> ut::fatal);
            expect(ev[0].mdl == cnt_id and ev[0].port == -1);
            expect(irt::time_domain::to_real(ev[0].t) == 0.0_d and
                   ev[0].value == 1.0_d);
            expect(ev[1].mdl == alone_id and ev[1].port == 0);
            expect(irt::time_domain::to_real(ev[1].t) == 2.0_d and
                   ev[1].value == 5.0_d);
        };

        expect(run_steps(sim, 2) >> ut::fatal);
        check(sim.watched_events());

        // The rewind keeps the watch, even for the output port of alone
        // allocated after the snapshot.
        expect(load_snapshot(sim, at_start) >> ut::fatal);
        sim.clear_watched_events();
        expect(sim.is_watched(alone_id));
        expect(run_steps(sim, 2) >> ut::fatal);
        check(sim.watched_events());

        // A new message: the counter tells its new number of events.
        sim.clear_watched_events();
        expect(sim.send_value(cst_id, 1.0).has_value() >> ut::fatal);
        expect(run_steps(sim, 1) >> ut::fatal);
        expect(sim.watched_events().size() == 1u >> ut::fatal);
        expect(sim.watched_events()[0].value == 2.0_d); // event_number

        sim.clear_watched_events();
        sim.unwatch(cnt_id);
        expect(not sim.is_watched(cnt_id));
        expect(sim.send_value(cst_id, 1.0).has_value() >> ut::fatal);
        expect(run_steps(sim, 1) >> ut::fatal);
        expect(sim.watched_events().empty());

        // A freed model is unwatched: a new model at its index is not.
        sim.deallocate(alone_id);
        auto& other = sim.alloc<irt::constant>();
        expect(get_index(sim.get_id(other)) == get_index(alone_id));
        expect(not sim.is_watched(sim.get_id(other)));

        sim.unwatch_all();
        expect(not sim.is_watched(alone_id));
    };
};

ut::suite<"irt::simulation scheduler"> scheduler_suite = [] {
    using namespace ut;
    using namespace ut::literals;

    "a passive model stays out of the scheduler until a message"_test = [] {
        simulation sim;
        expect(sim.grow_models_to(2) >> ut::fatal);
        auto& cst = sim.alloc<irt::constant>();
        auto& cnt = sim.alloc<counter>();
        sim.parameters[get_index(sim.get_id(cst))].set_constant(1.0, 2.0);
        expect(sim.connect_dynamics(cst, 0, cnt, 0).has_value() >> ut::fatal);

        expect(start(sim) >> ut::fatal);
        expect(not sim.sched.is_in_tree(get_model(cnt).handle));
        expect(sim.sched.is_in_tree(get_model(cst).handle));

        expect(run_steps(sim, 1) >> ut::fatal);
        expect(irt::time_domain::to_real(sim.current_time()) == 2.0_d);
        expect(cnt.event_number == 1_i);
        expect(not sim.sched.is_in_tree(get_model(cnt).handle));
        expect(sim.sched.empty());
    };

    "a receiver in the scheduler moves to its new date"_test = [] {
        simulation sim;
        expect(sim.grow_models_to(5) >> ut::fatal);
        auto& integ = sim.alloc<irt::qss1_integrator>();
        auto& a     = sim.alloc<irt::constant>();
        auto& b     = sim.alloc<irt::constant>();
        auto& c     = sim.alloc<irt::constant>();
        auto& r     = sim.alloc<irt::constant>();
        sim.parameters[get_index(sim.get_id(integ))].set_integrator(0.0, 1.0);
        sim.parameters[get_index(sim.get_id(a))].set_constant(1.0, 0.5);
        sim.parameters[get_index(sim.get_id(b))].set_constant(4.0, 1.0);
        sim.parameters[get_index(sim.get_id(c))].set_constant(0.25, 1.05);
        sim.parameters[get_index(sim.get_id(r))].set_constant(10.0, 1.5);
        expect(sim.connect_dynamics(a, 0, integ, 0).has_value() >> ut::fatal);
        expect(sim.connect_dynamics(b, 0, integ, 0).has_value() >> ut::fatal);
        expect(sim.connect_dynamics(c, 0, integ, 0).has_value() >> ut::fatal);
        expect(sim.connect_dynamics(r, 0, integ, 1).has_value() >> ut::fatal);

        const auto& mdl       = get_model(integ);
        const auto  scheduled = [&](const double tn) {
            return sim.sched.is_in_tree(mdl.handle) and
                   mdl.tn == irt::time_domain::from_real(tn) and
                   sim.sched.tn(mdl.handle) == irt::time_domain::from_real(tn);
        };

        expect(start(sim) >> ut::fatal);
        expect(run_steps(sim, 1) >> ut::fatal); // t=0, no derivative yet
        expect(not sim.sched.is_in_tree(mdl.handle));

        expect(run_steps(sim, 1) >> ut::fatal); // t=0.5, x_dot = 1
        expect(scheduled(1.5));

        expect(run_steps(sim, 1) >> ut::fatal); // t=1, x_dot = 4: earlier
        expect(scheduled(1.125));

        expect(run_steps(sim, 1) >> ut::fatal); // t=1.05, x_dot = 0.25: later
        expect(irt::time_domain::to_real(sim.current_time()) == 1.05_d);
        expect(sim.sched.is_in_tree(mdl.handle));
        expect(mdl.tn > 2.0_t and sim.sched.tn(mdl.handle) == mdl.tn);

        expect(run_steps(sim, 1) >> ut::fatal); // t=1.5, reset: null ta
        expect(irt::time_domain::to_real(sim.current_time()) == 1.5_d);
        expect(not sim.sched.is_in_tree(mdl.handle));
        expect(sim.zero_ta_models.size() == 1u);
    };

    "a sum port receives the sum of its sources as a sum model does"_test = [] {
        // Three lines integrated twice: x' = sum of (x0 + slope * t), by a
        // qss3_sum_4 or by a sum port.

        const auto build = [&](simulation& sim, const bool native) {
            constexpr double x0[]    = { 1.0, 2.0, 3.0 };
            constexpr double slope[] = { 1.0, -2.0, 0.5 };

            expect(sim.grow_models_to(16) >> ut::fatal);
            auto& z = sim.alloc<qss3_integrator>();
            sim.parameters[get_index(sim.get_id(z))].clear().set_integrator(
              0.0, 0.001);

            auto* sum      = native ? nullptr : &sim.alloc<qss3_sum_4>();
            u32   sum_port = 0;
            if (native) {
                auto ret = sim.alloc_sum_port(get_model(z), 0, 3);
                expect(ret.has_value() >> ut::fatal);
                sum_port = *ret;
            } else {
                expect(sim.connect_dynamics(*sum, 0, z, 0).has_value() >>
                       ut::fatal);
            }

            for (int i = 0; i < 3; ++i) {
                auto& cst   = sim.alloc<irt::constant>();
                auto& integ = sim.alloc<qss3_integrator>();
                sim.parameters[get_index(sim.get_id(cst))].clear().set_constant(
                  slope[i]);
                sim.parameters[get_index(sim.get_id(integ))]
                  .clear()
                  .set_integrator(x0[i], 0.001);
                expect(sim.connect_dynamics(cst, 0, integ, 0).has_value() >>
                       ut::fatal);

                const auto ret = native
                                   ? sim.connect_sum(get_model(integ), 0,
                                                     sum_port,
                                                     static_cast<u32>(i))
                                   : sim.connect_dynamics(integ, 0, *sum, i);
                expect(ret.has_value() >> ut::fatal);
            }

            sim.limits.set_bound(0_t, 5_t);
            return sim.get_id(z);
        };

        const auto run_to_end = [](simulation& sim) {
            while (not sim.current_time_expired())
                if (not run_steps(sim, 1))
                    return false;
            return true;
        };

        const auto value_of = [](const simulation& sim, const model_id id) {
            const auto& mdl = sim.models.get(id);
            return get_dyn<qss3_integrator>(mdl)
              .observation(sim.current_time(), sim.current_time() - mdl.tl)
              .value;
        };

        simulation chain;
        const auto chain_z = build(chain, false);
        expect(start(chain) >> ut::fatal);
        expect(run_to_end(chain) >> ut::fatal);

        simulation native;
        const auto native_z = build(native, true);
        expect(native.models.size() == chain.models.size() - 1u);
        expect(start(native) >> ut::fatal);
        expect(run_to_end(native) >> ut::fatal);

        // z(t) = 6 t - t^2 / 4.
        expect(std::abs(value_of(chain, chain_z) - 23.75) < 1e-2);
        expect(std::abs(value_of(native, native_z) - value_of(chain, chain_z)) <
               1e-9);

        // A snapshot keeps the last messages of the sources: the simulation
        // goes on as if it was not stopped.
        simulation again;
        const auto again_z = build(again, true);
        expect(start(again) >> ut::fatal);
        expect(run_steps(again, 40) >> ut::fatal);
        const auto snap = snapshot(again);
        expect(not snap.empty() >> ut::fatal);
        expect(run_to_end(again) >> ut::fatal);
        const auto end = dump(again);

        expect(load_snapshot(again, snap) >> ut::fatal);
        expect(run_to_end(again) >> ut::fatal);
        expect(same(dump(again), end, "sum port after a snapshot"));
        expect(value_of(again, again_z) == value_of(native, native_z));
    };

    "a large sum port updates its sum and feeds several destinations"_test =
      [] {
          // 100 lines x0 + slope * t, above the threshold of the incremental
          // sum, integrated by two integrators: z(t) = sum (x0 t + slope
          // t^2 / 2).
          constexpr int n = 100;
          static_assert(n > sum_port::incremental_threshold);

          const auto x0    = [](const int i) { return 0.25 * (i % 7) - 0.5; };
          const auto slope = [](const int i) { return 0.1 * (i % 5) - 0.2; };

          const auto build = [&](simulation& sim, const bool native) {
              expect(sim.grow_models_to(4 * n) >> ut::fatal);
              auto& z1 = sim.alloc<qss3_integrator>();
              auto& z2 = sim.alloc<qss3_integrator>();
              for (auto* z : { &z1, &z2 })
                  sim.parameters[get_index(sim.get_id(*z))]
                    .clear()
                    .set_integrator(0.0, 0.001);

              // The chain: n / 3 qss3_sum_4, each with three sources and the
              // next one.
              vector<qss3_sum_4*> chain;
              u32                 sum_port = 0;
              if (native) {
                  auto ret = sim.alloc_sum_port(n);
                  expect(ret.has_value() >> ut::fatal);
                  sum_port = *ret;
                  expect(sim.add_sum_destination(sum_port, get_model(z1), 0)
                           .has_value() >>
                         ut::fatal);
                  expect(sim.add_sum_destination(sum_port, get_model(z2), 0)
                           .has_value() >>
                         ut::fatal);
              } else {
                  for (int i = 0; i < n; i += 3)
                      chain.emplace_back(&sim.alloc<qss3_sum_4>());
                  for (auto* z : { &z1, &z2 })
                      expect(
                        sim.connect_dynamics(*chain[0], 0, *z, 0).has_value() >>
                        ut::fatal);
                  for (std::size_t c = 1; c < chain.size(); ++c)
                      expect(
                        sim.connect_dynamics(*chain[c], 0, *chain[c - 1], 3)
                          .has_value() >>
                        ut::fatal);
              }

              for (int i = 0; i < n; ++i) {
                  auto& cst   = sim.alloc<irt::constant>();
                  auto& integ = sim.alloc<qss3_integrator>();
                  sim.parameters[get_index(sim.get_id(cst))]
                    .clear()
                    .set_constant(slope(i));
                  sim.parameters[get_index(sim.get_id(integ))]
                    .clear()
                    .set_integrator(x0(i), 0.001);
                  expect(sim.connect_dynamics(cst, 0, integ, 0).has_value() >>
                         ut::fatal);

                  const auto
                    ret = native
                            ? sim.connect_sum(get_model(integ), 0, sum_port,
                                              static_cast<u32>(i))
                            : sim.connect_dynamics(
                                integ, 0,
                                *chain[static_cast<std::size_t>(i / 3)], i % 3);
                  expect(ret.has_value() >> ut::fatal);
              }

              sim.limits.set_bound(0_t, 5_t);
              return std::array{ sim.get_id(z1), sim.get_id(z2) };
          };

          const auto run_to_end = [](simulation& sim) {
              while (not sim.current_time_expired())
                  if (not run_steps(sim, 1))
                      return false;
              return true;
          };

          const auto value_of = [](const simulation& sim, const model_id id) {
              const auto& mdl = sim.models.get(id);
              return get_dyn<qss3_integrator>(mdl)
                .observation(sim.current_time(), sim.current_time() - mdl.tl)
                .value;
          };

          double exact = 0.0;
          for (int i = 0; i < n; ++i)
              exact += x0(i) * 5.0 + slope(i) * 12.5;

          simulation chain;
          const auto chain_z = build(chain, false);
          expect(start(chain) >> ut::fatal);
          expect(run_to_end(chain) >> ut::fatal);

          simulation native;
          const auto native_z = build(native, true);
          expect(start(native) >> ut::fatal);
          expect(run_to_end(native) >> ut::fatal);

          for (int k = 0; k < 2; ++k) {
              expect(std::abs(value_of(chain, chain_z[k]) - exact) < 1e-2);
              expect(std::abs(value_of(native, native_z[k]) - exact) < 1e-2);
          }
          expect(value_of(native, native_z[0]) ==
                 value_of(native, native_z[1]));

          // The incremental sum stays the sum of the last messages.
          const auto& sp = native.sum_ports[0];
          expect(sp.is_incremental());
          message recomputed{};
          for (u32 i = sp.first; i != sp.first + sp.count; ++i) {
              const auto& in = native.sum_inputs[i];
              const auto  e  = time_domain::to_real(sp.total_t - in.t);
              recomputed[0] += in.value[0] + in.value[1] * e +
                               in.value[2] * e * e;
              recomputed[1] += in.value[1] + 2 * in.value[2] * e;
              recomputed[2] += in.value[2];
          }
          for (int k = 0; k < 3; ++k)
              expect(std::abs(sp.total[k] - recomputed[k]) < 1e-12);

          // The sum, its date and its number of updates are in the snapshot:
          // the simulation goes on as if it was not stopped.
          simulation again;
          build(again, true);
          expect(start(again) >> ut::fatal);
          expect(run_steps(again, 100) >> ut::fatal);
          const auto snap = snapshot(again);
          expect(not snap.empty() >> ut::fatal);
          expect(run_to_end(again) >> ut::fatal);
          const auto end = dump(again);

          expect(load_snapshot(again, snap) >> ut::fatal);
          expect(run_to_end(again) >> ut::fatal);
          expect(same(dump(again), end, "large sum port after a snapshot"));
      };

    "a sum port follows the edition of its sources and destinations"_test = [] {
        simulation sim;
        expect(sim.grow_models_to(16) >> ut::fatal);

        auto& k1 = sim.alloc<counter>();
        auto& k2 = sim.alloc<counter>();

        // Sources 1, 2 and 4 at t = 0, 8 at t = 1.
        const auto constant = [&](const double value, const double offset) {
            auto& c = sim.alloc<irt::constant>();
            sim.parameters[get_index(sim.get_id(c))].clear().set_constant(
              value, offset);
            return sim.get_id(c);
        };
        const model_id c[] = { constant(1, 0), constant(2, 0), constant(4, 0),
                               constant(8, 1) };

        auto sum = sim.alloc_sum_port(4);
        expect(sum.has_value() >> ut::fatal);
        expect(sim.add_sum_destination(*sum, get_model(k1), 0).has_value() >>
               ut::fatal);
        expect(sim.add_sum_destination(*sum, get_model(k2), 0).has_value() >>
               ut::fatal);
        for (u32 i = 0; i < 4; ++i)
            expect(
              sim.connect_sum(sim.models.get(c[i]), 0, *sum, i).has_value() >>
              ut::fatal);

        const auto destinations = [&](const model_id src) {
            int n = 0;
            sim.for_each(get_dyn<irt::constant>(sim.models.get(src)).y[0],
                         [&](auto&, auto) { ++n; });
            return n;
        };
        expect(eq(destinations(c[0]), 2));

        // The sum port outlives its first destination.
        const auto k2_id = sim.get_id(k2);
        sim.deallocate(sim.get_id(k1));
        expect(eq(destinations(c[0]), 1));

        sim.limits.set_bound(0_t, 3_t);
        expect(start(sim) >> ut::fatal);
        const auto run_to = [&](const double date) {
            while (sim.next_time() <= time_domain::from_real(date))
                if (not run_steps(sim, 1))
                    return false;
            return true;
        };
        const auto& k2_dyn = get_dyn<counter>(sim.models.get(k2_id));

        expect(run_to(0.5) >> ut::fatal);
        expect(eq(k2_dyn.last_value, 7.0));

        // A source disconnected from its destination leaves the sum.
        sim.disconnect(sim.models.get(c[2]), 0, sim.models.get(k2_id), 0);
        expect(eq(destinations(c[2]), 0));
        expect(run_to(1.5) >> ut::fatal);
        expect(eq(k2_dyn.last_value, 1.0 + 2.0 + 8.0));

        // A new source counts from its first message.
        auto& added = sim.alloc<irt::constant>();
        sim.parameters[get_index(sim.get_id(added))].clear().set_constant(16,
                                                                          0.5);
        expect(sim.make_initialize(get_model(added), sim.current_time())
                 .has_value() >>
               ut::fatal);
        expect(sim.add_sum_source(get_model(added), 0, *sum).has_value() >>
               ut::fatal);
        expect(eq(sim.sum_ports[*sum].count, 5u));
        expect(run_to(2.5) >> ut::fatal);
        expect(eq(k2_dyn.last_value, 1.0 + 2.0 + 8.0 + 16.0));

        // A freed source leaves the sum.
        sim.deallocate(c[3]);
        expect(sim.sum_inputs[sim.sum_ports[*sum].first + 3u].value ==
               message{});
    };

    "an incremental sum port takes a new source"_test = [] {
        simulation    sim;
        constexpr u32 n = sum_port::incremental_threshold;
        expect(sim.grow_models_to(n + 8) >> ut::fatal);

        auto& k   = sim.alloc<counter>();
        auto  sum = sim.alloc_sum_port(n);
        expect(sum.has_value() >> ut::fatal);
        expect(sim.add_sum_destination(*sum, get_model(k), 0).has_value() >>
               ut::fatal);
        for (u32 i = 0; i < n; ++i) {
            auto& c = sim.alloc<irt::constant>();
            sim.parameters[get_index(sim.get_id(c))].clear().set_constant(1);
            expect(sim.connect_sum(get_model(c), 0, *sum, i).has_value() >>
                   ut::fatal);
        }

        sim.limits.set_bound(0_t, 3_t);
        expect(start(sim) >> ut::fatal);
        expect(run_steps(sim, 1) >> ut::fatal);
        expect(not sim.sum_ports[*sum].is_incremental());
        expect(eq(get_dyn<counter>(get_model(k)).last_value, double(n)));

        // The sum becomes incremental with the new source: its total starts
        // from the sources.
        auto& c = sim.alloc<irt::constant>();
        sim.parameters[get_index(sim.get_id(c))].clear().set_constant(1, 1);
        expect(
          sim.make_initialize(get_model(c), sim.current_time()).has_value() >>
          ut::fatal);
        expect(sim.add_sum_source(get_model(c), 0, *sum).has_value() >>
               ut::fatal);
        expect(sim.sum_ports[*sum].is_incremental());
        expect(eq(sim.sum_ports[*sum].total[0], double(n)));

        while (sim.next_time() <= 2_t)
            expect(run_steps(sim, 1) >> ut::fatal);
        expect(eq(get_dyn<counter>(get_model(k)).last_value, double(n + 1)));

        // Only the last allocated sum port takes new sources.
        auto other = sim.alloc_sum_port(1);
        expect(other.has_value() >> ut::fatal);
        expect(not sim.add_sum_source(get_model(c), 0, *sum).has_value());
    };

    "a null time advance runs at the same date without the scheduler"_test =
      [] {
          simulation sim;
          expect(sim.grow_models_to(2) >> ut::fatal);
          auto& cst = sim.alloc<irt::constant>();
          auto& cnt = sim.alloc<counter>();
          sim.parameters[get_index(sim.get_id(cst))].set_constant(1.0);
          expect(
            sim.connect_dynamics(cst, 0, cnt, 0).has_value() >> ut::fatal);
          expect(sim.zero_ta_models.empty());

          expect(start(sim) >> ut::fatal);
          expect(not sim.sched.is_in_tree(get_model(cst).handle));
          expect(sim.zero_ta_models.size() == 1u);
          expect(irt::time_domain::to_real(sim.next_time()) == 0.0_d);

          expect(run_steps(sim, 1) >> ut::fatal);
          expect(irt::time_domain::to_real(sim.current_time()) == 0.0_d);
          expect(cnt.event_number == 1_i);
          expect(sim.zero_ta_models.empty());
          expect(sim.sched.empty());
      };
};

int main() {}
