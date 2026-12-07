// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <boost/ut.hpp>

#include <irritator/simulation-player.hpp>

#include "world.hpp"

#include <atomic>
#include <random>
#include <thread>

namespace ut = boost::ut;

using namespace wtest;

namespace {

/// The task manager of the tests: one simulation (one pair of lists) and 3
/// unordered workers. A bare `unordered_task_list` is not attached to workers,
/// `submit()` has nobody to wake up.
task_manager& test_tm() noexcept
{
    static task_manager tm(task_manager_options{ 1, 3 });
    static const bool   started = (tm.start(), true);
    (void)started;

    return tm;
}

/// A plain loop of steps, with the observers policy of the player.
bool plain_steps(simulation& sim, const int n) noexcept
{
    for (int i = 0; i != n; ++i) {
        if (not sim.run().has_value())
            return false;

        tick_resamplers_after_run(sim);
    }

    return true;
}

/// The end of a plain run, as the player does it: finalize, the last tick and
/// the end of the series.
bool plain_finish(simulation& sim) noexcept
{
    if (not sim.current_time_expired())
        return true;

    if (not sim.finalize().has_value())
        return false;

    tick_resamplers_after_run(sim);
    sim.tick_resamplers(irt::time_domain::infinity);
    return true;
}

/// What a plain run gives at each step: the reference.
std::vector<bytes> reference(const int steps)
{
    simulation          sim;
    world      w;
    build_world(sim, w);

    std::vector<bytes> ret;
    if (not start(sim))
        return ret;

    ret.push_back(dump(sim));
    for (int i = 0; i != steps; ++i) {
        if (not plain_steps(sim, 1))
            break;
        ret.push_back(dump(sim));
    }

    return ret;
}

/// The state after @c n steps of a plain run, finalized as the player does
/// if the run reaches the end.
bytes reference_at(const std::size_t n)
{
    simulation          sim;
    world      w;
    build_world(sim, w);

    if (not start(sim) or not plain_steps(sim, static_cast<int>(n)) or
        not plain_finish(sim))
        return {};

    return dump(sim);
}

/// Keeps the curves like a user interface: a rewind cuts them, the replay
/// gives the points again.
struct curves_sink final : observation_sink {
    std::vector<std::vector<resampled_sample>> curves; // by observer index

    std::vector<resampled_sample>& curve(const observer_id id)
    {
        const auto idx = static_cast<std::size_t>(get_index(id));
        if (curves.size() <= idx)
            curves.resize(idx + 1u);

        return curves[idx];
    }

    status consume(const observation_batch& b) noexcept override
    {
        auto& c = curve(b.id);
        c.resize(std::min<std::size_t>(c.size(), b.sampler.output_index()));
        c.insert(c.end(), b.points.begin(), b.points.end());
        return success();
    }

    void rewind(const simulation& sim) noexcept override
    {
        for (const auto& obs : sim.observers) {
            const auto id = sim.observers.get_id(obs);
            auto&      c  = curve(id);
            c.resize(std::min<std::size_t>(
              c.size(), sim.observers.get<resampler>(id).point_count()));
        }
    }

    std::size_t points() const noexcept
    {
        std::size_t n = 0;
        for (const auto& c : curves)
            n += c.size();
        return n;
    }

    /// The outputs of a simulation without player.
    bool drain(simulation& sim)
    {
        return sim
          .drain_observations(
            [this](const observation_batch& b) noexcept { return consume(b); })
          .has_value();
    }
};

bool same_curves(const curves_sink& a, const curves_sink& b) noexcept
{
    const auto n = std::max(a.curves.size(), b.curves.size());

    for (std::size_t i = 0; i != n; ++i) {
        const auto  empty = std::vector<resampled_sample>{};
        const auto& ca    = i < a.curves.size() ? a.curves[i] : empty;
        const auto& cb    = i < b.curves.size() ? b.curves[i] : empty;

        if (ca.size() != cb.size())
            return false;

        for (std::size_t j = 0; j != ca.size(); ++j)
            if (ca[j].t != cb[j].t or ca[j].value != cb[j].value)
                return false;
    }

    return true;
}

} // namespace

namespace ut = boost::ut;

using namespace wtest;
using namespace std::chrono_literals;

