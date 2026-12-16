// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/core.hpp>

// The functions of the simulation which dispatch on all the dynamics: defined
// in the header, they were instantiated in each source including core.hpp.

namespace irt {

status simulation::watch(const model_id id) noexcept
{
    auto* mdl = models.try_to_get(id);
    if (not mdl)
        return make_error(simulation_errc::watch_model_error);

    const auto can_tell = dispatch(*mdl, []<typename Dynamics>(Dynamics&) {
        return has_output_port<Dynamics> or
               has_watched_value_function<Dynamics>;
    });

    if (not can_tell)
        return make_error(simulation_errc::watch_model_error);

    const auto index = get_index(id);
    const auto word  = index >> 6;

    if (std::cmp_greater_equal(word, m_watched.size()) and
        not m_watched.resize(word + 1u, u64{ 0 }))
        return make_error(simulation_errc::watched_events_full);

    const auto bit = u64{ 1 } << (index & 63u);
    if ((m_watched[word] & bit) == 0u) {
        m_watched[word] |= bit;
        ++m_watched_count;
    }

    return success();
}

status simulation::make_watched_lambda(model& mdl) noexcept
{
    const auto id = models.get_id(mdl);

    return dispatch(mdl, [&]<typename Dynamics>(Dynamics& dyn) -> status {
        if constexpr (has_lambda_function<Dynamics> and
                      has_output_port<Dynamics>) {
            // A message to an output port without connection is dropped by
            // send_message(): the watched outputs get a port, even after a
            // rewind to a snapshot taken before the watch.
            for (auto& y : dyn.y) {
                if (not output_ports.try_to_get(y)) {
                    if (not output_ports.can_alloc(1) and
                        not output_ports.grow<2, 1>())
                        return make_error(
                          simulation_errc::output_ports_container_full);

                    y = output_ports.get_id(output_ports.alloc());
                }
            }

            const auto first = active_output_ports.size();
            irt_check(dyn.lambda(*this));

            for (auto i = first, e = active_output_ports.size(); i != e; ++i)
                for (i32 p = 0, n = length(dyn.y); p != n; ++p)
                    if (dyn.y[p] == active_output_ports[i])
                        irt_check(push_watched_event(
                          id, p, active_output_messages[i][0]));
        }

        return success();
    });
}

/// The third order polynomials of the inputs, advanced to @a t, summed as in
/// @c abstract_sum.
static message sum_of_inputs(const std::span<const sum_input> inputs,
                             const time                       t) noexcept
{
    message sum{};

    for (const auto& in : inputs) {
        const auto e = time_domain::to_real(t - in.t);

        sum[0] += in.value[0] + in.value[1] * e + in.value[2] * e * e;
        sum[1] += in.value[1] + 2 * in.value[2] * e;
        sum[2] += in.value[2];
    }

    return sum;
}

/// The third order polynomial @a m advanced by @a e.
static message advance_polynomial(const message& m, const real e) noexcept
{
    return { m[0] + m[1] * e + m[2] * e * e, m[1] + 2 * m[2] * e, m[2] };
}

/// The source @a input leaves its sum port: it counts for zero.
static void release_sum_input(simulation& sim, const u32 input) noexcept
{
    auto&      in = sim.sum_inputs[input];
    auto&      sp = sim.sum_ports[in.port];
    const auto t  = sim.current_time();

    if (sp.is_incremental()) {
        const auto previous = advance_polynomial(
          in.value, time_domain::to_real(t - in.t));
        sp.total   = advance_polynomial(sp.total,
                                        time_domain::to_real(t - sp.total_t));
        sp.total_t = t;
        for (int k = 0; k < 3; ++k)
            sp.total[k] -= previous[k];
        ++sp.updates;
    }

    in.value = message{};
    in.t     = t;
}

void simulation::deallocate(model_id id) noexcept
{
    auto* mdl = models.try_to_get(id);
    debug::ensure(mdl);

    unwatch(id);

    unobserve(*mdl);

    dispatch(*mdl, [this]<typename Dynamics>(Dynamics& dyn) {
        if constexpr (has_output_port<Dynamics>)
            for (const auto port : dyn.y)
                for_each_node(port, [this](const node& n) noexcept {
                    if (n.sum != node::no_sum)
                        release_sum_input(*this, n.sum);
                });

        this->do_deallocate<Dynamics>(dyn);
    });

    sched.free(*mdl);
    models.free(*mdl);
}

expected<u32> simulation::alloc_sum_port(const u32 sources) noexcept
{
    const auto first = sum_inputs.size();
    const auto id    = sum_ports.size();

    if (std::cmp_greater(first + sources, node::no_sum) or
        std::cmp_greater_equal(id, node::no_sum))
        return make_error(simulation_errc::connection_container_full);

    if (not sum_inputs.resize(first + sources) or
        not sum_ports.emplace_back(sum_port{
          .first             = static_cast<u32>(first),
          .count             = sources,
          .first_destination = static_cast<u32>(sum_destinations.size()) }))
        return make_error(simulation_errc::connection_container_full);

    for (auto i = first, e = sum_inputs.size(); i != e; ++i)
        sum_inputs[i].port = static_cast<u32>(id);

    return static_cast<u32>(id);
}

status simulation::add_sum_destination(const u32    sum,
                                       const model& dst,
                                       const int    port_dst) noexcept
{
    if (std::cmp_greater_equal(sum, sum_ports.size()))
        return make_error(simulation_errc::connection_incompatible);

    auto& sp = sum_ports[sum];
    if (sp.first_destination + sp.destinations != sum_destinations.size())
        return make_error(simulation_errc::connection_incompatible);

    const auto valid_port = dispatch(
      dst, [&]<typename Dynamics>(const Dynamics& dyn) {
          if constexpr (has_input_port<Dynamics>)
              return 0 <= port_dst and port_dst < length(dyn.x);
          else
              return false;
      });

    if (not valid_port)
        return make_error(simulation_errc::input_port_error);

    if (not sum_destinations.emplace_back(sum_destination{
          .mdl = models.get_id(dst), .port = static_cast<i8>(port_dst) }))
        return make_error(simulation_errc::connection_container_full);

    ++sp.destinations;
    return success();
}

expected<u32> simulation::alloc_sum_port(const model& dst,
                                         const int    port_dst,
                                         const u32    sources) noexcept
{
    auto sum = alloc_sum_port(sources);
    if (not sum)
        return sum.error();

    if (auto ret = add_sum_destination(*sum, dst, port_dst); not ret)
        return ret.error();

    return *sum;
}

status simulation::add_sum_source(model&    src,
                                  const int port_src,
                                  const u32 sum) noexcept
{
    if (std::cmp_greater_equal(sum, sum_ports.size()))
        return make_error(simulation_errc::connection_incompatible);

    auto& sp = sum_ports[sum];
    if (sp.first + sp.count != sum_inputs.size() or
        std::cmp_greater_equal(sum_inputs.size(), node::no_sum))
        return make_error(simulation_errc::connection_container_full);

    if (not sum_inputs.emplace_back(
          sum_input{ .value = message{}, .t = current_time(), .port = sum }))
        return make_error(simulation_errc::connection_container_full);

    const bool was_incremental = sp.is_incremental();
    ++sp.count;

    if (auto ret = connect_sum(src, port_src, sum, sp.count - 1u); not ret) {
        --sp.count;
        sum_inputs.pop_back();
        return ret;
    }

    // The total of an incremental sum starts from the sources.
    if (not was_incremental and sp.is_incremental()) {
        const auto t = current_time();
        sp.total     = sum_of_inputs(
          std::span(sum_inputs.data() + sp.first, sp.count), t);
        sp.total_t = t;
        sp.updates = 0;
    }

    return success();
}

status simulation::connect_sum(model&    src,
                               const int port_src,
                               const u32 sum,
                               const u32 source) noexcept
{
    if (std::cmp_greater_equal(sum, sum_ports.size()) or
        source >= sum_ports[sum].count or sum_ports[sum].destinations == 0)
        return make_error(simulation_errc::connection_incompatible);

    const auto& sp           = sum_ports[sum];
    const auto  destinations = std::span(
      sum_destinations.data() + sp.first_destination, sp.destinations);

    const sum_destination* first = nullptr;
    for (const auto& d : destinations) {
        if (auto* dst = models.try_to_get(d.mdl)) {
            if (not is_ports_compatible(src, port_src, *dst, d.port))
                return make_error(simulation_errc::connection_incompatible);
            if (not first)
                first = &d;
        }
    }

    // The node names a destination for the readers of the connections; the
    // delivery only uses its sum input.
    const auto dst_mdl  = first ? first->mdl : undefined<model_id>();
    const auto dst_port = first ? first->port : i8{ 0 };

    return dispatch(src, [&]<typename Dynamics>(Dynamics& dyn) -> status {
        if constexpr (has_output_port<Dynamics>) {
            if (port_src < 0 or port_src >= length(dyn.y))
                return make_error(simulation_errc::connection_incompatible);

            return connect(dyn.y[port_src],
                           node(dst_mdl, dst_port, sp.first + source));
        }

        return make_error(simulation_errc::connection_incompatible);
    });
}

status simulation::connect(model&       src,
                           int          port_src,
                           const model& dst,
                           int          port_dst) noexcept
{
    if (not is_ports_compatible(src, port_src, dst, port_dst))
        return make_error(simulation_errc::connection_incompatible);

    if (not can_connect(src, port_src, dst, port_dst))
        return make_error(simulation_errc::connection_already_exists);

    auto ret = dispatch(dst, [&]<typename Dynamics>(Dynamics& dyn) -> status {
        if constexpr (has_input_port<Dynamics>) {
            if (0 <= port_dst and port_dst < length(dyn.x))
                return success();

            return make_error(simulation_errc::input_port_error);
        }

        irt::unreachable();
    });

    if (ret.has_error())
        return ret.error();

    return dispatch(src, [&]<typename Dynamics>(Dynamics& dyn) -> status {
        if constexpr (has_output_port<Dynamics>) {
            return connect(dyn.y[port_src], get_id(dst), port_dst);
        }

        irt::unreachable();
    });
}

bool simulation::can_connect(const model& src,
                             int          port_src,
                             const model& dst,
                             int          port_dst) const noexcept
{
    return dispatch(src, [&]<typename Dynamics>(Dynamics& dyn) -> bool {
        if constexpr (has_output_port<Dynamics>) {
            if (const auto* y = output_ports.try_to_get(dyn.y[port_src])) {
                for (const auto& elem : y->connections)
                    if (elem.model == get_id(dst) and
                        elem.port_index == port_dst)
                        return false;

                for (const auto* block = nodes.try_to_get(y->next); block;
                     block             = nodes.try_to_get(block->next)) {

                    for (const auto& elem : block->nodes)
                        if (elem.model == get_id(dst) and
                            elem.port_index == port_dst)
                            return false;
                }
            }
        }

        return true;
    });
}

void simulation::disconnect(model& src,
                            int    port_src,
                            model& dst,
                            int    port_dst) noexcept
{
    const auto dst_id = models.get_id(dst);

    // A node of a sum port reaches all the destinations of the sum port.
    const auto matches = [&](const node& n) noexcept {
        if (n.sum == node::no_sum)
            return n.model == dst_id and n.port_index == port_dst;

        const auto& sp = sum_ports[sum_inputs[n.sum].port];
        return std::ranges::any_of(
          std::span(sum_destinations.data() + sp.first_destination,
                    sp.destinations),
          [&](const sum_destination& d) noexcept {
              return d.mdl == dst_id and d.port == port_dst;
          });
    };

    const auto release = [&](const node& n) noexcept {
        if (n.sum != node::no_sum)
            release_sum_input(*this, n.sum);
    };

    dispatch(src, [&]<typename Dynamics>(Dynamics& dyn) noexcept {
        if constexpr (has_output_port<Dynamics>) {
            if (auto* y = output_ports.try_to_get(dyn.y[port_src])) {
                for (auto it = y->connections.begin();
                     it != y->connections.end();) {
                    if (matches(*it)) {
                        release(*it);
                        y->connections.swap_pop_back(it);
                        return;
                    } else {
                        ++it;
                    }
                }

                block_node* prev = nullptr;

                for (auto* block = nodes.try_to_get(y->next); block;
                     block       = nodes.try_to_get(block->next)) {

                    auto connection_deleted = false;
                    for (auto it = block->nodes.begin();
                         it != block->nodes.end();) {
                        if (matches(*it)) {
                            release(*it);
                            block->nodes.swap_pop_back(it);
                            connection_deleted = true;
                            break;
                        } else {
                            ++it;
                        }
                    }

                    if (connection_deleted and block->nodes.empty()) {
                        if (prev != nullptr) {
                            prev->next = block->next;
                            nodes.free(*block);
                            block = prev;
                        } else {
                            if (auto* next_block = nodes.try_to_get(
                                  block->next)) {
                                block->nodes = next_block->nodes;
                                block->next  = next_block->next;
                                nodes.free(*next_block);
                            } else {
                                nodes.free(*block);
                                y->next = undefined<block_node_id>();
                                break;
                            }
                        }
                    } else {
                        prev = block;
                    }
                }
            }
        }
    });
}

status simulation::initialize() noexcept
{
    last_valid_t = limits.begin();
    t            = limits.begin();

    clean();

    for (auto& in : sum_inputs) {
        in.value = message{};
        in.t     = limits.begin();
    }

    for (auto& sp : sum_ports) {
        sp.total   = message{};
        sp.total_t = limits.begin();
        sp.updates = 0;
        sp.active  = false;
    }

    // The tables keep their identifiers, the content of the sources can be
    // different.
    for (auto& table : tables)
        table.loaded = false;

    for (auto& mdl : models)
        irt_check(make_initialize(mdl, t));

    for (auto& obs : observers) {
        obs.reset();
        observers.get<resampler>(observers.get_id(obs)).reset();

        if (auto* mdl = models.try_to_get(obs.model())) {
            dispatch(*mdl, [&]<typename Dynamics>(Dynamics& dyn) {
                if constexpr (has_observation_function<Dynamics>) {
                    obs.observe(dyn.observation(t, t - mdl->tl));
                }
            });
        } else {
            observers.free(observers.get_id(obs));
        }
    }

    return success();
}

static status read_table(external_source& srcs,
                         lookup_table&    table,
                         const i32        points) noexcept
{
    source      src;
    source_data data;
    src.reset(table.content);

    if (src.type == source_type::random)
        return make_error(simulation_errc::table_content_error);

    const auto bind = [&]() noexcept -> status {
        switch (src.type) {
        case source_type::constant:
            if (auto* s = srcs.constant_sources.try_to_get(src.id.constant_id))
                return s->init(src, data);
            return make_error(
              simulation_errc::external_source_constant_unknown);

        case source_type::binary_file:
            if (auto* s = srcs.binary_file_sources.try_to_get(
                  src.id.binary_file_id))
                return s->init(src, data);
            return make_error(
              simulation_errc::external_source_binary_file_unknown);

        case source_type::text_file:
            if (auto* s = srcs.text_file_sources.try_to_get(
                  src.id.text_file_id))
                return s->init(src, data);
            return make_error(
              simulation_errc::external_source_text_file_unknown);

        case source_type::random:
            break;
        }

        return make_error(simulation_errc::table_content_error);
    };

    irt_check(bind());

    // The source is not finalized: a text file stays refused to the models
    // which would start to read it after the points.
    for (i32 i = 0; i != 2 * points; ++i) {
        if (src.is_empty() and srcs.update_source(src, data).has_error())
            return make_error(simulation_errc::table_content_error);

        const auto value = src.next();
        if (not std::isfinite(value))
            return make_error(simulation_errc::table_content_error);

        (i % 2 == 0 ? table.xs : table.ys)[i / 2] = value;
    }

    for (i32 i = 1; i != points; ++i)
        if (not(table.xs[i - 1] < table.xs[i]))
            return make_error(simulation_errc::table_content_error);

    return success();
}

expected<lookup_table_id> simulation::load_table(const i64 content,
                                                 const i32 points) noexcept
{
    if (points < 2 or points > lookup_table::max_points)
        return make_error(simulation_errc::table_content_error);

    lookup_table* table = nullptr;
    for (auto& t : tables)
        if (t.content == content and t.xs.ssize() == points)
            table = &t;

    if (not table) {
        if (not tables.can_alloc(1) and not tables.grow<2, 1>())
            return make_error(simulation_errc::memory_error);

        table          = &tables.alloc();
        table->content = content;

        if (not table->xs.resize(points) or not table->ys.resize(points)) {
            tables.free(*table);
            return make_error(simulation_errc::memory_error);
        }
    }

    if (not table->loaded) {
        if (auto ret = read_table(srcs, *table, points); not ret) {
            tables.free(*table);
            return ret.error();
        }

        table->loaded = true;
    }

    return tables.get_id(*table);
}

status simulation::make_initialize(model& mdl, time t) noexcept
{
    return dispatch(
      mdl, [this, &mdl, t]<typename Dynamics>(Dynamics& dyn) -> status {
          return this->make_initialize(mdl, dyn, t);
      });
}

status simulation::make_transition(model&              mdl,
                                   const dynamics_type type,
                                   time                t) noexcept
{
    return dispatch(mdl, type,
                    [this, &mdl, t]<typename Dynamics>(Dynamics& dyn) {
                        return this->make_transition(mdl, dyn, t);
                    });
}

status simulation::make_transition(model& mdl, time t) noexcept
{
    return dispatch(mdl, [this, &mdl, t]<typename Dynamics>(Dynamics& dyn) {
        return this->make_transition(mdl, dyn, t);
    });
}

status simulation::make_lambda(model& mdl, const model_id id) noexcept
{
    if (m_watched_count > 0 and is_watched_index(get_index(id)))
        return make_watched_lambda(mdl);

    const auto type = model_store::dynamics_of(id);
    return dispatch(mdl, type,
                    [this]<typename Dynamics>(Dynamics& dyn) -> status {
                        if constexpr (has_lambda_function<Dynamics> and
                                      has_output_port<Dynamics>)
                            return dyn.lambda(*this);
                        else
                            return success();
                    });
}

status simulation::finalize() noexcept
{
    debug::ensure(time_domain::is_finite(t.load()));

    for (auto& mdl : models) {
        observer* obs = nullptr;
        if (is_defined(mdl.obs_id))
            obs = observers.try_to_get(mdl.obs_id);

        auto ret = dispatch(mdl, [&]<typename Dynamics>(Dynamics& dyn) {
            return this->make_finalize(dyn, obs, t);
        });

        irt_check(ret);
    }

    return success();
}

status simulation::run() noexcept
{
    debug::ensure(time_domain::is_finite(t.load()));

    immediate_models.clear();
    transitions.clear();
    immediate_observers.clear();

    last_valid_t = t;
    t            = next_time();

    if (limits.expired(t)) {
        t = limits.end();
        return success();
    }

    for (const auto id : zero_ta_models)
        immediate_models.emplace_back(id);
    zero_ta_models.clear();

    if (not sched.empty() and sched.tn() == t)
        sched.pop(immediate_models);

    if (immediate_models.empty())
        return success();

    // A step of Parallel DEVS: the outputs of all the imminent models, the
    // routing of the messages, then one transition for each imminent or
    // receiving model with its bag.
    active_output_ports.clear();
    active_output_messages.clear();
    for (const auto id : immediate_models) {
        if (auto* mdl = models.try_to_get(id); mdl) {
            if (not transitions.push(model_store::dynamics_of(id), id))
                return make_error(simulation_errc::emitting_output_ports_full);
            irt_check(make_lambda(*mdl, id));
        }
    }

    // First, we compute the input_port::capacity and record the input port of
    // each message. A receiver still in the scheduler is not imminent: it
    // leaves the scheduler to make its transition in this step.
    deliveries.clear();
    bool full = false;

    const auto deliver = [&](model& mdl, const model_id mdl_id, const int port,
                             const u32 msg) noexcept {
        const auto type = model_store::dynamics_of(mdl_id);
        dispatch(mdl, type, [&]<typename Dynamics>(Dynamics& dyn) {
            if constexpr (has_input_port<Dynamics>) {
                auto& x = dyn.x[port];

                // The ports of a model are reset by its transition: the first
                // message of the step for a model not imminent. An imminent
                // model has tn equal to t. The receiver stays in the
                // scheduler: the pop of this step is done and make_transition
                // moves its node only once.
                if (x.capacity == 0 and mdl.tn != t and
                    std::ranges::all_of(
                      dyn.x, [](const auto& p) { return p.capacity == 0; })) {
                    debug::ensure(mdl.handle != invalid_heap_handle);

                    if (not transitions.push(type, mdl_id))
                        full = true;
                }

                x.capacity += 1u;
                x.position = 0u;
                x.size     = 0u;

                // Written field by field: a temporary delivery written in two
                // stores then copied by one 16 bytes load defeats the store
                // forwarding of the processor.
                if (auto* d = deliveries.emplace_back(); d) {
                    d->port    = &x;
                    d->message = msg;
                } else {
                    full = true;
                }
            }
        });
    };

    const auto receive_sum_input = [&](const u32      input,
                                       const message& msg) noexcept {
        auto& in = sum_inputs[input];
        auto& sp = sum_ports[in.port];

        if (sp.is_incremental()) {
            const auto previous = advance_polynomial(
              in.value, time_domain::to_real(t - in.t));
            sp.total   = advance_polynomial(sp.total,
                                            time_domain::to_real(t - sp.total_t));
            sp.total_t = t;
            for (int k = 0; k < 3; ++k)
                sp.total[k] += msg[k] - previous[k];
            ++sp.updates;
        }

        in.value = msg;
        in.t     = t;

        if (not sp.active) {
            sp.active = true;
            if (not active_sum_ports.emplace_back(in.port))
                full = true;
        }
    };

    for (u32 i = 0, e = static_cast<u32>(active_output_ports.size()); i != e;
         ++i) {
        auto* y = output_ports.try_to_get(active_output_ports[i]);
        if (not y)
            continue;

        y->for_each(models, nodes, [&](model* mdl, const node& n) {
            if (mdl)
                deliver(*mdl, n.model, n.port_index, i);
            else
                receive_sum_input(n.sum, active_output_messages[i]);
        });
    }

    // The sums are computed once all the messages of the step are received.
    for (const auto p : active_sum_ports) {
        auto& sp  = sum_ports[p];
        sp.active = false;

        const auto inputs = std::span(sum_inputs.data() + sp.first, sp.count);
        if (sp.is_incremental() and sp.updates >= sp.count) {
            sp.total   = sum_of_inputs(inputs, t);
            sp.updates = 0;
        }

        if (not active_output_messages.emplace_back(
              sp.is_incremental() ? sp.total : sum_of_inputs(inputs, t))) {
            full = true;
            continue;
        }

        const auto msg = static_cast<u32>(active_output_messages.size() - 1);
        for (const auto& d : std::span(
               sum_destinations.data() + sp.first_destination, sp.destinations))
            if (auto* dst = models.try_to_get(d.mdl))
                deliver(*dst, d.mdl, d.port, msg);
    }
    active_sum_ports.clear();

    if (full)
        return make_error(simulation_errc::emitting_output_ports_full);

    // Then, we copy the @c active_output_messages on the @c message_buffer
    // according to the @c input_port::capacity: the messages of a port follow
    // each other.
    message_buffer.resize(deliveries.size());
    u32 global_position = 0;

    for (const auto& d : deliveries) {
        auto& x = *d.port;

        if (x.size == 0) {
            x.position = global_position;
            global_position += x.capacity;
        }

        message_buffer[x.position + x.size] = active_output_messages[d.message];
        ++x.size;

        if (x.size == x.capacity)
            detail::sort_bag(
              std::span(message_buffer.data() + x.position, x.size));
    }

    for (const auto type : transitions.types())
        for (const auto id : transitions.models(type))
            irt_check(make_transition(models.get(id), type, t));

    return success();
}

model& simulation::clone(const model& mdl) noexcept
{
    fatal::ensure(models.can_alloc(1));

    auto& new_mdl  = models.alloc(mdl.type);
    new_mdl.handle = invalid_heap_handle;

    dispatch(new_mdl, [&]<typename Dynamics>(Dynamics&) -> void {
        auto& dyn = construct_dyn<Dynamics>(new_mdl, get_dyn<Dynamics>(mdl));

        parameters[models.get_id(new_mdl)] = parameters[models.get_id(mdl)];

        if constexpr (has_input_port<Dynamics>)
            for (int i = 0, e = length(dyn.x); i != e; ++i)
                dyn.x[i].reset();

        if constexpr (has_output_port<Dynamics>)
            for (int i = 0, e = length(dyn.y); i != e; ++i)
                dyn.y[i] = undefined<output_port_id>();
    });

    return new_mdl;
}

model& simulation::alloc(dynamics_type type) noexcept
{
    fatal::ensure(models.can_alloc(1));

    auto& mdl  = models.alloc(type);
    mdl.handle = invalid_heap_handle;

    dispatch(mdl, [&]<typename Dynamics>(Dynamics&) -> void {
        auto& dyn = construct_dyn<Dynamics>(mdl);

        if constexpr (has_input_port<Dynamics>)
            for (int i = 0, e = length(dyn.x); i != e; ++i)
                dyn.x[i].reset();

        if constexpr (has_output_port<Dynamics>)
            for (int i = 0, e = length(dyn.y); i != e; ++i)
                dyn.y[i] = undefined<output_port_id>();

        if constexpr (std::is_same_v<Dynamics, hsm_wrapper>) {
            dyn.id = undefined<hsm_id>();
        }
    });

    return mdl;
}

} // namespace irt
