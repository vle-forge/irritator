// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/core.hpp>
#include <irritator/modeling.hpp>
#include <irritator/thread.hpp>

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <boost/ut.hpp>

using namespace std::chrono_literals;

constexpr auto mono_tm   = irt::task_manager_options{ .list_count   = 1,
                                                      .worker_count = 4 };
constexpr auto double_tm = irt::task_manager_options{ .list_count   = 2,
                                                      .worker_count = 4 };

static void function_1(std::atomic_int& counter) noexcept
{
    counter.fetch_add(1, std::memory_order_acq_rel);
}

static void function_100(std::atomic_int& counter) noexcept
{
    counter.fetch_add(100, std::memory_order_acq_rel);
}

using data_task = irt::lambda_function<void(void)>;
enum class data_task_id : irt::u32;

using data_task_ref = irt::lambda_function<void(void)>;

// Busy wait: a duration that is a lower bound whatever the timer granularity.
static void spin_for(std::chrono::microseconds d) noexcept
{
    const auto end = std::chrono::steady_clock::now() + d;
    while (std::chrono::steady_clock::now() < end)
        ;
}

template<typename Pred>
static bool wait_until(Pred&& pred, std::chrono::milliseconds timeout = 5s)
{
    const auto end = std::chrono::steady_clock::now() + timeout;
    while (!pred()) {
        if (std::chrono::steady_clock::now() > end)
            return false;
        std::this_thread::yield();
    }
    return true;
}

// Counts its destructions, but not the ones of a moved-from instance.
struct destruction_counter {
    std::atomic_int* destroyed;

    explicit destruction_counter(std::atomic_int& d) noexcept
      : destroyed(&d)
    {}
    destruction_counter(destruction_counter&& o) noexcept
      : destroyed(std::exchange(o.destroyed, nullptr))
    {}
    destruction_counter(const destruction_counter&)            = delete;
    destruction_counter& operator=(const destruction_counter&) = delete;
    destruction_counter& operator=(destruction_counter&&)      = delete;

    // The busy wait widens the window where a worker would still destroy the
    // captures after it reported the task as done.
    ~destruction_counter() noexcept
    {
        if (destroyed) {
            spin_for(std::chrono::microseconds(500));
            destroyed->fetch_add(1, std::memory_order_relaxed);
        }
    }
};

// ---------------------------------------------------------------------------

static int count_logs(const std::string_view msg) noexcept
{
    irt::log_history history;
    history.collect();

    auto found   = 0;
    auto version = irt::u64{ 0 };
    auto cursor  = irt::u64{ 0 };
    history.read_log(version, cursor, [&](const auto logs) noexcept {
        for (const auto& l : logs)
            if (l.msg.sv() == msg)
                ++found;
    });

    return found;
}

