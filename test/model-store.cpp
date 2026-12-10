// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/core.hpp>

#include "utils.hpp"

#include <memory>

#include <boost/ut.hpp>

static irt::model& alloc_integrator(irt::model_store& store, const double X)
{
    auto& mdl = store.alloc(irt::dynamics_type::qss1_integrator);
    auto& dyn = irt::get_dyn<irt::qss1_integrator>(mdl);
    std::construct_at(&dyn);
    dyn.X = X;
    return mdl;
}

static double value_of(const irt::model& mdl)
{
    return irt::get_dyn<irt::qss1_integrator>(mdl).X;
}

int main()
{
    using namespace boost::ut;
    using irt::model_store;

    "model_store: the identifier gives the type, the place and the index"_test =
      [] {
          model_store store(16);
          auto&       a    = alloc_integrator(store, 1.0);
          auto&       b    = store.alloc(irt::dynamics_type::constant);
          auto&       c    = alloc_integrator(store, 2.0);
          const auto  a_id = store.get_id(a);
          const auto  b_id = store.get_id(b);
          const auto  c_id = store.get_id(c);

          expect(model_store::dynamics_of(a_id) ==
                 irt::dynamics_type::qss1_integrator);
          expect(model_store::dynamics_of(b_id) ==
                 irt::dynamics_type::constant);
          expect(eq(model_store::place_of(a_id), 0u));
          expect(eq(model_store::place_of(b_id), 0u));
          expect(eq(model_store::place_of(c_id), 1u));
          expect(eq(irt::get_index(a_id), 0u));
          expect(eq(irt::get_index(b_id), 1u));
          expect(eq(irt::get_index(c_id), 2u));
          expect(&store.get(c_id) == &c);
          expect(b.type == irt::dynamics_type::constant);
      };

    "model_store: a model keeps its address when the blocks grow"_test = [] {
        constexpr int n = 5000;

        model_store store(n);
        auto*       first    = &alloc_integrator(store, -1.0);
        const auto  first_id = store.get_id(*first);

        for (int i = 1; i < n; ++i)
            (void)alloc_integrator(store, static_cast<double>(i));

        expect(eq(store.ssize(), n));
        expect(store.try_to_get(first_id) == first);
        expect(eq(value_of(*first), -1.0));

        int count = 0;
        for (const auto& mdl : store) {
            expect(eq(irt::get_index(store.get_id(mdl)),
                      static_cast<irt::u32>(count)));
            ++count;
        }
        expect(eq(count, n));
    };

    "model_store: a freed identifier does not give the next model"_test = [] {
        model_store store(4);
        const auto  old_id = store.get_id(alloc_integrator(store, 1.0));
        store.free(old_id);

        expect(store.try_to_get(old_id) == nullptr);
        expect(store.empty());

        auto&      mdl    = alloc_integrator(store, 2.0);
        const auto new_id = store.get_id(mdl);

        expect(
          eq(model_store::place_of(new_id), model_store::place_of(old_id)));
        expect(eq(irt::get_index(new_id), irt::get_index(old_id)));
        expect(new_id != old_id);
        expect(store.try_to_get(old_id) == nullptr);
        expect(store.try_to_get(new_id) == &mdl);
    };

    "model_store: the generation wraps after 16 frees"_test = [] {
        model_store store(4);
        const auto  first = store.get_id(alloc_integrator(store, 1.0));
        auto        id    = first;

        for (int i = 0; i < 16; ++i) {
            store.free(id);
            id = store.get_id(alloc_integrator(store, 1.0));
            expect((id == first) == (i == 15));
        }
    };

    "model_store: the copy and the move keep the models"_test = [] {
        model_store store(8);
        const auto  a = store.get_id(alloc_integrator(store, 1.0));
        const auto  b = store.get_id(alloc_integrator(store, 2.0));
        store.free(a);
        const auto c = store.get_id(alloc_integrator(store, 3.0));

        model_store copy = store;
        expect(eq(copy.ssize(), 2));
        expect(copy.try_to_get(a) == nullptr);
        expect(eq(value_of(copy.get(b)), 2.0));
        expect(eq(value_of(copy.get(c)), 3.0));
        expect(&copy.get(b) != &store.get(b));

        model_store moved = std::move(copy);
        expect(copy.empty());
        expect(copy.try_to_get(b) == nullptr);
        expect(eq(value_of(moved.get(b)), 2.0));
        expect(eq(value_of(moved.get(c)), 3.0));
    };

    "model_store: the capacity is bounded by the dense index"_test = [] {
        model_store store;
        expect(not store.reserve(model_store::max_dense + 1u));
        expect(store.reserve(16));
        expect(store.can_alloc(16));
        expect(not store.can_alloc(17));
    };
}
