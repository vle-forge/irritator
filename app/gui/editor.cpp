// Copyright (c) 2020 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "editor.hpp"
#include "application.hpp"
#include "internal.hpp"

#include <utility>

namespace irt {

template<typename ExternalSourceType>
static bool show_parameter(qss_log_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(qss_exp_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(qss_sin_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(qss_cos_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(qss_compare_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    const auto b1 = ImGui::InputReal("a < b", &p.reals[qss_compare_tag::equal]);
    const auto b2 =
      ImGui::InputReal("not a < b", &p.reals[qss_compare_tag::not_equal]);

    return b1 or b2;
}

template<typename ExternalSourceType>
static bool show_parameter(counter_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    const auto type_i = p.integers[counter_tag::i_obs_type];
    const auto type =
      0 <= type_i and type_i < std::ssize(counter::observation_type_names)
        ? enum_cast<counter::observation_type>(type_i)
        : counter::observation_type::event_number;

    auto             idx = static_cast<int>(type);
    small_string<64> combo_label(counter::observation_type_names[idx]);
    auto             up = false;

    if (ImGui::BeginCombo("obs. type", combo_label.c_str())) {
        for (sz i = 0; i < std::size(counter::observation_type_names); ++i) {
            const bool is_selected = (idx == static_cast<int>(i));

            combo_label = counter::observation_type_names[i];
            if (ImGui::Selectable(combo_label.c_str(), is_selected)) {
                idx                                 = static_cast<int>(i);
                p.integers[counter_tag::i_obs_type] = idx;
                up                                  = true;
            }

            if (is_selected)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }

    return up;
}

template<typename Tag>
static bool show_priority_parameter(parameter& p) noexcept
{
    auto up = false;

    for (std::size_t port = 0; port < std::size(Tag::x_names); ++port) {
        const auto type_i = p.integers[port];
        const auto type   = 0 <= type_i and
                              type_i < std::ssize(priority_selection_names)
                              ? enum_cast<priority_selection>(type_i)
                              : priority_selection::maximum;

        small_string<64> combo_label(priority_selection_names[ordinal(type)]);
        small_string<16> port_label(Tag::x_names[port]);

        if (ImGui::BeginCombo(port_label.c_str(), combo_label.c_str())) {
            for (sz i = 0; i < std::size(priority_selection_names); ++i) {
                const bool is_selected = ordinal(type) == i;

                combo_label = priority_selection_names[i];
                if (ImGui::Selectable(combo_label.c_str(), is_selected)) {
                    p.integers[port] = static_cast<i64>(i);
                    up               = true;
                }

                if (is_selected)
                    ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
    }

    return up;
}

template<typename ExternalSourceType>
static bool show_parameter(qss_priority_2_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    return show_priority_parameter<qss_priority_2_tag>(p);
}

template<typename ExternalSourceType>
static bool show_parameter(qss_priority_3_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    return show_priority_parameter<qss_priority_3_tag>(p);
}

template<typename ExternalSourceType>
static bool show_parameter(qss_priority_4_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    return show_priority_parameter<qss_priority_4_tag>(p);
}

template<typename ExternalSourceType>
static bool show_parameter(qss_integrator_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    const auto b1 = ImGui::InputReal("value", &p.reals[qss_integrator_tag::X]);
    const auto b2 = ImGui::InputReal("dQ", &p.reals[qss_integrator_tag::dQ]);

    return b1 or b2;
}

template<typename ExternalSourceType>
static bool show_parameter(qss_multiplier_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(qss_sum_2_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(qss_sum_3_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(qss_sum_4_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(qss_wsum_2_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    const auto b1 =
      ImGui::InputReal("coeff-0", &p.reals[qss_wsum_2_tag::coeff1]);
    const auto b2 =
      ImGui::InputReal("coeff-1", &p.reals[qss_wsum_2_tag::coeff2]);

    return b1 or b2;
}

template<typename ExternalSourceType>
static bool show_parameter(qss_wsum_3_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    const auto b1 =
      ImGui::InputReal("coeff-0", &p.reals[qss_wsum_3_tag::coeff1]);
    const auto b2 =
      ImGui::InputReal("coeff-1", &p.reals[qss_wsum_3_tag::coeff2]);
    const auto b3 =
      ImGui::InputReal("coeff-2", &p.reals[qss_wsum_3_tag::coeff3]);

    return b1 or b2 or b3;
}

template<typename ExternalSourceType>
static bool show_parameter(qss_wsum_4_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    const auto b1 =
      ImGui::InputReal("coeff-0", &p.reals[qss_wsum_4_tag::coeff1]);
    const auto b2 =
      ImGui::InputReal("coeff-1", &p.reals[qss_wsum_4_tag::coeff2]);
    const auto b3 =
      ImGui::InputReal("coeff-2", &p.reals[qss_wsum_4_tag::coeff3]);
    const auto b4 =
      ImGui::InputReal("coeff-3", &p.reals[qss_wsum_4_tag::coeff4]);

    return b1 or b2 or b3 or b4;
}

static bool show_fifo_parameter(parameter& p) noexcept
{
    auto up = false;

    const auto overflow_i = p.integers[queue_tag::i_overflow];
    const auto overflow   = 0 <= overflow_i and
                              overflow_i < std::ssize(fifo_overflow_names)
                              ? enum_cast<fifo_overflow>(overflow_i)
                              : fifo_overflow::grow;

    small_string<32> label(fifo_overflow_names[ordinal(overflow)]);
    if (ImGui::BeginCombo("overflow", label.c_str())) {
        for (sz i = 0; i < std::size(fifo_overflow_names); ++i) {
            const bool is_selected = ordinal(overflow) == i;

            label = fifo_overflow_names[i];
            if (ImGui::Selectable(label.c_str(), is_selected)) {
                p.integers[queue_tag::i_overflow] = static_cast<i64>(i);
                up                                = true;
            }

            if (is_selected)
                ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }

    auto capacity = p.integers[queue_tag::i_capacity];
    if (ImGui::InputScalar("capacity", ImGuiDataType_S64, &capacity) and
        0 < capacity and capacity < std::numeric_limits<i32>::max()) {
        p.integers[queue_tag::i_capacity] = capacity;
        up                                = true;
    }
    ImGui::SetItemTooltip("The initial number of messages with the grow "
                          "overflow, the maximal number otherwise.");

    return up;
}

template<typename ExternalSourceType>
static bool show_parameter(queue_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    auto value = p.reals[0];

    auto up = false;
    if (ImGui::InputReal("delay", &value)) {
        if (not std::isnormal(value) or not std::signbit(value)) {
            p.reals[queue_tag::sigma] = value;
            up                        = true;
        }
    }

    const auto fifo = show_fifo_parameter(p);

    return up or fifo;
}

template<typename ExternalSourceType>
static bool show_parameter(dynamic_queue_tag,
                           application& /*app*/,
                           ExternalSourceType& srcs,
                           parameter&          p) noexcept
{
    const auto src = show_external_sources_combo(
      "Time", srcs, p.integers[dynamic_queue_tag::source_ta]);
    const auto fifo = show_fifo_parameter(p);

    return src or fifo;
}

template<typename ExternalSourceType>
static bool show_parameter(priority_queue_tag,
                           application& /*app*/,
                           ExternalSourceType& srcs,
                           parameter&          p) noexcept
{
    const auto src = show_external_sources_combo(
      "Time", srcs, p.integers[priority_queue_tag::source_ta]);
    const auto fifo = show_fifo_parameter(p);

    return src or fifo;
}

template<typename ExternalSourceType>
static bool show_parameter(single_server_queue_tag,
                           application& /*app*/,
                           ExternalSourceType& srcs,
                           parameter&          p) noexcept
{
    const auto src = show_external_sources_combo(
      "Service", srcs, p.integers[single_server_queue_tag::source_ta]);

    auto       rate    = p.reals[single_server_queue_tag::rate];
    const auto rate_up = ImGui::InputReal("rate", &rate) and
                         std::isfinite(rate) and rate > 0;
    if (rate_up)
        p.reals[single_server_queue_tag::rate] = rate;

    const auto fifo = show_fifo_parameter(p);

    return src or rate_up or fifo;
}

template<typename ExternalSourceType>
static bool show_parameter(generator_tag,
                           application& /*app*/,
                           ExternalSourceType& srcs,
                           parameter&          p) noexcept
{
    static const char* items[] = { "source", "external events" };

    auto flags =
      bitflags<generator::option>(p.integers[generator_tag::i_options]);
    auto is_changed = false;

    auto combo_ta    = flags[generator::option::ta_use_source] ? 0 : 1;
    auto combo_value = flags[generator::option::value_use_source] ? 0 : 1;

    {
        auto ret = ImGui::Combo("ta", &combo_ta, items, length(items));
        ImGui::SameLine();
        HelpMarker(
          "`Source` means you need to setup external source like random "
          "number, input file etc. In `external events`, the value comes "
          "from the input ports.");

        if (ret) {
            flags.set(generator::option::ta_use_source, combo_ta == 0);
            is_changed = true;
        }
    }

    {
        auto ret = ImGui::Combo("value", &combo_value, items, length(items));
        ImGui::SameLine();
        HelpMarker(
          "`Source` means you need to setup external source like random "
          "number, input file etc. In `external events`, the value comes "
          "from the input port.");

        if (ret) {
            flags.set(generator::option::value_use_source, combo_value == 0);
            is_changed = true;
        }
    }

    if (is_changed)
        p.integers[generator_tag::i_options] = flags.to_unsigned();

    if (flags[generator::option::ta_use_source]) {
        ImGui::PushID(ordinal(generator::option::ta_use_source));

        if (show_external_sources_combo(
              "Time", srcs, p.integers[generator_tag::source_ta]))
            is_changed = true;

        ImGui::SameLine();
        HelpMarker(
          "Unchecked, the generator stops to send data if the source are "
          "empty or undefined. Checked, the simulation will stop.");

        auto scaled = flags[generator::option::ta_source_scaled];
        if (ImGui::Checkbox("scale by ta", &scaled)) {
            flags.set(generator::option::ta_source_scaled, scaled);
            p.integers[generator_tag::i_options] = flags.to_unsigned();
            is_changed                           = true;
        }

        if (scaled and ImGui::InputReal("ta", &p.reals[generator_tag::sigma]))
            is_changed = true;

        ImGui::PopID();
    } else {
        if (ImGui::InputReal("Default ta", &p.reals[generator_tag::sigma]))
            is_changed = true;
    }

    if (flags[generator::option::value_use_source]) {
        ImGui::PushID(ordinal(generator::option::value_use_source));

        if (show_external_sources_combo(
              "Value", srcs, p.integers[generator_tag::source_value]))
            is_changed = true;

        ImGui::PopID();
    } else {
        if (ImGui::InputReal("Default value", &p.reals[generator_tag::value]))
            is_changed = true;
    }

    return is_changed;
}

template<typename ExternalSourceType>
static bool show_parameter(constant_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    static const char* type_names[] = { "constant",
                                        "incoming component all",
                                        "outcoming component all",
                                        "incoming component n",
                                        "outcoming component n" };

    bool is_changed = false;
    debug::ensure(
      std::cmp_equal(std::size(type_names), constant::init_type_count));

    if (ImGui::InputReal("value", &p.reals[constant_tag::value]))
        is_changed = true;

    if (ImGui::InputReal("offset", &p.reals[constant_tag::offset]))
        is_changed = true;

    debug::ensure(std::cmp_less_equal(0, p.integers[constant_tag::i_type]) &&
                  std::cmp_less(p.integers[constant_tag::i_type],
                                constant::init_type_count));

    int i = static_cast<int>(p.integers[constant_tag::i_type]);
    if (ImGui::Combo("type", &i, type_names, length(type_names))) {
        p.integers[constant_tag::i_type] = i;
        is_changed                       = true;
    }

    return is_changed;
}

static const char* get_selected_input_name(const component& c, const port_id p)
{
    return c.x.exists(p) ? c.x.get<port_str>(p).c_str() : "-";
}

static const char* get_selected_output_name(const component& c, const port_id p)
{
    return c.y.exists(p) ? c.y.get<port_str>(p).c_str() : "-";
}

bool show_extented_constant_parameter(const component_access& ids,
                                      const component_id      id,
                                      parameter&              p) noexcept
{
    int ret = false;

    if (ids.exists(id)) {
        const auto& c    = ids.components[id];
        const auto  type = enum_cast<constant::init_type>(p.integers[0]);
        const auto  port = enum_cast<port_id>(p.integers[1]);

        if (type == constant::init_type::incoming_component_n) {
            const auto selected      = c.x.exists(port);
            const auto selected_name = get_selected_input_name(c, port);

            if (ImGui::BeginCombo("input port", selected_name)) {
                if (ImGui::Selectable("-", not selected)) {
                    p.integers[1] = 0;
                    ++ret;
                }

                c.x.template for_each<port_str>(
                  [&](const auto id, const auto& name) {
                      if (ImGui::Selectable(name.c_str(),
                                            p.integers[1] == ordinal(id))) {
                          p.integers[1] = ordinal(id);
                          ++ret;
                      }
                  });

                ImGui::EndCombo();
            }
        } else if (type == constant::init_type::outcoming_component_n) {
            const auto selected      = c.y.exists(port);
            const auto selected_name = get_selected_output_name(c, port);

            if (ImGui::BeginCombo("output port", selected_name)) {
                if (ImGui::Selectable("-", not selected)) {
                    p.integers[1] = 0;
                    ++ret;
                }

                c.y.template for_each<port_str>(
                  [&](const auto id, const auto& name) {
                      if (ImGui::Selectable(name.c_str(),
                                            p.integers[1] == ordinal(id))) {
                          p.integers[1] = ordinal(id);
                          ++ret;
                      }
                  });

                ImGui::EndCombo();
            }
        }
    }

    return ret;
}

template<typename ExternalSourceType>
static bool show_parameter(qss_inverse_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(qss_max_hold_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(qss_min_hold_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(qss_cross_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    const auto b1 = ImGui::InputReal("threshold", &p.reals[0]);
    const auto b2 = ImGui::InputReal("up", &p.reals[1]);
    const auto b3 = ImGui::InputReal("bottom", &p.reals[2]);

    return b1 or b2 or b3;
}

template<typename ExternalSourceType>
static bool show_parameter(qss_flipflop_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(qss_power_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    return ImGui::InputReal("n", &p.reals[qss_power_tag::exponent]);
}

template<typename ExternalSourceType>
static bool show_parameter(qss_gain_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    return ImGui::InputReal("k", &p.reals[qss_gain_tag::k]);
}

template<typename ExternalSourceType>
static bool show_parameter(qss_square_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(accumulator_2_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(sample_hold_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    auto copy = p.reals[sample_hold_tag::ts];
    if (ImGui::InputReal("time-step", &copy)) {
        if (copy > 0) {
            p.reals[sample_hold_tag::ts] = copy;
            return true;
        }
    }

    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(zero_order_hold_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(quantizer_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    auto copy = p.reals[quantizer_tag::step];
    if (ImGui::InputReal("step", &copy)) {
        if (copy > 0) {
            p.reals[quantizer_tag::step] = copy;
            return true;
        }
    }

    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(integrate_and_fire_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    auto copy = p.reals[integrate_and_fire_tag::threshold];
    if (ImGui::InputReal("threshold", &copy)) {
        if (std::isfinite(copy)) {
            p.reals[integrate_and_fire_tag::threshold] = copy;
            return true;
        }
    }

    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(threshold_crossing_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    auto copy = p.reals[threshold_crossing_tag::level];
    if (ImGui::InputReal("level", &copy)) {
        if (std::isfinite(copy)) {
            p.reals[threshold_crossing_tag::level] = copy;
            return true;
        }
    }

    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(pwm_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    auto u         = 0;
    auto period    = p.reals[pwm_tag::period];
    auto amplitude = p.reals[pwm_tag::amplitude];

    if (ImGui::InputReal("period", &period)) {
        if (std::isfinite(period)) {
            p.reals[pwm_tag::period] = period;
            ++u;
        }
    }

    if (ImGui::InputReal("amplitude", &amplitude)) {
        if (std::isfinite(amplitude)) {
            p.reals[pwm_tag::amplitude] = amplitude;
            ++u;
        }
    }

    return u > 0;
}

template<typename ExternalSourceType>
static bool show_parameter(time_func_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    static const char* items[] = { "time", "square", "sin" };

    p.integers[time_func_tag::i_type] =
      std::clamp(p.integers[time_func_tag::i_type], i64{ 0 }, i64{ 2 });

    p.reals[time_func_tag::offset] = std::clamp(
      p.reals[time_func_tag::offset], 0.0, std::numeric_limits<real>::max());

    p.reals[time_func_tag::timestep] =
      std::clamp(p.reals[time_func_tag::timestep],
                 std::numeric_limits<real>::min(),
                 std::numeric_limits<real>::max());

    auto is_changed = 0;

    ImGui::PushItemWidth(120.0f);
    if (auto value = static_cast<int>(p.integers[time_func_tag::i_type]);
        ImGui::Combo("function", &value, items, IM_ARRAYSIZE(items))) {
        p.integers[0] = value;
        ++is_changed;
    }
    ImGui::PopItemWidth();

    if (auto offset = p.reals[time_func_tag::offset];
        ImGui::InputReal("offset", &offset)) {
        if (offset >= 0.0) {
            p.reals[time_func_tag::offset] = offset;
            ++is_changed;
        }
    }

    if (auto timestep = p.reals[time_func_tag::timestep];
        ImGui::InputReal("timestep", &timestep)) {
        if (timestep > 0.0) {
            p.reals[time_func_tag::timestep] = timestep;
            ++is_changed;
        }
    }

    return is_changed;
}

template<typename ExternalSourceType>
static bool show_parameter(logical_and_2_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    bool is_changed = false;
    bool value_0    = p.integers[0] != 0;
    bool value_1    = p.integers[1] != 0;

    if (ImGui::Checkbox("value 1", &value_0)) {
        p.integers[0] = value_0 ? 1 : 0;
        is_changed    = true;
    }

    if (ImGui::Checkbox("value 2", &value_1)) {
        p.integers[1] = value_1 ? 1 : 0;
        is_changed    = true;
    }

    return is_changed;
}

template<typename ExternalSourceType>
static bool show_parameter(logical_or_2_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    bool is_changed = false;
    bool value_0    = p.integers[0] != 0;
    bool value_1    = p.integers[1] != 0;

    if (ImGui::Checkbox("value 1", &value_0)) {
        p.integers[0] = value_0 ? 1 : 0;
        is_changed    = true;
    }

    if (ImGui::Checkbox("value 2", &value_1)) {
        p.integers[1] = value_1 ? 1 : 0;
        is_changed    = true;
    }

    return is_changed;
}

template<typename ExternalSourceType>
static bool show_parameter(logical_xor_2_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(logical_and_3_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    bool is_changed = false;
    bool value_0    = p.integers[0] != 0;
    bool value_1    = p.integers[1] != 0;
    bool value_2    = p.integers[2] != 0;

    if (ImGui::Checkbox("value 1", &value_0)) {
        p.integers[0] = value_0 ? 1 : 0;
        is_changed    = true;
    }

    if (ImGui::Checkbox("value 2", &value_1)) {
        p.integers[1] = value_1 ? 1 : 0;
        is_changed    = true;
    }

    if (ImGui::Checkbox("value 3", &value_2)) {
        p.integers[2] = value_2 ? 1 : 0;
        is_changed    = true;
    }

    return is_changed;
}

template<typename ExternalSourceType>
static bool show_parameter(logical_or_3_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    bool is_changed = false;
    bool value_0    = p.integers[0] != 0;
    bool value_1    = p.integers[1] != 0;
    bool value_2    = p.integers[2] != 0;

    if (ImGui::Checkbox("value 1", &value_0)) {
        p.integers[0] = value_0 ? 1 : 0;
        is_changed    = true;
    }

    if (ImGui::Checkbox("value 2", &value_1)) {
        p.integers[1] = value_1 ? 1 : 0;
        is_changed    = true;
    }

    if (ImGui::Checkbox("value 3", &value_2)) {
        p.integers[2] = value_2 ? 1 : 0;
        is_changed    = true;
    }

    return is_changed;
}

/// A bound of the state: without it, the bound is infinite.
static bool show_bound(const char* label,
                       const char* checkbox,
                       real&       bound,
                       const real  absent,
                       const real  initial) noexcept
{
    auto present = std::isfinite(bound);
    auto changed = false;

    if (ImGui::Checkbox(checkbox, &present)) {
        bound   = present ? initial : absent;
        changed = true;
    }

    if (present) {
        auto value = bound;
        if (ImGui::InputReal(label, &value) and std::isfinite(value)) {
            bound   = value;
            changed = true;
        }
    }

    return changed;
}

template<typename ExternalSourceType>
static bool show_parameter(bounded_integrator_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    constexpr auto inf = std::numeric_limits<real>::infinity();

    auto& x     = p.reals[bounded_integrator_tag::X];
    auto& lower = p.reals[bounded_integrator_tag::lower];
    auto& upper = p.reals[bounded_integrator_tag::upper];

    const auto b1 = ImGui::InputReal("value", &x);
    const auto b2 = ImGui::InputReal("dQ",
                                     &p.reals[bounded_integrator_tag::dQ]);
    const auto b3 = show_bound("lower", "Lower bound", lower, -inf,
                               std::min(x, zero));
    const auto b4 = show_bound("upper", "Upper bound", upper, inf,
                               std::max(x, one));

    if (not(lower < upper and lower <= x and x <= upper))
        ImGui::TextUnformatted("The initial value must be between the bounds");

    return b1 or b2 or b3 or b4;
}

template<typename ExternalSourceType>
static bool show_parameter(table_tag,
                           application& /*app*/,
                           ExternalSourceType& srcs,
                           parameter&          p) noexcept
{
    static constexpr const char* outside_names[] = { "hold", "extend" };

    const auto b1 = show_external_sources_combo(
      "points", srcs, p.integers[table_tag::source_content]);

    auto       points = static_cast<int>(p.integers[table_tag::points]);
    const auto b2     = ImGui::InputInt("number of points", &points);
    ImGui::SameLine();
    HelpMarker("The source gives x0, y0, x1, y1... with x strictly "
               "increasing: two values by point. The output is linear between "
               "the points. Outside, it holds the value of the first or of "
               "the last point, or extends the line.");
    if (b2)
        p.integers[table_tag::points] = std::clamp(points, 2,
                                                   lookup_table::max_points);

    auto       outside = p.integers[table_tag::outside] == 1 ? 1 : 0;
    const auto b3      = ImGui::Combo("outside", &outside, outside_names,
                                      length(outside_names));
    if (b3)
        p.integers[table_tag::outside] = outside;

    return b1 or b2 or b3;
}

template<typename ExternalSourceType>
static bool show_parameter(saturation_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    auto lower = p.reals[saturation_tag::lower];
    auto upper = p.reals[saturation_tag::upper];
    auto u     = 0;

    if (ImGui::InputReal("lower", &lower)) {
        if (std::isfinite(lower)) {
            p.reals[saturation_tag::lower] = lower;

            if (upper <= lower)
                p.reals[saturation_tag::upper] += 1.0;

            ++u;
        }
    }

    if (ImGui::InputReal("upper", &upper)) {
        if (std::isfinite(upper)) {
            p.reals[saturation_tag::upper] = upper;

            if (lower <= upper)
                p.reals[saturation_tag::lower] -= 1.0;

            ++u;
        }
    }

    return u > 0;
}

template<typename ExternalSourceType>
static bool show_parameter(dead_zone_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    auto lower = p.reals[dead_zone_tag::lower];
    auto upper = p.reals[dead_zone_tag::upper];
    auto u     = 0;

    if (ImGui::InputReal("lower", &lower)) {
        if (std::isfinite(lower)) {
            p.reals[dead_zone_tag::lower] = lower;

            if (upper <= lower)
                p.reals[dead_zone_tag::upper] += 1.0;

            ++u;
        }
    }

    if (ImGui::InputReal("upper", &upper)) {
        if (std::isfinite(upper)) {
            p.reals[dead_zone_tag::upper] = upper;

            if (lower <= upper)
                p.reals[dead_zone_tag::lower] -= 1.0;

            ++u;
        }
    }

    return u > 0;
}

template<typename ExternalSourceType>
static bool show_parameter(hysteresis_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    auto lower    = p.reals[hysteresis_tag::lower];
    auto upper    = p.reals[hysteresis_tag::upper];
    auto out_low  = p.reals[hysteresis_tag::out_low];
    auto out_high = p.reals[hysteresis_tag::out_high];
    auto u        = 0;

    if (ImGui::InputReal("lower", &lower)) {
        if (std::isfinite(lower)) {
            p.reals[hysteresis_tag::lower] = lower;

            if (upper <= lower)
                p.reals[hysteresis_tag::upper] += 1.0;

            ++u;
        }
    }

    if (ImGui::InputReal("upper", &upper)) {
        if (std::isfinite(upper)) {
            p.reals[hysteresis_tag::upper] = upper;

            if (lower <= upper)
                p.reals[hysteresis_tag::lower] -= 1.0;

            ++u;
        }
    }

    if (ImGui::InputReal("output low", &out_low)) {
        if (std::isfinite(out_low)) {
            p.reals[hysteresis_tag::out_low] = out_low;
            ++u;
        }
    }

    if (ImGui::InputReal("output high", &out_high)) {
        if (std::isfinite(out_high)) {
            p.reals[hysteresis_tag::out_high] = out_high;
            ++u;
        }
    }

    return u > 0;
}

template<typename ExternalSourceType>
static bool show_parameter(wrap_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    auto origin = p.reals[wrap_tag::origin];
    auto modulo = p.reals[wrap_tag::modulo];
    auto u      = 0;

    if (ImGui::InputReal("origin", &origin)) {
        if (std::isfinite(origin)) {
            p.reals[wrap_tag::origin] = origin;
            ++u;
        }
    }

    if (ImGui::InputReal("modulo", &modulo)) {
        if (std::isfinite(modulo)) {
            p.reals[wrap_tag::modulo] = modulo;
            ++u;
        }
    }

    return u > 0;
}

template<typename ExternalSourceType>
static bool show_parameter(logical_invert_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(logical_memory_tag,
                           application& /*app*/,
                           ExternalSourceType& srcs,
                           parameter&          p) noexcept
{
    auto size = static_cast<int>(p.integers[logical_memory_tag::content_size]);

    ImGui::PushItemWidth(120.0f);
    const auto b1 = ImGui::InputInt("content size", &size);
    ImGui::PopItemWidth();
    ImGui::SameLine();
    HelpMarker("Number of bytes read from the source and written from address "
               "0 at initialization. Each value must be an integer in [0, "
               "255]. Zero fills the memory with zeros.");

    if (b1)
        p.integers[logical_memory_tag::content_size] = std::clamp(
          size, 0, memory_bank::size);

    const auto b2 = p.integers[logical_memory_tag::content_size] > 0 and
                    show_external_sources_combo(
                      "content", srcs,
                      p.integers[logical_memory_tag::source_content]);

    return b1 or b2;
}

template<typename ExternalSourceType>
static bool show_parameter(logical_clock_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    ImGui::PushItemWidth(120.0f);
    const auto b1 = ImGui::InputReal("period",
                                     &p.reals[logical_clock_tag::period]);
    const auto b2 = ImGui::InputReal("offset",
                                     &p.reals[logical_clock_tag::offset]);
    ImGui::PopItemWidth();

    return b1 or b2;
}

template<typename ExternalSourceType>
static bool show_parameter(logical_d_flipflop_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(sqrt_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(atan_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(tan_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(tanh_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(sigmoid_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(division_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(atan2_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(abs_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(sign_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(minimum_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(maximum_tag,
                           application& /*app*/,
                           ExternalSourceType& /*srcs*/,
                           parameter& /*p*/) noexcept
{
    return false;
}

bool show_extented_hsm_parameter(const application& app, parameter& p) noexcept
{
    const auto param_compo_id = enum_cast<component_id>(p.integers[0]);
    const auto compo_id       = app.mod.read(
      [&](const auto&, const auto& ids) noexcept -> component_id {
          return is_defined(param_compo_id) and ids.exists(param_compo_id)
                   ? param_compo_id
                   : undefined<component_id>();
      });

    const auto ret = app.component_sel.combobox(
      "hsm component", compo_id,
      component_selector::options::only(component_type::hsm));
    if (ret.is_done) {
        p.integers[0] = ordinal(ret.id);
        return true;
    }

    return false;
}

template<typename ExternalSourceType>
static bool show_parameter(hsm_wrapper_tag,
                           application& /*app*/,
                           ExternalSourceType& srcs,
                           parameter&          p) noexcept
{
    int changed = false;

    changed += ImGui::InputScalar(
      "i1", ImGuiDataType_S64, &p.integers[hsm_wrapper_tag::i1]);
    changed += ImGui::InputScalar(
      "i2", ImGuiDataType_S64, &p.integers[hsm_wrapper_tag::i2]);
    changed += ImGui::InputDouble("r1", &p.reals[hsm_wrapper_tag::r1]);
    changed += ImGui::InputDouble("r2", &p.reals[hsm_wrapper_tag::r2]);
    changed += ImGui::InputDouble("timer", &p.reals[hsm_wrapper_tag::timer]);

    changed += show_external_sources_combo(
      "Value", srcs, p.integers[hsm_wrapper_tag::source_value]);

    return changed;
}

constexpr static inline const char* simulation_wrapper_tag_run_type_names[] = {
    "bag", "complete", "during", "time", "until",
};

template<typename ExternalSourceType>
static bool show_parameter(simulation_wrapper_tag,
                           application& app,
                           ExternalSourceType& /*srcs*/,
                           parameter& p) noexcept
{
    auto changed = 0;

    auto i = static_cast<int>(p.integers[simulation_wrapper_tag::run]);

    if (ImGui::Combo("run-type",
                     &i,
                     simulation_wrapper_tag_run_type_names,
                     length(simulation_wrapper_tag_run_type_names))) {
        p.integers[simulation_wrapper_tag::run] = i;
        ++changed;
    }

    const auto param_compo_id =
      enum_cast<component_id>(p.integers[simulation_wrapper_tag::id]);
    const auto compo_id = app.mod.read(
      [&](const auto&, const auto& ids) noexcept -> component_id {
          return is_defined(param_compo_id) and ids.exists(param_compo_id)
                   ? param_compo_id
                   : undefined<component_id>();
      });

    const auto ret = app.component_sel.combobox(
      "simulation component", compo_id,
      component_selector::options::only(component_type::simulation));
    if (ret.is_done) {
        p.integers[simulation_wrapper_tag::id] = ordinal(ret.id);
        ++changed;
    }

    return changed;
}

bool show_parameter_editor(application&                app,
                           external_source_definition& srcs,
                           dynamics_type               type,
                           parameter&                  p) noexcept
{
    return dispatch(
      type,
      [](const auto tag, auto& app, auto& srcs, auto& p) noexcept -> bool {
          return show_parameter(tag, app, srcs, p);
      },
      app,
      srcs,
      p);
}

bool show_parameter_editor(application&     app,
                           external_source& srcs,
                           dynamics_type    type,
                           parameter&       p) noexcept
{
    return dispatch(
      type,
      [](const auto tag, auto& app, auto& srcs, auto& p) noexcept -> bool {
          return show_parameter(tag, app, srcs, p);
      },
      app,
      srcs,
      p);
}

// The ports of the simulation_wrapper depend on the factors and the
// selections of its simulation component: they are numbered.
static constexpr std::string_view port_numbers[] = {
    "0",  "1",  "2",  "3",  "4",  "5",  "6",  "7",  "8",  "9",  "10",
    "11", "12", "13", "14", "15", "16", "17", "18", "19", "20", "21",
    "22", "23", "24", "25", "26", "27", "28", "29", "30", "31",
};

static constexpr std::string_view port_number(const u32 port) noexcept
{
    return port < std::size(port_numbers) ? port_numbers[port]
                                          : std::string_view("?");
}

u32 input_port_count(const model& mdl) noexcept
{
    return dispatch(mdl, []<typename Dynamics>(const Dynamics& dyn) -> u32 {
        if constexpr (has_input_port<Dynamics>)
            return static_cast<u32>(length(dyn.x));
        else
            return 0u;
    });
}

u32 output_port_count(const model& mdl) noexcept
{
    return dispatch(mdl, []<typename Dynamics>(const Dynamics& dyn) -> u32 {
        if constexpr (has_output_port<Dynamics>)
            return static_cast<u32>(length(dyn.y));
        else
            return 0u;
    });
}

std::string_view input_port_name(const model& mdl, const u32 port) noexcept
{
    return dispatch(
      mdl, [port]<typename Dynamics>(const Dynamics&) -> std::string_view {
          if constexpr (std::is_same_v<Dynamics, simulation_wrapper>) {
              constexpr std::string_view names[] = { "init", "run" };
              return port < 2 ? names[port] : port_number(port);
          } else if constexpr (has_input_port<Dynamics>) {
              const auto names = get_input_port_names<Dynamics>();
              return port < names.size() ? names[port] : std::string_view();
          } else {
              return std::string_view();
          }
      });
}

std::string_view output_port_name(const model& mdl, const u32 port) noexcept
{
    return dispatch(
      mdl, [port]<typename Dynamics>(const Dynamics&) -> std::string_view {
          if constexpr (std::is_same_v<Dynamics, simulation_wrapper>) {
              return port_number(port);
          } else if constexpr (has_output_port<Dynamics>) {
              const auto names = get_output_port_names<Dynamics>();
              return port < names.size() ? names[port] : std::string_view();
          } else {
              return std::string_view();
          }
      });
}

} // irt