int main()
{
    using namespace boost::ut;

    // First test: the registry is still at its initial capacity, so the 64
    // threads below force it to grow.
    "journal-keeps-its-address-while-the-registry-grows"_test = [] {
        constexpr int     others = 64;
        std::atomic<bool> attached{ false };
        std::atomic<bool> release{ false };
        std::atomic<int>  others_attached{ 0 };

        std::thread first([&] {
            irt::journal_scope scope;
            attached = true;
            while (not release)
                std::this_thread::yield();
            irt::log(irt::log_level::info,
                     std::string_view{ "journal-first-thread" });
        });

        while (not attached)
            std::this_thread::yield();

        std::vector<std::thread> threads;
        for (int i = 0; i < others; ++i)
            threads.emplace_back([&] {
                irt::journal_scope scope;
                ++others_attached;
                while (not release)
                    std::this_thread::yield();
            });

        while (others_attached < others)
            std::this_thread::yield();

        expect(ge(irt::journal_registry::instance().size(), others + 1));

        release = true;
        first.join();
        for (auto& t : threads)
            t.join();

        expect(eq(count_logs("journal-first-thread"), 1));
    };

    "journal-of-a-finished-thread-is-reused"_test = [] {
        const auto before = irt::journal_registry::instance().size();

        for (int i = 0; i < 16; ++i)
            std::thread([] {
                irt::journal_scope scope;
                irt::log(irt::log_level::info,
                         std::string_view{ "journal-reused" });
            }).join();

        expect(le(irt::journal_registry::instance().size(), before + 1));
        expect(eq(count_logs("journal-reused"), 16));
    };

    "journal-scope-restores-the-previous-journal"_test = [] {
        const auto*                before      = irt::current_journal;
        const irt::thread_journal* outer       = nullptr;
        const irt::thread_journal* inner       = nullptr;
        const irt::thread_journal* after_inner = nullptr;

        {
            irt::journal_scope outer_scope;
            outer = irt::current_journal;
            {
                irt::journal_scope inner_scope;
                inner = irt::current_journal;
            }
            after_inner = irt::current_journal;
        }

        expect(outer != nullptr);
        expect(inner != nullptr and inner != outer);
        expect(after_inner == outer);
        expect(irt::current_journal == before);
    };

    "data-task-copy-capture"_test = [] {
        irt::data_array<data_task, data_task_id> d(32);

        int a = 16;
        int b = 32;

        auto& first = d.alloc([a, b]() noexcept {
            expect(eq(a, 16));
            expect(eq(b, 32));
        });

        a *= 10;
        b *= 10;

        first();

        expect(eq(a, 160));
        expect(eq(b, 320));
    };

    "data-task-reference-capture"_test = [] {
        irt::data_array<data_task_ref, data_task_id> d(32);

        int a = 16;
        int b = 32;

        auto& first = d.alloc([&a, &b]() noexcept {
            expect(eq(a, 160));
            expect(eq(b, 320));
        });

        a *= 10;
        b *= 10;

        first();

        expect(eq(a, 160));
        expect(eq(b, 320));
    };

    "lambda-function-mutable"_test = [] {
        irt::lambda_function<int(int)> f([n = 0](int x) mutable noexcept {
            n += x;
            return n;
        });

        expect(eq(f(2), 2));
        expect(eq(f(3), 5));
    };

    "lambda-function-move-and-reset"_test = [] {
        std::atomic_int destroyed{ 0 };

        {
            irt::task a([c = destruction_counter(destroyed)] {});
            irt::task b(std::move(a));
            expect(not a);
            expect(static_cast<bool>(b));

            irt::task c;
            c = std::move(b);
            expect(eq(destroyed.load(), 0));

            c.reset();
            expect(not c);
            expect(eq(destroyed.load(), 1));
        }

        expect(eq(destroyed.load(), 1));
    };

    "lambda-function-size"_test = [] {
        constexpr auto align = alignof(std::max_align_t);
        constexpr auto size  = (64u + sizeof(void*) + align - 1u) / align;

        static_assert(sizeof(irt::task) == size * align);
    };

    "spin-lock"_test = [] {
        std::atomic_int counter = 0;
        irt::spin_mutex spin;

        std::thread j1([&counter, &spin]() {
            for (int i = 0; i < 1000; ++i) {
                {
                    std::scoped_lock lock{ spin };
                    ++counter;
                }
                std::this_thread::yield();
            }
        });

        std::thread j2([&counter, &spin]() {
            for (int i = 0; i < 1000; ++i) {
                {
                    std::scoped_lock lock{ spin };
                    --counter;
                }
                std::this_thread::yield();
            }
        });

        j1.join();
        j2.join();
        expect(eq(counter.load(), 0));
    };

    "scoped-lock"_test = [] {
        irt::spin_mutex mutex_1;
        irt::spin_mutex mutex_2;

        for (int i = 0; i < 30; ++i) {
            std::atomic_int mult = 0;

            std::thread j1([&mult, &mutex_1]() {
                std::scoped_lock lock(mutex_1);
                mult += 1;
            });

            std::thread j2([&mult, &mutex_2]() {
                std::scoped_lock lock(mutex_2);
                mult += 10;
            });

            std::thread j3([&mult, &mutex_1, &mutex_2]() {
                std::scoped_lock lock(mutex_1, mutex_2);
                mult += 100;
            });

            j1.join();
            j2.join();
            j3.join();
            expect(eq(mult.load(), 111));
        }
    };

    // -----------------------------------------------------------------------
    // Task system: ordered lists
    //
    // Rules of these tests:
    //  - the number of workers is explicit (the default is
    //    hardware_concurrency() threads, which is slow to start on Windows);
    //  - no sleep_for(): the tests wait for events (wait_empty,
    //    wait_completion, wait_until) or count operations;
    //  - `expect` is only called from the test thread, never from a task.
    // -----------------------------------------------------------------------

    "ordered: captures are destroyed before wait_empty returns"_test = [] {
        irt::task_manager tm(mono_tm);
        tm.start();
        std::atomic_int destroyed{ 0 };

        for (int i = 0; i < 64; ++i)
            expect(tm.ordered(0).add([c = destruction_counter(destroyed)] {}));

        tm.ordered(0).wait_empty();
        expect(eq(destroyed.load(), 64));
        tm.shutdown();
    };

    "ordered: tasks run once, in submission order"_test = [] {
        irt::task_manager tm(mono_tm);
        tm.start();

        std::vector<int> order; // written by the worker only, read after wait
        for (int i = 0; i < 200; ++i)
            expect(tm.ordered(0).add([&order, i] { order.push_back(i); }));

        tm.ordered(0).wait_empty();

        expect(eq(order.size(), std::size_t{ 200 }));
        bool sorted = true;
        for (int i = 0; i < static_cast<int>(order.size()); ++i)
            sorted = sorted && order[static_cast<std::size_t>(i)] == i;
        expect(sorted) << "FIFO order broken";

        expect(eq(tm.ordered(0).tasks_submitted(), irt::u64{ 200 }));
        expect(eq(tm.ordered(0).tasks_completed(), irt::u64{ 200 }));
        tm.shutdown();
    };

    "ordered: wait_empty on an idle list returns immediately"_test = [] {
        irt::task_manager tm(mono_tm);
        tm.start();
        tm.ordered(0).wait_empty();
        tm.ordered(0).wait_empty();
        expect(eq(tm.ordered(0).tasks_submitted(), irt::u64{ 0 }));
        tm.shutdown();
    };

    "ordered: add / wait_empty cycles"_test = [] {
        irt::task_manager tm(mono_tm);
        tm.start();

        std::atomic_int counter = 0;
        for (int i = 0; i < 30; ++i) {
            tm.ordered(0).add([&counter] { function_1(counter); });
            tm.ordered(0).add([&counter] { function_100(counter); });
            tm.ordered(0).add([&counter] { function_1(counter); });
            tm.ordered(0).add([&counter] { function_100(counter); });
            tm.ordered(0).wait_empty();
            expect(eq(counter.load(), (i + 1) * 202));
        }
        tm.shutdown();
    };

    // The queue holds up to 200 tasks (< task_max) that the worker has not
    // started yet: add() must wake the worker without any submit().
    "ordered: bursts close to the capacity of the queue"_test = [] {
        irt::task_manager tm(mono_tm);
        tm.start();

        constexpr int burst = 200;
        static_assert(burst < irt::ordered_task_list::task_max);

        std::atomic_int counter = 0;
        for (int x = 0; x < 5; ++x) {
            for (int i = 0; i < burst / 2; ++i) {
                tm.ordered(0).add([&counter] { function_1(counter); });
                tm.ordered(0).add([&counter] { function_100(counter); });
            }
            tm.ordered(0).wait_empty();
            expect(eq(counter.load(), (x + 1) * (burst / 2) * 101));
        }
        tm.shutdown();
    };

    "ordered: add refuses a task when the queue is full"_test = [] {
        irt::task_manager tm(mono_tm);
        tm.start();

        std::atomic<bool> running{ false };
        std::atomic<bool> release{ false };
        std::atomic<int>  executed{ 0 };

        // Keeps the worker busy: the queue itself is then empty.
        tm.ordered(0).add([&] {
            running = true;
            while (!release.load())
                std::this_thread::yield();
        });
        expect(wait_until([&] { return running.load(); }));

        constexpr int attempts = 300;
        int           accepted = 0;
        for (int i = 0; i < attempts; ++i)
            if (tm.ordered(0).add([&executed] { ++executed; }))
                ++accepted;

        // The ring buffer keeps one slot free: task_max - 1 usable slots.
        expect(
          ge(accepted, static_cast<int>(irt::ordered_task_list::task_max) - 1));
        expect(accepted < attempts) << "add() accepted more than the capacity";

        // Rejected tasks are not counted: wait_empty() cannot wait for them.
        expect(eq(tm.ordered(0).tasks_submitted(),
                  static_cast<irt::u64>(1 + accepted)));

        release = true;
        tm.ordered(0).wait_empty();

        expect(eq(executed.load(), accepted));
        expect(
          eq(tm.ordered(0).tasks_completed(), tm.ordered(0).tasks_submitted()));
        tm.shutdown();
    };

    "ordered: concurrent producers"_test = [] {
        irt::task_manager tm(mono_tm);
        tm.start();

        constexpr int            producers = 3;
        constexpr int            per_prod  = 80; // 240 < task_max
        std::atomic_int          counter   = 0;
        std::atomic_int          refused   = 0;
        std::atomic<int>         ready{ 0 };
        std::atomic<bool>        go{ false };
        std::vector<std::thread> threads;

        for (int p = 0; p < producers; ++p)
            threads.emplace_back([&] {
                ++ready;
                while (!go.load())
                    std::this_thread::yield();
                for (int i = 0; i < per_prod; ++i)
                    if (!tm.ordered(0).add([&counter] { ++counter; }))
                        ++refused;
            });

        expect(wait_until([&] { return ready.load() == producers; }));
        go = true;
        for (auto& t : threads)
            t.join();

        tm.ordered(0).wait_empty();
        expect(eq(refused.load(), 0));
        expect(eq(counter.load(), producers * per_prod));
        expect(eq(tm.ordered(0).tasks_completed(),
                  irt::u64{ producers * per_prod }));
        tm.shutdown();
    };

    "ordered: two lists run independently and in parallel"_test = [] {
        irt::task_manager tm(double_tm);
        tm.start();

        // Each task waits for the other one: this only terminates if the two
        // lists really run at the same time.
        std::atomic<bool> a_in{ false };
        std::atomic<bool> b_in{ false };
        std::atomic<bool> a_saw_b{ false };
        std::atomic<bool> b_saw_a{ false };

        tm.ordered(0).add([&] {
            a_in    = true;
            a_saw_b = wait_until([&] { return b_in.load(); });
        });
        tm.ordered(1).add([&] {
            b_in    = true;
            b_saw_a = wait_until([&] { return a_in.load(); });
        });

        tm.ordered(0).wait_empty();
        tm.ordered(1).wait_empty();

        expect(a_saw_b.load());
        expect(b_saw_a.load());
        tm.shutdown();
    };

    "ordered: two lists, balanced +1 / -1"_test = [] {
        irt::task_manager tm(double_tm);
        std::atomic_int   buffer = 0;
        tm.start();

        for (int x = 0; x < 20; ++x) {
            for (int i = 0; i < 100; ++i) {
                tm.ordered(0).add([&buffer] { buffer.fetch_add(1); });
                tm.ordered(1).add([&buffer] { buffer.fetch_sub(1); });
            }
            tm.ordered(0).wait_empty();
            tm.ordered(1).wait_empty();
        }

        expect(eq(buffer.load(), 0));
        expect(eq(tm.ordered(0).tasks_completed(), irt::u64{ 2000 }));
        expect(eq(tm.ordered(1).tasks_completed(), irt::u64{ 2000 }));
        tm.shutdown();
    };

    "ordered: worker statistics"_test = [] {
        irt::task_manager tm(mono_tm);
        tm.start();

        for (int i = 0; i < 3; ++i)
            tm.ordered(0).add([] { spin_for(2ms); });
        tm.ordered(0).wait_empty();

        // Updated before wait_empty() returns.
        expect(eq(tm.wordered_tasks_completed(0), irt::u64{ 3 }));
        // The execution time (ms) was the number of tasks before the fix.
        // Compares the counts: libstdc++ 11 has no operator<< for durations.
        expect(ge(tm.wordered_execution_time(0).count(),
                  std::chrono::milliseconds{ 6 }.count()));
        expect(tm.wordered_execution_time(0) <
               std::chrono::milliseconds{ 5000 });
        tm.shutdown();
    };

    "lists: status snapshots"_test = [] {
        using phase = irt::unordered_task_list::phase;

        irt::task_manager tm(mono_tm);
        tm.start();

        for (int i = 0; i < 3; ++i)
            expect(tm.ordered(0).add([] {}));
        tm.ordered(0).wait_empty();

        const auto o = tm.ordered(0).get_status();
        expect(eq(o.queued, 0u));
        expect(eq(o.running, 0u));
        expect(not o.stopping);

        for (int i = 0; i < 4; ++i)
            expect(tm.unordered(0).add([] {}));

        auto u = tm.unordered(0).get_status();
        expect(u.current == phase::accepting);
        expect(eq(u.pending, 4u));
        expect(eq(u.incoming, 0u));

        tm.unordered(0).submit();
        tm.unordered(0).wait_completion();

        u = tm.unordered(0).get_status();
        expect(u.current == phase::accepting);
        expect(eq(u.pending, 0u));
        expect(eq(u.batch_size, 4u));
        expect(eq(u.started, 4u));
        expect(eq(u.completed, 4u));

        tm.shutdown();
        expect(tm.ordered(0).get_status().stopping);
        expect(tm.unordered(0).get_status().current == phase::shutting_down);
    };

    // The worker must update its statistics BEFORE the list publishes the
    // completion (wait_empty() relies on it). The observer spins on the list
    // counter instead of sleeping on the condition variable, to catch the few
    // nanoseconds between the two updates.
    "ordered: statistics are published before the completion"_test = [] {
        irt::task_manager tm(mono_tm);
        tm.start();

        int stale = 0;
        for (int i = 0; i < 3000; ++i) {
            tm.ordered(0).add([] {});
            while (tm.ordered(0).tasks_completed() !=
                   static_cast<irt::u64>(i + 1))
                std::this_thread::yield();
            stale += tm.wordered_tasks_completed(0) !=
                     static_cast<irt::u64>(i + 1);
        }
        expect(eq(stale, 0)) << "worker statistics published too late";
        tm.shutdown();
    };

    "ordered: statistics can be read while the worker runs"_test = [] {
        irt::task_manager tm(mono_tm);
        tm.start();

        std::atomic<bool>     stop{ false };
        std::atomic<irt::u64> violations{ 0 };
        std::atomic<irt::u64> polls{ 0 };

        std::thread poller([&] {
            irt::u64 last = 0;
            while (!stop.load()) {
                // `completed` first: completed <= submitted at every instant.
                const auto completed = tm.ordered(0).tasks_completed();
                const auto submitted = tm.ordered(0).tasks_submitted();
                const auto wcomp     = tm.wordered_tasks_completed(0);
                if (completed > submitted || completed < last)
                    ++violations;
                (void)wcomp;
                (void)tm.wordered_execution_time(0);
                last = completed;
                ++polls;
            }
        });

        for (int i = 0; i < 1500; ++i)
            tm.ordered(0).add([] {});
        tm.ordered(0).wait_empty();
        // keep the poller running until it has observed something
        expect(wait_until([&] { return polls.load() > 10; }));

        stop = true;
        poller.join();
        expect(eq(violations.load(), irt::u64{ 0 }));
        tm.shutdown();
    };

    "ordered: shutdown wakes wait_empty"_test = [] {
        irt::task_manager tm(mono_tm);
        tm.start();

        std::atomic<bool> running{ false };
        std::atomic<bool> release{ false };
        std::atomic<bool> woken{ false };

        tm.ordered(0).add([&] {
            running = true;
            while (!release.load())
                std::this_thread::yield();
        });
        expect(wait_until([&] { return running.load(); }));

        std::atomic<bool> entered{ false };
        std::thread       waiter([&] {
            entered = true;
            tm.ordered(0).wait_empty();
            woken = true;
        });
        expect(wait_until([&] { return entered.load(); }));
        std::this_thread::sleep_for(20ms); // let the waiter block (once)
        expect(!woken.load()) << "wait_empty() returned with a task running";

        tm.ordered(0).shutdown();
        const bool ok = wait_until([&] { return woken.load(); });
        release       = true; // always, so that the test cannot hang
        waiter.join();
        expect(ok) << "wait_empty() was not woken by shutdown()";
        tm.shutdown();
    };

    "ordered: shutdown drains the accepted tasks, then refuses new ones"_test =
      [] {
          irt::task_manager tm(mono_tm);
          tm.start();

          std::atomic_int counter = 0;
          for (int i = 0; i < 100; ++i)
              tm.ordered(0).add([&counter] { ++counter; });

          tm.shutdown(); // joins the worker after the drain

          expect(eq(counter.load(), 100));
          expect(tm.ordered(0).stopping());
          expect(!tm.ordered(0).add([&counter] { ++counter; }));
          expect(eq(counter.load(), 100));
          tm.shutdown(); // idempotent
      };

    // -----------------------------------------------------------------------
    // Task system: unordered lists
    // -----------------------------------------------------------------------

    "unordered: captures are destroyed before wait_completion returns"_test =
      [] {
          irt::task_manager tm(mono_tm);
          tm.start();
          std::atomic_int destroyed{ 0 };

          for (int i = 0; i < 64; ++i)
              expect(
                tm.unordered(0).add([c = destruction_counter(destroyed)] {}));

          tm.unordered(0).submit();
          tm.unordered(0).wait_completion();
          expect(eq(destroyed.load(), 64));
          tm.shutdown();
      };

    "unordered: every task of a batch runs exactly once"_test = [] {
        irt::task_manager tm(mono_tm);
        tm.start();

        constexpr int                n = 1000;
        std::vector<std::atomic_int> hits(n);
        for (auto& h : hits)
            h = 0;

        for (int i = 0; i < n; ++i)
            tm.unordered(0).add(
              [&hits, i] { ++hits[static_cast<std::size_t>(i)]; });
        tm.unordered(0).submit();
        tm.unordered(0).wait_completion();

        int wrong = 0;
        for (auto& h : hits)
            wrong += h.load() != 1;
        expect(eq(wrong, 0));

        expect(eq(tm.unordered(0).tasks_submitted(), irt::u64{ n }));
        expect(eq(tm.unordered(0).tasks_completed(), irt::u64{ n }));

        // Per-worker statistics are up to date when wait_completion returns.
        irt::u64 total = 0;
        for (std::size_t w = 0; w < tm.unordered_worker_size(); ++w)
            total += tm.wunordered_tasks_completed(w);
        expect(eq(total, irt::u64{ n }));
        tm.shutdown();
    };

    "unordered: the workers run in parallel"_test = [] {
        irt::task_manager tm(mono_tm);
        tm.start();

        // Each of the two tasks waits for the other one: sequential execution
        // by a single thread cannot pass.
        std::atomic<int> inside{ 0 };
        std::atomic<int> met{ 0 };

        for (int i = 0; i < 2; ++i)
            tm.unordered(0).add([&] {
                ++inside;
                if (wait_until([&] { return inside.load() == 2; }))
                    ++met;
            });
        tm.unordered(0).submit();
        tm.unordered(0).wait_completion();

        expect(eq(met.load(), 2));
        tm.shutdown();
    };

    "unordered: many small batches"_test = [] {
        irt::task_manager tm(mono_tm);
        tm.start();

        for (int x = 0; x < 100; ++x) {
            std::atomic_int counter_1 = 0;
            std::atomic_int counter_2 = 0;

            for (int i = 0; i < 4; ++i) {
                tm.unordered(0).add([&counter_1] { function_1(counter_1); });
                tm.unordered(0).add([&counter_2] { function_100(counter_2); });
            }
            tm.unordered(0).submit();
            tm.unordered(0).wait_completion();

            expect(eq(counter_1.load(), 4));
            expect(eq(counter_2.load(), 400));
        }
        tm.shutdown();
    };

    // One worker, one task per batch: the worker goes back to sleep between
    // two batches, a lost wake-up blocks the next batch for ever. The driver
    // spins on the list counter (instead of sleeping in wait_completion()) so
    // that the next submit() races with the worker going back to sleep. The
    // worker statistics must be published before the completion.
    "unordered: no lost wake-up, statistics published first"_test = [] {
        auto              opt = irt::task_manager_options{ .list_count   = 1,
                                                           .worker_count = 1 };
        irt::task_manager tm(opt);
        tm.start();

        std::atomic_int counter = 0;
        int             stale   = 0;
        constexpr int   batches = 3000;

        for (int i = 0; i < batches; ++i) {
            tm.unordered(0).add([&counter] { ++counter; });
            tm.unordered(0).submit();
            while (tm.unordered(0).tasks_completed() !=
                   static_cast<irt::u64>(i + 1))
                std::this_thread::yield();
            stale += tm.wunordered_tasks_completed(0) !=
                     static_cast<irt::u64>(i + 1);
        }
        tm.unordered(0).wait_completion();

        expect(eq(counter.load(), batches));
        expect(eq(stale, 0)) << "worker statistics published too late";
        tm.shutdown();
    };

    "unordered: large batches"_test = [] {
        irt::task_manager tm(mono_tm);
        tm.start();

        for (int n = 0; n < 10; ++n) {
            std::atomic_int counter = 0;

            for (int i = 0; i < 100; ++i) {
                tm.unordered(0).add([&counter] { function_1(counter); });
                tm.unordered(0).add([&counter] { function_100(counter); });
            }
            tm.unordered(0).submit();
            tm.unordered(0).wait_completion();
            expect(eq(counter.load(), 101 * 100));
        }
        tm.shutdown();
    };

    "unordered: empty batch and wait_completion without submit"_test = [] {
        irt::task_manager tm(mono_tm);
        tm.start();

        tm.unordered(0).wait_completion();
        tm.unordered(0).submit(); // nothing to run
        tm.unordered(0).wait_completion();
        expect(eq(tm.unordered(0).tasks_submitted(), irt::u64{ 0 }));
        expect(eq(tm.unordered(0).tasks_completed(), irt::u64{ 0 }));

        std::atomic_int counter = 0;
        tm.unordered(0).add([&counter] { ++counter; });
        tm.unordered(0).submit();
        tm.unordered(0).wait_completion();
        expect(eq(counter.load(), 1));
        tm.shutdown();
    };

    "unordered: tasks_completed counts finished tasks only"_test = [] {
        irt::task_manager tm(mono_tm);
        tm.start();

        std::atomic<bool> running{ false };
        std::atomic<bool> release{ false };

        tm.unordered(0).add([&] {
            running = true;
            while (!release.load())
                std::this_thread::yield();
        });
        tm.unordered(0).submit();
        expect(wait_until([&] { return running.load(); }));

        // The task is stolen but not finished.
        expect(eq(tm.unordered(0).tasks_submitted(), irt::u64{ 1 }));
        const auto during = tm.unordered(0).tasks_completed();

        release = true;
        tm.unordered(0).wait_completion();

        expect(eq(during, irt::u64{ 0 }));
        expect(eq(tm.unordered(0).tasks_completed(), irt::u64{ 1 }));
        tm.shutdown();
    };

    "unordered: a task added during a batch is kept for the next one"_test =
      [] {
          irt::task_manager tm(mono_tm);
          tm.start();

          std::atomic<bool> running{ false };
          std::atomic<bool> release{ false };
          std::atomic_int   late = 0;

          tm.unordered(0).add([&] {
              running = true;
              while (!release.load())
                  std::this_thread::yield();
          });
          tm.unordered(0).submit();
          expect(wait_until([&] { return running.load(); }));

          expect(tm.unordered(0).add([&late] { ++late; })); // batch executing

          release = true;
          tm.unordered(0).wait_completion();
          expect(eq(late.load(), 0)) << "must not run in the current batch";

          tm.unordered(0).submit(); // the next batch
          tm.unordered(0).wait_completion();
          expect(eq(late.load(), 1)) << "task lost";

          expect(eq(tm.unordered(0).tasks_submitted(), irt::u64{ 2 }));
          expect(eq(tm.unordered(0).tasks_completed(), irt::u64{ 2 }));
          tm.shutdown();
      };

    "unordered: shutdown wakes wait_completion and abandons the queue"_test =
      [] {
          auto opt = irt::task_manager_options{ .list_count   = 1,
                                                .worker_count = 1 };
          irt::task_manager tm(opt);
          tm.start();

          std::atomic<bool> running{ false };
          std::atomic<bool> release{ false };
          std::atomic<bool> woken{ false };
          std::atomic_int   abandoned = 0;

          tm.unordered(0).add([&] {
              running = true;
              while (!release.load())
                  std::this_thread::yield();
          });
          tm.unordered(0).add([&abandoned] { ++abandoned; }); // never started
          tm.unordered(0).submit();
          expect(wait_until([&] { return running.load(); }));

          std::atomic<bool> entered{ false };
          std::thread       waiter([&] {
              entered = true;
              tm.unordered(0).wait_completion();
              woken = true;
          });
          expect(wait_until([&] { return entered.load(); }));
          std::this_thread::sleep_for(20ms); // let the waiter block (once)
          expect(!woken.load()) << "wait_completion() returned too early";

          tm.unordered(0).shutdown();
          const bool ok = wait_until([&] { return woken.load(); });
          release       = true;
          waiter.join();
          tm.shutdown();

          expect(ok) << "wait_completion() was not woken by shutdown()";
          expect(eq(abandoned.load(), 0));
          expect(!tm.unordered(0).add([] {}));
      };

    // -----------------------------------------------------------------------
    // Task system: manager
    // -----------------------------------------------------------------------

    "manager: number of workers"_test = [] {
        irt::task_manager a(mono_tm);
        expect(eq(a.list_size(), std::size_t{ 1 }));
        expect(eq(a.ordered_worker_size(), std::size_t{ 1 }));
        expect(ge(a.unordered_worker_size(), std::size_t{ 1 }));

        irt::task_manager b(double_tm);
        expect(eq(b.list_size(), std::size_t{ 2 }));
        expect(eq(b.ordered_worker_size(), std::size_t{ 2 }));
        expect(ge(b.unordered_worker_size(), std::size_t{ 1 }));

        irt::task_manager c(
          irt::task_manager_options{ .list_count = 2, .worker_count = 4 });
        expect(eq(c.list_size(), std::size_t{ 2 }));
        expect(eq(c.ordered_worker_size(), std::size_t{ 2 }));
        expect(ge(c.unordered_worker_size(), std::size_t{ 4 }));
    };

    "manager: start and shutdown cycles"_test = [] {
        for (int i = 0; i < 10; ++i) {
            irt::task_manager tm(mono_tm);
            tm.start();
            tm.start(); // idempotent

            std::atomic_int counter = 0;
            tm.ordered(0).add([&counter] { ++counter; });
            tm.unordered(0).add([&counter] { ++counter; });
            tm.unordered(0).submit();
            tm.ordered(0).wait_empty();
            tm.unordered(0).wait_completion();

            expect(eq(counter.load(), 2));
            tm.shutdown();
        }
    };

    "manager: destructor joins the workers"_test = [] {
        std::atomic_int counter = 0;
        {
            irt::task_manager tm(mono_tm);
            tm.start();
            for (int i = 0; i < 50; ++i)
                tm.ordered(0).add([&counter] { ++counter; });
            // no shutdown(): it was a std::terminate (joinable std::thread)
        }
        expect(eq(counter.load(), 50)) << "ordered tasks are drained";
    };

    "manager: shutdown before start does not hang"_test = [] {
        irt::task_manager tm(mono_tm);
        tm.shutdown();
        expect(tm.ordered(0).stopping());
        expect(tm.unordered(0).stopping());
    };

    // -----------------------------------------------------------------------
    // shared_buffer used from the tasks
    // -----------------------------------------------------------------------

    "shared_buffer: readers and a writer in the task manager"_test = [] {
        irt::task_manager tm(double_tm);
        tm.start();

        irt::shared_buffer<irt::small_vector<int, 16>> buffer;
        std::atomic_int                                bad = 0;

        auto read_back = [&buffer, &bad] {
            buffer.read([&bad](const auto& v, auto /*version*/) {
                for (int x : v)
                    if (x != 10)
                        ++bad;
            });
        };

        for (int i = 0; i < 16; ++i) {
            tm.ordered(0).add(read_back);
            tm.ordered(1).add(
              [&buffer] { buffer.write([](auto& v) { v.push_back(10); }); });
            tm.ordered(0).add(read_back);
        }

        tm.ordered(0).wait_empty();
        tm.ordered(1).wait_empty();

        expect(eq(bad.load(), 0));
        const auto [size,
                    version] = buffer.read([](const auto& v, irt::u64 ver) {
            return std::pair{ v.size(), ver };
        });
        expect(eq(size, std::size_t{ 16 }));
        expect(eq(version, irt::u64{ 16 }));
        tm.shutdown();
    };

    // -----------------------------------------------------------------------
    // modeling: the owner thread is the only writer
    // -----------------------------------------------------------------------

    "modeling: the owner writes and reads, the version follows the writes"_test =
      [] {
          irt::modeling mod;
          expect(mod.is_owner_thread());

          const auto v0 = mod.version();
          mod.write([](auto& fs, auto&) noexcept {
              fs.registred_paths.alloc().name = "a";
          });
          expect(eq(mod.version(), v0 + 1));

          // The owner reads inside its write without lock.
          const auto n = mod.write([&](auto&, auto&) noexcept {
              return mod.read([](const auto& fs, const auto&) noexcept {
                  return fs.registred_paths.size();
              });
          });
          expect(eq(n, 1u));
          expect(eq(mod.version(), v0 + 2));
      };

    "modeling: another thread reads, the owner never waits for it"_test = [] {
        irt::modeling mod;
        mod.write([](auto& fs, auto&) noexcept {
            fs.registred_paths.alloc().name = "a";
        });

        std::atomic_bool reading = false;
        std::atomic_bool release = false;
        bool             owner   = true;
        unsigned         size    = 0;

        std::thread reader([&] {
            owner = mod.is_owner_thread();
            size  = mod.read([&](const auto& fs, const auto&) noexcept {
                reading = true;
                while (not release)
                    std::this_thread::yield();
                return fs.registred_paths.size();
            });
        });

        while (not reading)
            std::this_thread::yield();

        const auto v = mod.version();
        expect(not mod.try_write([](auto&, auto&) noexcept {}));
        expect(not mod.try_write([](auto&, auto&) noexcept { return 1; })
                     .has_value());
        expect(eq(mod.version(), v));

        release = true;
        reader.join();

        expect(not owner);
        expect(eq(size, 1u));

        const auto r = mod.try_write([](auto&, auto&) noexcept { return 2; });
        expect(r.has_value() and *r == 2);
        expect(eq(mod.version(), v + 1));
    };

    "modeling: tasks read while the owner writes"_test = [] {
        irt::task_manager tm(double_tm);
        tm.start();

        irt::modeling   mod;
        std::atomic_int bad   = 0;
        constexpr int   count = 64;

        // A write names every registered path alike: a reader that sees two
        // names sees a write in progress.
        mod.write([](auto& fs, auto&) noexcept {
            for (int i = 0; i < 8; ++i)
                fs.registred_paths.alloc().name = "0";
        });

        for (int i = 0; i < count; ++i) {
            tm.ordered(0).add([&] {
                mod.read([&](const auto& fs, const auto&) noexcept {
                    const auto first = fs.registred_paths.begin()->name;
                    for (const auto& reg : fs.registred_paths)
                        if (reg.name.sv() != first.sv())
                            ++bad;
                });
            });

            mod.write([&](auto& fs, auto&) noexcept {
                for (auto& reg : fs.registred_paths)
                    reg.name = (i % 2) ? "1" : "0";
            });
        }

        tm.ordered(0).wait_empty();
        expect(eq(bad.load(), 0));
        tm.shutdown();
    };
}