int main()
{
    using namespace ut;
    using namespace ut::literals;
    using clock = realtime_pacer::clock;

    static const auto ref = reference(300);

    // The views of the GUI hold the structure lock during a frame: a rewind
    // waits for the end of the frame, the readers never wait.
    "player: a rewind waits for the readers of the structure"_test = [] {
        simulation sim;
        world      w;
        build_world(sim, w);
        simulation_player player(sim, { 8, 16 });

        expect(player.start().has_value());
        for (int i = 0; i != 20; ++i)
            expect(player.step_forward().has_value());

        auto lock = player.try_lock_structure();
        expect(ut::fatal(lock.owns_lock()));
        expect(player.try_lock_structure().owns_lock());

        const auto        models = sim.models.size();
        std::atomic<bool> done{ false };
        std::thread       rewind([&] {
            (void)player.step_back();
            done.store(true);
        });

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        expect(not done.load());
        expect(eq(sim.models.size(), models));

        lock.unlock();
        rewind.join();

        expect(done.load());
        expect(player.step() == 19_u);
    };

    // A task of the GUI reads the simulation with the blocking lock; the
    // rebuild of the simulation by its owner waits for it, and the readers
    // wait for the rebuild.
    "player: the rebuild and the readers of the structure"_test = [] {
        simulation sim;
        world      w;
        build_world(sim, w);
        simulation_player player(sim, { 8, 16 });
        expect(player.start().has_value());

        auto reader = player.lock_structure();
        expect(ut::fatal(reader.owns_lock()));
        expect(player.try_lock_structure().owns_lock()); // shared

        std::atomic<bool> rebuilt{ false };
        std::thread       rebuild([&] {
            auto lock = player.lock_structure_for_rebuild();
            rebuilt.store(true);
        });

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        expect(not rebuilt.load());

        reader.unlock();
        rebuild.join();
        expect(rebuilt.load());

        auto rebuilding = player.lock_structure_for_rebuild();
        expect(not player.try_lock_structure().owns_lock());

        std::atomic<bool> read{ false };
        std::thread       other([&] {
            auto lock = player.lock_structure();
            read.store(true);
        });

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        expect(not read.load());

        rebuilding.unlock();
        other.join();
        expect(read.load());
    };

    "player: step forward, then step back one by one"_test = [] {
        auto& tm = test_tm();
        simulation          sim;
        world      w;
        build_world(sim, w);
        simulation_player player(sim, tm, 0, { 8, 16 });

        expect(player.start().has_value());
        expect(same(dump(sim), ref[0], "step 0"));

        for (int i = 1; i <= 100; ++i) {
            expect(player.step_forward().has_value());
            expect(player.step() == static_cast<u64>(i));
            if (not same(dump(sim), ref[i], "forward"))
                break;
        }

        for (int i = 99; i >= 0; --i) {
            expect(player.step_back().has_value());
            expect(player.step() == static_cast<u64>(i));
            if (not same(dump(sim), ref[i], "backward"))
                break;
        }

        expect(not player.can_step_back());
        expect(player.step_back().has_value()) << "nothing at the step 0";
        expect(player.step() == 0_u);
        expect(player.furthest_step() == 100_u);

        // and forward again, in the known part of the history

        expect(player.go_to(100).has_value());
        expect(same(dump(sim), ref[100], "forward again"));
    };

    "player: random access, with sparse keyframes"_test = [] {
        auto& tm = test_tm();
        simulation          sim;
        world      w;
        build_world(sim, w);

        // 300 steps, a keyframe every 4 steps, at most 8: the history is
        // thinned several times.
        simulation_player player(sim, tm, 0, { 4, 8 });
        expect(player.start().has_value());
        expect(player.go_to(300).has_value());
        expect(same(dump(sim), ref[300], "300"));
        expect(player.keyframe_number() <= 8_u);

        std::mt19937 rng(11);
        for (int k = 0; k != 60; ++k) {
            const auto n = rng() % 301;
            expect(player.go_to(n).has_value());
            if (not same(dump(sim), ref[n], "random"))
                break;
        }
    };

    "player: step back after a jump, window and keyframes"_test = [] {
        auto& tm = test_tm();
        simulation          sim;
        world      w;
        build_world(sim, w);
        simulation_player player(sim, tm, 0, { 16, 64 });
        expect(player.start().has_value());

        expect(player.go_to(150).has_value());
        for (int i = 0; i != 40; ++i)
            expect(player.step_back().has_value());
        expect(same(dump(sim), ref[110], "110"));

        // forward in the window, then back again
        for (int i = 0; i != 5; ++i)
            expect(player.step_forward().has_value());
        expect(same(dump(sim), ref[115], "115"));
        for (int i = 0; i != 10; ++i)
            expect(player.step_back().has_value());
        expect(same(dump(sim), ref[105], "105"));
    };

    "player: the end of the simulation"_test = [] {
        auto& tm = test_tm();
        simulation          sim;
        world      w;
        build_world(sim, w);
        // The time of this world reaches 1.0 after about 100 steps: the
        // simulation ends before the 300 steps of the reference.
        sim.limits.set_bound(0_t, 0.5_t);
        simulation_player player(sim, tm, 0, { 8, 16 });
        expect(player.start().has_value());
        expect(not player.finished());

        for (int i = 0; i != 1000 and not player.finished(); ++i)
            expect(player.step_forward().has_value());

        expect(player.finished());

        const auto last = player.step();
        expect(last > 0_u and last < 300_u);

        // nothing more
        expect(player.step_forward().has_value());
        expect(player.step() == last);

        // and back from the end
        expect(player.step_back().has_value());
        expect(not player.finished());
        expect(player.step() == last - 1);
        expect(player.step_forward().has_value());
        expect(player.finished());
        expect(player.step() == last);
    };

    "flush: the curves follow the steps"_test = [] {
        auto& tm = test_tm();

        simulation sim;
        world      w;
        build_world(sim, w);
        simulation_player player(sim, tm, 0, { 8, 16 });
        curves_sink       curves;
        player.set_observation_sink(&curves);
        expect(player.start().has_value());

        // Lazy steps: the curves wait for a nearly full raw buffer.
        for (int i = 0; i != 30; ++i)
            expect(player.step_forward().has_value());

        const auto before = curves.points();
        expect(player.flush_observers().has_value());
        const auto after = curves.points();
        expect(after > before) << "the flush gives the points";

        // a second flush has nothing more to give
        expect(player.flush_observers().has_value());
        expect(curves.points() == after);

        // Same state and curves as a plain run that resamples everything.
        simulation  plain;
        world       pw;
        curves_sink plain_curves;
        build_world(plain, pw);
        expect(start(plain));
        expect(plain_steps(plain, 30));
        plain.tick_resamplers();
        expect(plain_curves.drain(plain));
        expect(same(dump(sim), dump(plain), "30 steps and a flush"));
        expect(same_curves(curves, plain_curves));

        // A rewind and a replay, then a flush: the curves are cut, then
        // rebuilt as the curves of the step 12.
        expect(player.step_forward().has_value());
        expect(player.flush_observers().has_value());
        expect(player.go_to(12).has_value());
        expect(player.flush_observers().has_value());

        simulation  plain12;
        world       pw12;
        curves_sink plain12_curves;
        build_world(plain12, pw12);
        expect(start(plain12));
        expect(plain_steps(plain12, 12));
        plain12.tick_resamplers();
        expect(plain12_curves.drain(plain12));
        expect(same(dump(sim), dump(plain12), "rewind, replay, flush"));
        expect(same_curves(curves, plain12_curves));

        // The flush of every step changes nothing to the end of the run.
        simulation a;
        world      wa;
        build_world(a, wa);
        a.limits.set_bound(0_t, 0.5_t);
        simulation_player pa(a, tm, 0, { 8, 16 });
        curves_sink       ca;
        pa.set_observation_sink(&ca);
        expect(pa.start().has_value());
        while (not pa.finished()) {
            expect(pa.step_forward().has_value());
            expect(pa.flush_observers().has_value());
        }

        simulation b;
        world      wb;
        build_world(b, wb);
        b.limits.set_bound(0_t, 0.5_t);
        simulation_player pb(b, tm, 0, { 8, 16 });
        curves_sink       cb;
        pb.set_observation_sink(&cb);
        expect(pb.start().has_value());
        expect(pb.advance(std::chrono::seconds(60)).has_value());

        expect(pa.step() == pb.step());
        expect(ca.points() > 0u);
        expect(same_curves(ca, cb));
        expect(same(dump(a), dump(b), "flush at every step, same end"));
    };

    "player: the threshold of the parallel tick"_test = [] {
        simulation sim;

        simulation_player alone(sim);
        expect(eq(alone.parallel_tick_threshold(), 0u));

        simulation_player shared(sim, test_tm(), 0, { 8, 16, 100 });
        expect(eq(shared.parallel_tick_threshold(), 200u));

        shared.set_task_list(test_tm(), test_tm().list_size());
        expect(eq(shared.parallel_tick_threshold(), 0u)) << "out of range";
    };

    "flush: nothing before start"_test = [] {
        simulation sim;
        world      w;
        build_world(sim, w);
        simulation_player player(sim);
        expect(player.flush_observers().has_value()); // no effect
        expect(not player.started());
    };

    "finalize: the end of the simulation is finalized once"_test = [] {
        auto& tm = test_tm();
        simulation sim;
        world      w;
        build_world(sim, w);
        sim.limits.set_bound(0_t, 0.5_t);
        simulation_player player(sim, tm, 0, { 8, 16 });
        expect(player.start().has_value());
        expect(not player.finalized());

        for (int i = 0; i != 1000 and not player.finished(); ++i) {
            expect(not player.finalized());
            expect(player.step_forward().has_value());
        }

        expect(player.finished());
        expect(player.finalized());

        const auto last = player.step();
        const auto got  = dump(sim);

        simulation plain;
        world      pw;
        build_world(plain, pw);
        plain.limits.set_bound(0_t, 0.5_t);
        expect(start(plain));
        expect(plain_steps(plain, static_cast<int>(last)));
        expect(plain.current_time_expired());
        expect(plain_finish(plain));
        expect(same(got, dump(plain), "finalized plain run"));

        // nothing more, and finalize is not called twice
        expect(player.step_forward().has_value());
        expect(player.finalized());
        expect(same(got, dump(sim), "no second finalize"));

        // back from the end: a state before finalize, finalized again at the
        // end, with the same bytes
        expect(player.step_back().has_value());
        expect(not player.finished());
        expect(not player.finalized());
        expect(player.step_forward().has_value());
        expect(player.finalized());
        expect(same(got, dump(sim), "back and forward"));

        // jumps by keyframes and replays
        expect(player.go_to(3).has_value());
        expect(not player.finalized());
        expect(player.go_to(last).has_value());
        expect(player.finalized());
        expect(same(got, dump(sim), "jump to the end"));

        expect(player.go_to(0).has_value());
        expect(not player.finalized());
        expect(player.go_to(last + 10).has_value());
        expect(player.step() == last);
        expect(player.finalized());
        expect(same(got, dump(sim), "jump from the beginning"));

        // restart
        expect(player.start().has_value());
        expect(not player.finalized());
        expect(player.step() == 0_u);
    };

    "finalize: no history, the complete run"_test = [] {
        auto& tm = test_tm();
        simulation sim;
        world      w;
        build_world(sim, w);
        sim.limits.set_bound(0_t, 0.5_t);

        simulation_player player(sim, tm, 0, { 8, 16 });
        expect(player.keep_history(false).has_value());
        expect(player.start().has_value());

        expect(player.advance(std::chrono::seconds(60)).has_value());
        expect(player.finished());
        expect(player.finalized());
        expect(player.keyframe_number() == 1_u);

        // the same bytes as with the history
        simulation sim2;
        world      w2;
        build_world(sim2, w2);
        sim2.limits.set_bound(0_t, 0.5_t);
        simulation_player p2(sim2, tm, 0, { 8, 16 });
        expect(p2.start().has_value());
        expect(p2.advance(std::chrono::seconds(60)).has_value());
        expect(p2.finalized());
        expect(player.step() == p2.step());
        expect(same(dump(sim), dump(sim2), "with and without history"));
    };

    // After a complete run (no history) the simulation is built again, as the
    // GUI does: reset() forgets the player state, start() must not restore a
    // keyframe of the previous simulation.
    "finalize: reset and start a simulation built again"_test = [] {
        auto& tm = test_tm();
        simulation sim;
        world      w;
        build_world(sim, w);
        sim.limits.set_bound(0_t, 0.5_t);

        simulation_player player(sim, tm, 0, { 8, 16 });
        expect(player.keep_history(false).has_value());
        expect(player.start().has_value());
        expect(player.advance(std::chrono::seconds(60)).has_value());
        expect(player.finalized());

        const auto t = sim.current_time();

        player.reset();
        expect(not player.started());
        expect(not player.finalized());
        expect(player.step() == 0_u);
        expect(player.keyframe_number() == 0_u);

        sim.clear();
        build_world(sim, w);
        sim.limits.set_bound(0_t, 0.5_t);

        expect(player.start().has_value());
        expect(player.step() == 0_u);
        expect(player.advance(std::chrono::seconds(60)).has_value());
        expect(player.finalized());
        // The new random source has another identifier, so another stream:
        // the run goes to the same end, not by the same steps.
        expect(player.step() > 0_u);
        expect(sim.current_time() == t);
    };

    "finalize: forget_history on a finalized simulation"_test = [] {
        auto& tm = test_tm();
        simulation sim;
        world      w;
        build_world(sim, w);
        sim.limits.set_bound(0_t, 0.5_t);

        simulation_player player(sim, tm, 0, { 8, 16 });
        expect(player.start().has_value());
        expect(player.advance(std::chrono::seconds(60)).has_value());
        expect(player.finalized());

        const auto last = player.step();
        const auto got  = dump(sim);

        expect(player.forget_history().has_value());
        expect(player.finalized());
        expect(player.earliest_step() == last);
        expect(same(got, dump(sim), "forget_history keeps the state"));

        expect(player.go_to(0).has_value()); // nothing backward
        expect(player.step() == last);
        expect(player.finalized());
        expect(same(got, dump(sim), "still finalized"));

    };

    "finalize: start again after the end"_test = [] {
        auto& tm = test_tm();

        for (const bool history : { true, false }) {
            simulation sim;
            world      w;
            build_world(sim, w);
            sim.limits.set_bound(0_t, 0.5_t);

            simulation_player player(sim, tm, 0, { 8, 16 });
            expect(player.keep_history(history).has_value());
            expect(player.start().has_value());
            expect(player.advance(std::chrono::seconds(60)).has_value());
            expect(player.finalized());

            const auto last = player.step();
            const auto got  = dump(sim);

            // finalize empties the sources of the models: start() must still
            // be able to initialize the simulation
            expect(player.start().has_value());
            expect(not player.finalized());
            expect(not player.finished());
            expect(player.step() == 0_u);

            expect(player.advance(std::chrono::seconds(60)).has_value());
            expect(player.finalized());
            expect(player.step() == last);
            expect(same(got, dump(sim), "second run"));
        }
    };

    "finalize: no more event, the date is infinite"_test = [] {
        auto& tm = test_tm();
        simulation sim; // no model: nothing to run
        sim.limits.set_bound(0_t, 10.0_t);

        simulation_player player(sim, tm, 0, { 8, 16 });
        expect(player.start().has_value());
        expect(not player.finished());

        expect(player.step_forward().has_value());
        expect(player.finished());
        expect(player.finalized());
        expect(player.step_forward().has_value());

        expect(player.step_back().has_value());
        expect(not player.finalized());
        expect(player.step_forward().has_value());
        expect(player.finalized());
    };

    "player: advance and retreat with a time budget"_test = [] {
        auto& tm = test_tm();
        simulation          sim;
        world      w;
        build_world(sim, w);
        simulation_player player(sim, tm, 0, { 8, 16 });
        expect(player.start().has_value());

        expect(player.advance(std::chrono::milliseconds(5)).has_value());
        const auto n = player.step();
        expect(n > 0_u) << "at least one step per call";
        expect(same(dump(sim), reference_at(n), "advance"));

        expect(player.retreat(std::chrono::milliseconds(5)).has_value());
        expect(player.step() < n);
        expect(same(dump(sim), reference_at(player.step()), "retreat"));
    };

    "player: max_steps limits the speed of a playback"_test = [] {
        auto& tm = test_tm();
        simulation          sim;
        world      w;
        build_world(sim, w);
        simulation_player player(sim, tm, 0, { 8, 16 });
        expect(player.start().has_value());

        for (int i = 0; i != 5; ++i) {
            const auto before = player.step();
            expect(player.advance(std::chrono::seconds(1), 3).has_value());
            expect(player.step() == before + 3);
        }
        expect(same(dump(sim), reference_at(player.step()), "advance 3"));

        for (int i = 0; i != 4; ++i) {
            const auto before = player.step();
            expect(player.retreat(std::chrono::seconds(1), 2).has_value());
            expect(player.step() == before - 2);
        }
        expect(same(dump(sim), reference_at(player.step()), "retreat 2"));

        expect(player.retreat(std::chrono::seconds(1), 100).has_value());
        expect(player.step() == 0_u);
    };

    "player: forget the future after an edition"_test = [] {
        auto& tm = test_tm();
        simulation          sim;
        world      w;
        build_world(sim, w);
        simulation_player player(sim, tm, 0, { 8, 16 });
        expect(player.start().has_value());
        expect(player.go_to(60).has_value());
        expect(player.go_to(20).has_value());
        expect(player.furthest_step() == 60_u);

        expect(player.forget_future().has_value());
        expect(player.furthest_step() == 20_u);
        expect(same(dump(sim), ref[20], "state is kept"));

        // the simulation runs on, from the step 20
        expect(player.go_to(30).has_value());
        expect(same(dump(sim), ref[30], "30"));
        expect(player.go_to(20).has_value());
        expect(same(dump(sim), ref[20], "20"));
    };

    "player: the memory is bounded"_test = [] {
        auto& tm = test_tm();
        simulation          sim;
        world      w;
        build_world(sim, w);
        simulation_player player(sim, tm, 0, { 2, 10 });
        expect(player.start().has_value());
        expect(player.go_to(300).has_value());

        expect(player.keyframe_number() <= 10_u);
        expect(player.memory_usage() < 200u * 1024u);
    };

    "no history: no keyframe and no way back"_test = [] {
        auto& tm = test_tm();
        simulation sim;
        world      w;
        build_world(sim, w);
        simulation_player player(sim, tm, 0, { 8, 16 });
        expect(player.start().has_value());
        expect(player.keeps_history());

        // At the step 0 there is nothing to forget: no new snapshot.
        expect(player.keep_history(false).has_value());
        expect(not player.keeps_history());
        expect(player.keyframe_number() == 1_u);

        const auto bytes0 = player.memory_usage();

        for (int i = 1; i <= 300; ++i) {
            expect(player.step_forward().has_value());
            expect(player.keyframe_number() == 1_u);
            expect(player.earliest_step() == player.step());
            expect(not player.can_step_back());
        }

        expect(same(dump(sim), ref[300], "300 steps without history"));
        expect(player.memory_usage() == bytes0);

        // no way back: nothing happens, the state is not touched
        expect(player.step_back().has_value());
        expect(player.step() == 300_u);
        expect(player.go_to(10).has_value());
        expect(player.step() == 300_u);
        expect(player.retreat(10ms).has_value());
        expect(player.step() == 300_u);
        expect(same(dump(sim), ref[300], "still the step 300"));

        // start() goes to the step 0 again, the player still has no history
        expect(player.start().has_value());
        expect(player.step() == 0_u);
        expect(player.keyframe_number() == 1_u);
        expect(player.go_to(20).has_value());
        expect(player.step() == 20_u);
        expect(player.keyframe_number() == 1_u);
        expect(not player.can_step_back());
    };

    "no history: the complete run gives the state of the plain run"_test = [] {
        auto& tm = test_tm();

        // Many observers and small chunks: the parallel tick is used.
        auto build = [](simulation& sim) {
            world w;
            build_world(sim, w);
            sim.limits.set_bound(0_t, 0.5_t);

            for (int i = 0; i != 120; ++i) {
                auto& c = sim.alloc<counter>();
                c.type  = counter::observation_type::event_number;

                const auto id = sim.get_id(c);
                sim.parameters[get_index(id)].copy_from(
                  *sim.models.try_to_get(id));
                expect(
                  sim.observe(*sim.models.try_to_get(id), 0.05_t).has_value());
            }
        };

        simulation ref_sim;
        build(ref_sim);
        expect(start(ref_sim));
        u64 n = 0;
        while (not ref_sim.current_time_expired() and n < 10000) {
            expect(plain_steps(ref_sim, 1));
            ++n;
        }
        expect(n > 10_u);
        expect(plain_finish(ref_sim));
        const auto expected = dump(ref_sim);

        simulation_player_options opt{ 8, 16 };
        opt.observers_per_chunk = 8;

        simulation sim;
        build(sim);
        simulation_player player(sim, tm, 0, opt);
        expect(player.start().has_value());

        // as the GUI does: the same calls in every slice, a short budget
        u64 slices = 0;
        while (not player.finished() and slices < 100000) {
            expect(player.keep_history(false).has_value());
            expect(player.advance(50us, 7).has_value());
            ++slices;
        }

        expect(player.finished());
        expect(player.step() == n);
        expect(player.keyframe_number() == 1_u);
        expect(not player.can_step_back());
        expect(same(dump(sim), expected, "complete run"));
    };

    "no history: the history restarts where it is enabled again"_test = [] {
        auto& tm = test_tm();
        simulation sim;
        world      w;
        build_world(sim, w);
        simulation_player player(sim, tm, 0, { 8, 64 });
        expect(player.start().has_value());

        // From a session with a history: it is dropped, one snapshot is kept.
        expect(player.go_to(120).has_value());
        expect(player.keyframe_number() > 5_u);
        const auto before = player.memory_usage();

        expect(player.keep_history(false).has_value());
        expect(player.keyframe_number() == 1_u);
        expect(player.earliest_step() == 120_u);
        expect(player.step() == 120_u);
        expect(player.memory_usage() < before);
        expect(same(dump(sim), ref[120], "120"));

        expect(player.go_to(170).has_value());
        expect(player.keyframe_number() == 1_u);
        expect(same(dump(sim), ref[170], "170 without history"));

        // The step 170 is the new beginning of the history.
        expect(player.keep_history(true).has_value());
        expect(player.keeps_history());
        expect(player.earliest_step() == 170_u);
        expect(player.keyframe_number() == 1_u);

        expect(player.go_to(210).has_value());
        expect(player.keyframe_number() > 3_u);
        expect(same(dump(sim), ref[210], "210"));

        for (int i = 0; i != 25; ++i)
            expect(player.step_back().has_value());
        expect(player.step() == 185_u);
        expect(same(dump(sim), ref[185], "185"));

        // before the floor: the floor
        expect(player.go_to(50).has_value());
        expect(player.step() == 170_u);
        expect(same(dump(sim), ref[170], "the floor"));
        expect(not player.can_step_back());

        expect(player.go_to(300).has_value());
        expect(same(dump(sim), ref[300], "300"));
    };

    "no history: the limits for a progress bar"_test = [] {
        auto& tm = test_tm();
        simulation sim;
        world      w;
        build_world(sim, w);
        sim.limits.set_bound(1.0_t, 3.0_t);
        simulation_player player(sim, tm, 0);

        expect(irt::time_domain::to_real(player.begin_time()) == 1.0_d);
        expect(irt::time_domain::to_real(player.end_time()) == 3.0_d);
        expect(not player.is_live());
    };

    // realtime_pacer

    "pacer: target follows the wall clock"_test = [] {
        const auto t0 = clock::now();

        realtime_pacer p(1s);
        p.rebase(10.0_t, t0);

        expect(p.target(t0) == 10.0_t);
        expect(std::abs(irt::time_domain::to_real(p.target(t0 + 500ms) -
                                                  10.5_t)) < 1e-12);
        expect(std::abs(irt::time_domain::to_real(p.target(t0 + 3s) - 13.0_t)) <
               1e-12);

        realtime_pacer fast(10ms);
        fast.rebase(0.0_t, t0);
        expect(std::abs(irt::time_domain::to_real(fast.target(t0 + 1s) -
                                                  100.0_t)) < 1e-9);

        // wall_of is the inverse of target
        expect(p.wall_of(12.0_t) == t0 + 2s);
        expect(p.wall_of(10.0_t) == t0);
    };

    "pacer: a new speed does not make the target jump"_test = [] {
        const auto t0 = clock::now();

        realtime_pacer p(1s);
        p.rebase(0.0_t, t0);

        const auto now = t0 + 2s; // target = 2.0
        p.set_unit_duration(100ms, now);
        expect(std::abs(irt::time_domain::to_real(p.target(now) - 2.0_t)) <
               1e-12);
        expect(std::abs(irt::time_domain::to_real(p.target(now + 1s) -
                                                  12.0_t)) < 1e-9);
        expect(p.unit_duration() == 100ms);
    };

    "pacer: lateness and resynchronization"_test = [] {
        const auto t0 = clock::now();

        realtime_pacer p(1s);
        p.rebase(0.0_t, t0);

        const auto now = t0 + 5s; // target = 5.0

        expect(p.lateness(7.0_t, now) == 0ns) << "not due: not late";
        expect(p.lateness(5.0_t, now) == 0ns) << "due now: not late";
        expect(p.lateness(3.0_t, now) == 2s);

        expect(not p.resync_if_late(3.0_t, 2s, now)) << "just on the limit";
        expect(std::abs(irt::time_domain::to_real(p.target(now) - 5.0_t)) <
               1e-12)
          << "unchanged";

        expect(p.resync_if_late(3.0_t, 1s, now));
        expect(p.lateness(3.0_t, now) == 0ns);
        expect(std::abs(irt::time_domain::to_real(p.target(now) - 3.0_t)) <
               1e-12)
          << "on time again";
        expect(std::abs(irt::time_domain::to_real(p.target(now + 1s) - 4.0_t)) <
               1e-12);
    };

    "player: advance_until runs the due events, only"_test = [] {
        auto& tm = test_tm();
        simulation          sim;
        world      w;
        build_world(sim, w);
        simulation_player player(sim, tm, 0, { 8, 16 });
        expect(player.start().has_value());

        expect(player.next_time() >= player.current_time());

        // The target does not reach the first event: nothing happens.
        const auto first = player.next_time();
        expect(player.advance_until(first - 1e-6_t, 1s).has_value());
        expect(player.step() == 0_u);

        double target = irt::time_domain::to_real(first);
        for (int i = 0; i != 20 and not player.finished(); ++i) {
            target += 0.03;
            expect(player.advance_until(irt::time_domain::from_real(target), 1s)
                     .has_value());

            // all the due events are done, and no more than the due ones.
            expect(player.current_time() <= irt::time_domain::from_real(target))
              << "never ahead";
            expect(player.finished() or
                   player.next_time() > irt::time_domain::from_real(target))
              << "nothing due is left";

            // the same target: nothing to do
            const auto step = player.step();
            expect(player.advance_until(irt::time_domain::from_real(target), 1s)
                     .has_value());
            expect(player.step() == step);
        }

        expect(player.step() > 0_u);
    };

    "player: advance_until gives the state of the plain run"_test = [] {
        auto& tm = test_tm();
        simulation          sim;
        world      w;
        build_world(sim, w);
        simulation_player player(sim, tm, 0, { 8, 16 });
        expect(player.start().has_value());
        expect(player.advance_until(0.4_t, 1s).has_value());

        const auto n = player.step();
        expect(n > 0_u);

        // the plain run, step by step
        simulation sim2;
        world      w2;
        build_world(sim2, w2);
        expect(start(sim2));
        expect(plain_steps(sim2, static_cast<int>(n)));

        // The only difference: advance_until moves the clock to its target.
        expect(player.current_time() == 0.4_t);
        expect(sim2.current_time() <= 0.4_t);
        sim2.current_time(0.4_t);
        expect(same(dump(sim), dump(sim2), "advance_until"));
    };

    "player: max_steps and the budget limit advance_until"_test = [] {
        auto& tm = test_tm();
        simulation          sim;
        world      w;
        build_world(sim, w);
        simulation_player player(sim, tm, 0, { 8, 16 });
        expect(player.start().has_value());

        expect(player.advance_until(0.9_t, 1s, 3).has_value());
        expect(player.step() == 3_u);

        // a null budget: one step at least when something is due
        expect(player.advance_until(0.9_t, 0ns).has_value());
        expect(player.step() == 4_u);
    };

    "player: the end of the simulation in real time"_test = [] {
        auto& tm = test_tm();
        simulation          sim;
        world      w;
        build_world(sim, w);
        sim.limits.set_bound(0_t, 0.5_t);
        simulation_player player(sim, tm, 0, { 8, 16 });
        expect(player.start().has_value());

        expect(player.advance_until(0.4_t, 1s).has_value());
        expect(not player.finished());

        // The end is reached when the target reaches it, not before.
        expect(player.advance_until(0.4999_t, 1s).has_value());
        expect(not player.finished());

        expect(player.advance_until(0.5_t, 1s).has_value());
        expect(player.finished());
        expect(player.advance_until(100.0_t, 1s).has_value());
        expect(player.finished());
    };

    "real time: the simulation never goes faster than the clock"_test = [] {
        auto& tm = test_tm();
        simulation          sim;
        world      w;
        build_world(sim, w);
        sim.limits.set_bound(0_t, 0.5_t);

        simulation_player player(sim, tm, 0, { 8, 16 });
        expect(player.start().has_value());

        // one unit of simulation time = 100 ms: 50 ms for the whole run
        realtime_pacer pacer(100ms);
        const auto     t0 = clock::now();
        pacer.rebase(player.current_time(), t0);

        int tasks = 0;
        while (not player.finished() and tasks < 10000) {
            const auto now = clock::now();
            expect(player.advance_until(pacer.target(now), 16ms).has_value());
            expect(player.current_time() <= pacer.target(clock::now()) + 1e-9_t)
              << "the simulation is never ahead of the real time";

            std::this_thread::sleep_for(1ms); // one "frame"
            ++tasks;
        }

        const auto elapsed = clock::now() - t0;
        expect(player.finished());
        expect(elapsed >= 50ms) << "the run lasts at least its real duration";
        expect(elapsed < 5s);
    };

    "real time: pause and resume without catch-up"_test = [] {
        auto& tm = test_tm();
        simulation          sim;
        world      w;
        build_world(sim, w);
        simulation_player player(sim, tm, 0, { 8, 16 });
        expect(player.start().has_value());

        const auto     t0 = clock::now();
        realtime_pacer pacer(1s);
        pacer.rebase(player.current_time(), t0);

        // 0.2 s later
        expect(player.advance_until(pacer.target(t0 + 200ms), 1s).has_value());
        const auto reached = player.current_time();
        expect(reached <= irt::time_domain::from_real(0.2 + 1e-9));

        // The user pauses for ten seconds, then resumes: rebase.
        const auto resume = t0 + 10s;
        pacer.rebase(player.current_time(), resume);
        expect(player.advance_until(pacer.target(resume), 1s).has_value());
        expect(player.current_time() == reached) << "no catch-up burst";

        expect(
          player.advance_until(pacer.target(resume + 100ms), 1s).has_value());
        expect(player.current_time() <= reached + 0.1_t + 1e-9_t);
    };

    "live: an empty simulation without end waits, the clock goes on"_test = [] {
        auto& tm = test_tm();
        simulation          sim;
        sim.limits.set_bound(0_t, irt::time_domain::infinity);

        simulation_player player(sim, tm, 0, { 8, 16 });
        expect(player.start().has_value());
        expect(player.is_live());
        expect(not player.finished());
        expect(not player.can_step_forward());

        for (const double target : { 1.0, 2.0, 5.5, 100.0 }) {
            expect(player.advance_until(irt::time_domain::from_real(target), 1s)
                     .has_value());
            expect(not player.finished()) << "never finishes";
            expect(player.current_time() == irt::time_domain::from_real(target))
              << "the clock goes on";
            expect(player.step() == 0_u);
        }

        // the others ways to move do not finish nor spin
        const auto t0 = clock::now();
        expect(player.step_forward().has_value());
        expect(player.go_to(10).has_value());
        expect(player.advance(1s).has_value());
        expect(clock::now() - t0 < 500ms) << "advance does not spin";
        expect(player.step() == 0_u);
        expect(not player.finished());
        expect(player.current_time() == 100.0_t);

        // the clock never goes back
        expect(player.advance_until(50.0_t, 1s).has_value());
        expect(player.current_time() == 100.0_t);
    };

    "live: models added while the simulation waits are taken in charge"_test =
      [] {
          auto& tm = test_tm();
          simulation          sim;
          sim.limits.set_bound(0_t, irt::time_domain::infinity);

          simulation_player player(sim, tm, 0, { 8, 16 });
          expect(player.start().has_value());

          auto add_constant = [&sim](const double offset) {
              auto& c  = sim.alloc<irt::constant>();
              auto  id = sim.get_id(c);
              sim.parameters[get_index(id)].set_constant(1.0, offset);
              expect(sim
                       .make_initialize(*sim.models.try_to_get(id),
                                        sim.current_time())
                       .has_value());
          };

          expect(player.advance_until(2.0_t, 1s).has_value());
          expect(player.current_time() == 2.0_t);

          add_constant(0.5); // at 2.0: the event is at 2.5
          expect(player.forget_history().has_value());
          expect(player.earliest_step() == 0_u);
          expect(player.next_time() == 2.5_t);

          expect(player.advance_until(2.4_t, 1s).has_value());
          expect(player.step() == 0_u) << "not due";
          expect(player.current_time() == 2.4_t);

          expect(player.advance_until(2.5_t, 1s).has_value());
          expect(player.step() == 1_u) << "the event of the new model";
          expect(player.current_time() == 2.5_t);

          // nothing more to do: it waits again.
          expect(player.advance_until(10.0_t, 1s).has_value());
          expect(not player.finished());
          expect(player.current_time() == 10.0_t);
          expect(player.step() == 1_u);

          add_constant(0.25); // at 10.0
          expect(player.forget_history().has_value());
          expect(player.earliest_step() == 1_u) << "the new beginning";
          expect(not player.can_step_back());

          expect(player.advance_until(11.0_t, 1s).has_value());
          expect(player.step() == 2_u);
          expect(player.current_time() == 11.0_t);
          expect(player.can_step_back());
      };

    "player: the history restarts after an edition"_test = [] {
        auto edit = [](simulation& sim) {
            auto& c  = sim.alloc<irt::constant>();
            auto  id = sim.get_id(c);
            sim.parameters[get_index(id)].set_constant(1.0, 0.0625);
            expect(
              sim
                .make_initialize(*sim.models.try_to_get(id), sim.current_time())
                .has_value());
        };

        auto& tm = test_tm();
        simulation          sim;
        world      w;
        build_world(sim, w);
        simulation_player player(sim, tm, 0, { 4, 8 });
        expect(player.start().has_value());
        expect(player.go_to(20).has_value());

        edit(sim);
        expect(player.forget_history().has_value());
        expect(player.earliest_step() == 20_u);
        expect(player.step() == 20_u);
        expect(not player.can_step_back());

        expect(player.step_back().has_value());
        expect(player.step() == 20_u) << "no step back before the edition";
        expect(player.go_to(3).has_value());
        expect(player.step() == 20_u) << "go_to is limited to the beginning";

        expect(player.go_to(40).has_value());
        expect(player.go_to(25).has_value());

        // The reference: the same steps and the same edition, with no player.
        simulation sim2;
        world      w2;
        build_world(sim2, w2);
        expect(start(sim2));
        expect(plain_steps(sim2, 20));
        edit(sim2);
        expect(plain_steps(sim2, 5));
        expect(same(dump(sim), dump(sim2), "rewind after an edition"));
    };

    "real time: a live simulation follows the clock and waits"_test = [] {
        auto& tm = test_tm();
        simulation          sim;
        sim.limits.set_bound(0_t, irt::time_domain::infinity);
        simulation_player player(sim, tm, 0, { 8, 16 });
        expect(player.start().has_value());

        realtime_pacer pacer(10ms);
        pacer.rebase(player.current_time(), clock::now());

        for (int i = 0; i != 30; ++i) {
            const auto now = clock::now();
            expect(player.advance_until(pacer.target(now), 16ms).has_value());
            expect(player.current_time() == pacer.target(now));
            expect(not player.finished());
            std::this_thread::sleep_for(1ms);
        }

        expect(player.current_time() >= 2.0_t) << "30 ms at 10 ms per unit";
    };

    /*
     * parallel tick of the observers
     */

    "parallel tick: the same states as the sequential tick"_test = [] {
        // A chunk of one observer: the 5 observers of the world are shared
        // as soon as 2 are due, here at the end of the simulation (all the
        // observers).
        for (const double end : { 1.5 }) {
            auto build = [end](simulation& sim, world& w) {
                build_world(sim, w);
                sim.limits.set_bound(0_t, irt::time_domain::from_real(end));
            };

            std::vector<bytes> plain;
            {
                simulation sim;
                world      w;
                build(sim, w);
                expect(start(sim));
                plain.push_back(dump(sim));
                for (int i = 0; i != 300; ++i) {
                    if (sim.current_time_expired())
                        break;
                    expect(plain_steps(sim, 1));
                    plain.push_back(dump(sim));
                }
                // the last state is the finalized one
                expect(sim.current_time_expired());
                expect(plain_finish(sim));
                plain.back() = dump(sim);
            }
            expect(plain.size() > 20_u);

            simulation sim;
            world      w;
            build(sim, w);

            simulation_player_options opt{ 8, 16 };
            opt.observers_per_chunk = 1;
    
            simulation_player player(sim, test_tm(), 0, opt);
            expect(player.start().has_value());

            for (std::size_t i = 1; i < plain.size(); ++i) {
                expect(player.step_forward().has_value());
                if (not same(dump(sim), plain[i], "forward"))
                    break;
            }
            expect(player.finished());

            // back and forth: the restores and the replays use the parallel
            // tick
            expect(player.go_to(5).has_value());
            expect(same(dump(sim), plain[5], "5"));
            expect(player.go_to(plain.size() - 1).has_value());
            expect(same(dump(sim), plain.back(), "the end"));
            expect(player.step_back().has_value());
            expect(same(dump(sim), plain[plain.size() - 2], "before the end"));
        }
    };

    "parallel tick: near-full observers"_test = [] {
        // A time_func sends an event every 0.01 to 200 counters (two steps by
        // event): after 192 events (3/4 of the raw buffer) all the observers
        // are near-full at the same step (immediate observers).
        constexpr int fan = 200;

        auto build = [](simulation& sim) {
            sim.limits.set_bound(0_t, 1000.0_t);

            auto&      tf    = sim.alloc<time_func>();
            const auto tf_id = sim.get_id(tf);
            sim.parameters[get_index(tf_id)].copy_from(
              *sim.models.try_to_get(tf_id));

            for (int i = 0; i != fan; ++i) {
                auto& c = sim.alloc<counter>();
                c.type  = counter::observation_type::event_number;

                const auto id = sim.get_id(c);
                sim.parameters[get_index(id)].copy_from(
                  *sim.models.try_to_get(id));

                expect(sim.connect_dynamics(tf, 0, c, 0).has_value());
                expect(
                  sim.observe(*sim.models.try_to_get(id), 0.05_t).has_value());
            }
        };

        constexpr int steps = 400; // 2 steps by event: near-full at about 382

        std::vector<bytes> plain;
        {
            simulation sim;
            build(sim);
            expect(start(sim));
            for (int i = 1; i <= steps; ++i) {
                expect(plain_steps(sim, 1));
                if (i % 50 == 0 or i >= 380)
                    plain.push_back(dump(sim));
            }
        }

        simulation sim;
        build(sim);

        simulation_player_options opt{ 16, 16 };
        opt.observers_per_chunk = 16; // 13 chunks

        simulation_player player(sim, test_tm(), 0, opt);
        expect(player.start().has_value());

        int    big_steps = 0;
        size_t k         = 0;
        for (int i = 1; i <= steps; ++i) {
            expect(player.step_forward().has_value());
            if (sim.immediate_observers.size() >= 2u * 16u)
                ++big_steps;
            if (i % 50 == 0 or i >= 380)
                if (not same(dump(sim), plain[k++], "near-full"))
                    break;
        }
        expect(big_steps > 0) << "the parallel tick of near-full observers";
        expect(player.step() == static_cast<u64>(steps));

        // a rollback replays the near-full steps with the parallel tick
        expect(player.go_to(370).has_value());
        expect(player.go_to(steps).has_value());
        expect(same(dump(sim), plain.back(), "near-full, replay"));
    };

    "parallel tick: many observers at the end of the simulation"_test = [] {
        constexpr int extra = 300;

        auto build = [](simulation& sim, world& w) {
            build_world(sim, w);
            sim.limits.set_bound(0_t, 0.3_t);

            for (int i = 0; i != extra; ++i) {
                auto& c = sim.alloc<counter>();
                c.type  = counter::observation_type::event_number;

                const auto id = sim.get_id(c);
                sim.parameters[get_index(id)].copy_from(
                  *sim.models.try_to_get(id));
                expect(
                  sim.observe(*sim.models.try_to_get(id), 0.05_t).has_value());
            }
        };

        simulation sim2;
        world      w2;
        build(sim2, w2);
        expect(start(sim2));
        int n = 0;
        while (not sim2.current_time_expired() and n < 10000) {
            expect(plain_steps(sim2, 1));
            ++n;
        }
        expect(n > 0);
        expect(plain_finish(sim2));
        const auto expected = dump(sim2);

        simulation sim;
        world      w;
        build(sim, w);

        simulation_player_options opt{ 8, 16 };
        opt.observers_per_chunk = 16; // 19 chunks

        simulation_player player(sim, test_tm(), 0, opt);
        expect(player.start().has_value());
        expect(player.go_to(static_cast<u64>(n)).has_value());
        expect(player.step() == static_cast<u64>(n));
        expect(same(dump(sim), expected, "305 observers"));

        // and again, through a rollback
        expect(player.go_to(3).has_value());
        expect(player.go_to(static_cast<u64>(n)).has_value());
        expect(same(dump(sim), expected, "305 observers, replay"));
    };

    "parallel tick: the task list is optional"_test = [] {
        simulation sim;
        world      w;
        build_world(sim, w);

        simulation_player player(sim); // nullptr: sequential
        expect(player.start().has_value());
        expect(player.go_to(100).has_value());
        expect(same(dump(sim), ref[100], "no list"));
    };

    "parallel tick: an edition adds observers"_test = [] {
        auto edit = [](simulation& sim) {
            for (int i = 0; i != 100; ++i) {
                auto& c = sim.alloc<counter>();
                c.type  = counter::observation_type::event_number;

                const auto id = sim.get_id(c);
                sim.parameters[get_index(id)].copy_from(
                  *sim.models.try_to_get(id));
                expect(sim.make_initialize(*sim.models.try_to_get(id),
                                           sim.current_time())
                         .has_value());
                expect(
                  sim.observe(*sim.models.try_to_get(id), 0.05_t).has_value());
            }
        };

        auto run = [&](const bool parallel) {
            simulation sim;
            world      w;
            build_world(sim, w);
            sim.limits.set_bound(0_t, 0.5_t);

            simulation_player_options opt{ 8, 16 };
            opt.observers_per_chunk = 16;

            simulation_player player = parallel
                                         ? simulation_player(sim, test_tm(), 0, opt)
                                         : simulation_player(sim, opt);
            expect(player.start().has_value());
            expect(player.go_to(10).has_value());

            edit(sim);
            expect(player.forget_history().has_value());
            expect(player.go_to(1000).has_value());
            expect(player.finished());

            return dump(sim);
        };

        expect(same(run(true), run(false), "parallel = sequential"));
    };

    "parallel tick: one worker, the second pair of lists"_test = [] {
        // Two simulations (two pairs of lists) and a single unordered worker:
        // the player uses the list of its index, and one helper at most.
        task_manager tm2(task_manager_options{ 2, 1 });
        tm2.start();
        expect(tm2.list_size() == 2_u);
        expect(tm2.unordered_worker_size() == 1_u);

        auto build = [](simulation& sim) {
            world w;
            build_world(sim, w);
            sim.limits.set_bound(0_t, 0.3_t);

            for (int i = 0; i != 120; ++i) {
                auto& c = sim.alloc<counter>();
                c.type  = counter::observation_type::event_number;

                const auto id = sim.get_id(c);
                sim.parameters[get_index(id)].copy_from(
                  *sim.models.try_to_get(id));
                expect(
                  sim.observe(*sim.models.try_to_get(id), 0.05_t).has_value());
            }
        };

        simulation ref_sim;
        build(ref_sim);
        expect(start(ref_sim));
        u64 n = 0;
        while (not ref_sim.current_time_expired() and n < 10000) {
            expect(plain_steps(ref_sim, 1));
            ++n;
        }
        expect(plain_finish(ref_sim));
        const auto expected = dump(ref_sim);

        simulation_player_options opt{ 8, 16 };
        opt.observers_per_chunk = 8;

        for (const size_t index : { size_t{ 0 }, size_t{ 1 }, size_t{ 2 } }) {
            // index 2 is out of range: sequential tick
            simulation sim;
            build(sim);

            simulation_player player(sim, tm2, index, opt);
            expect(player.start().has_value());
            expect(player.go_to(n).has_value());
            expect(same(dump(sim), expected, "list index"));
        }
    };
}
