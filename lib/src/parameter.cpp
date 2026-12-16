// Copyright (c) 2023 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/helpers.hpp>
#include <irritator/modeling.hpp>

namespace irt {

template<size_t QssLevel>
static void model_init(const parameter&               param,
                       abstract_integrator<QssLevel>& dyn) noexcept
{
    dyn.X  = param.reals[qss_integrator_tag::X];
    dyn.dQ = param.reals[qss_integrator_tag::dQ];
}

template<size_t QssLevel>
static void model_init(const parameter&            param,
                       abstract_compare<QssLevel>& dyn) noexcept
{
    dyn.output[0] = param.reals[qss_compare_tag::equal];
    dyn.output[1] = param.reals[qss_compare_tag::not_equal];
}

template<size_t QssLevel>
static void model_init(const parameter&         param,
                       abstract_gain<QssLevel>& dyn) noexcept
{
    dyn.k = param.reals[qss_gain_tag::k];
}

template<size_t QssLevel>
static void parameter_init(parameter&                        param,
                           const abstract_compare<QssLevel>& dyn) noexcept
{
    param.reals[qss_compare_tag::equal]     = dyn.output[0];
    param.reals[qss_compare_tag::not_equal] = dyn.output[1];
}

template<size_t QssLevel>
static void parameter_init(parameter&                     param,
                           const abstract_gain<QssLevel>& dyn) noexcept
{
    param.reals[qss_gain_tag::k] = dyn.k;
}

template<size_t QssLevel>
static void parameter_init(parameter& /*param*/,
                           const abstract_sin<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void parameter_init(parameter& /*param*/,
                           const abstract_log<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void model_init(const parameter& /*param*/,
                       abstract_sin<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void model_init(const parameter& /*param*/,
                       abstract_log<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void parameter_init(parameter& /*param*/,
                           const abstract_cos<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void parameter_init(parameter& /*param*/,
                           const abstract_exp<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void model_init(const parameter& /*param*/,
                       abstract_cos<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void model_init(const parameter& /*param*/,
                       abstract_exp<QssLevel>& /*dyn*/) noexcept
{}

static void model_init(const parameter& param, counter& dyn) noexcept
{
    const auto type_i = param.integers[counter_tag::i_obs_type];
    const auto type   = 0 <= type_i and
                            type_i < std::ssize(counter::observation_type_names)
                          ? enum_cast<counter::observation_type>(type_i)
                          : counter::observation_type::event_number;

    dyn.type = type;
}

static void parameter_init(parameter& param, const counter& dyn) noexcept
{
    param.integers[counter_tag::i_obs_type] = static_cast<i64>(
      ordinal(dyn.type));
}

static void model_init(const parameter& param, constant& dyn) noexcept
{
    dyn.value  = param.reals[constant_tag::value];
    dyn.offset = time_domain::from_real(param.reals[constant_tag::offset]);

    dyn.type = (0 <= param.integers[constant_tag::i_type] &&
                param.integers[constant_tag::i_type] < 5)
                 ? enum_cast<constant::init_type>(
                     param.integers[constant_tag::i_type])
                 : constant::init_type::constant;

    dyn.port = param.integers[constant_tag::i_port];
}

static void parameter_init(parameter& param, const constant& dyn) noexcept
{
    param.reals[constant_tag::value]     = dyn.value;
    param.reals[constant_tag::offset]    = time_domain::to_real(dyn.offset);
    param.integers[constant_tag::i_type] = static_cast<i64>(ordinal(dyn.type));
    param.integers[constant_tag::i_port] = static_cast<i64>(dyn.port);
}

template<size_t PortNumber>
static void model_init(const parameter& /*param*/,
                       abstract_inverse<PortNumber>& /*dyn*/) noexcept
{}

template<size_t PortNumber>
static void parameter_init(parameter& /*param*/,
                           const abstract_inverse<PortNumber>& /*dyn*/) noexcept
{}

template<size_t PortNumber>
static void model_init(const parameter& /*param*/,
                       accumulator<PortNumber>& /*dyn*/) noexcept
{}

template<size_t PortNumber>
static void parameter_init(parameter& /*param*/,
                           const accumulator<PortNumber>& /*dyn*/) noexcept
{}

static_assert(
  ordinal(queue_tag::i_overflow) == ordinal(dynamic_queue_tag::i_overflow) and
  ordinal(queue_tag::i_overflow) == ordinal(priority_queue_tag::i_overflow) and
  ordinal(queue_tag::i_overflow) ==
    ordinal(single_server_queue_tag::i_overflow) and
  ordinal(queue_tag::i_capacity) == ordinal(dynamic_queue_tag::i_capacity) and
  ordinal(queue_tag::i_capacity) == ordinal(priority_queue_tag::i_capacity) and
  ordinal(queue_tag::i_capacity) ==
    ordinal(single_server_queue_tag::i_capacity));

static fifo_overflow get_fifo_overflow(const parameter& param) noexcept
{
    const auto i = param.integers[queue_tag::i_overflow];

    return 0 <= i and i < std::ssize(fifo_overflow_names)
             ? enum_cast<fifo_overflow>(i)
             : fifo_overflow::grow;
}

static i32 get_fifo_capacity(const parameter& param) noexcept
{
    const auto i = param.integers[queue_tag::i_capacity];

    // The ring buffer of the fifo needs one more slot.
    return 0 < i and i < std::numeric_limits<i32>::max()
             ? static_cast<i32>(i)
             : default_fifo_capacity;
}

template<typename Queue>
static void fifo_parameter_init(parameter& param, const Queue& dyn) noexcept
{
    param.integers[queue_tag::i_overflow] = ordinal(dyn.overflow);
    param.integers[queue_tag::i_capacity] = dyn.capacity;
}

static void model_init(const parameter& param, queue& dyn) noexcept
{
    dyn.ta       = time_domain::from_real(param.reals[queue_tag::sigma]);
    dyn.overflow = get_fifo_overflow(param);
    dyn.capacity = get_fifo_capacity(param);
}

static void parameter_init(parameter& param, const queue& dyn) noexcept
{
    param.reals[queue_tag::sigma] = time_domain::to_real(dyn.ta);
    fifo_parameter_init(param, dyn);
}

static void model_init(const parameter& param, dynamic_queue& dyn) noexcept
{
    dyn.source_ta.reset(param.integers[dynamic_queue_tag::source_ta]);
    dyn.overflow = get_fifo_overflow(param);
    dyn.capacity = get_fifo_capacity(param);
}

static void parameter_init(parameter& param, const dynamic_queue& dyn) noexcept
{
    param.integers[dynamic_queue_tag::source_ta] = from_source(dyn.source_ta);
    fifo_parameter_init(param, dyn);
}

static void model_init(const parameter& param, priority_queue& dyn) noexcept
{
    dyn.source_ta.reset(param.integers[priority_queue_tag::source_ta]);
    dyn.overflow = get_fifo_overflow(param);
    dyn.capacity = get_fifo_capacity(param);
}

static void parameter_init(parameter& param, const priority_queue& dyn) noexcept
{
    param.integers[priority_queue_tag::source_ta] = from_source(dyn.source_ta);
    fifo_parameter_init(param, dyn);
}

static void model_init(const parameter&     param,
                       single_server_queue& dyn) noexcept
{
    dyn.source_ta.reset(param.integers[single_server_queue_tag::source_ta]);
    dyn.overflow = get_fifo_overflow(param);
    dyn.capacity = get_fifo_capacity(param);
    dyn.rate     = param.reals[single_server_queue_tag::rate];
}

static void parameter_init(parameter&                 param,
                           const single_server_queue& dyn) noexcept
{
    param.integers[single_server_queue_tag::source_ta] = from_source(
      dyn.source_ta);
    param.reals[single_server_queue_tag::rate] = dyn.rate;
    fifo_parameter_init(param, dyn);
}

static void model_init(const parameter& param, generator& dyn) noexcept
{
    dyn.flags = bitflags<generator::option>(
      param.integers[generator_tag::i_options]);

    if (dyn.flags[generator::option::ta_use_source])
        dyn.source_ta.reset(param.integers[generator_tag::source_ta]);

    if (not dyn.flags[generator::option::ta_use_source] or
        dyn.flags[generator::option::ta_source_scaled])
        dyn.ta = time_domain::from_real(param.reals[generator_tag::sigma]);

    if (dyn.flags[generator::option::value_use_source]) {
        dyn.source_value.reset(param.integers[generator_tag::source_value]);
    } else {
        dyn.value = param.reals[generator_tag::value];
    }
}

static void parameter_init(parameter& param, const generator& dyn) noexcept
{
    param.integers[generator_tag::i_options] = dyn.flags.to_unsigned();

    if (dyn.flags[generator::option::ta_use_source])
        param.integers[generator_tag::source_ta] = from_source(dyn.source_ta);

    if (not dyn.flags[generator::option::ta_use_source] or
        dyn.flags[generator::option::ta_source_scaled])
        param.reals[generator_tag::sigma] = time_domain::to_real(dyn.ta);

    if (dyn.flags[generator::option::value_use_source])
        param.integers[generator_tag::source_value] = from_source(
          dyn.source_value);
    else
        param.reals[generator_tag::value] = dyn.value;
}

template<size_t QssLevel>
static void parameter_init(parameter&                           param,
                           const abstract_integrator<QssLevel>& dyn) noexcept
{
    param.reals[qss_integrator_tag::X]  = dyn.X;
    param.reals[qss_integrator_tag::dQ] = dyn.dQ;
}

template<size_t QssLevel>
static void model_init(const parameter& /*param*/,
                       abstract_multiplier<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void parameter_init(
  parameter& /*param*/,
  const abstract_multiplier<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void model_init(const parameter& /*param*/,
                       abstract_sum<QssLevel, 2>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void parameter_init(parameter& /*param*/,
                           const abstract_sum<QssLevel, 2>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void model_init(const parameter& /*param*/,
                       abstract_sum<QssLevel, 3>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void parameter_init(parameter& /*param*/,
                           const abstract_sum<QssLevel, 3>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void model_init(const parameter& /*param*/,
                       abstract_sum<QssLevel, 4>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void parameter_init(parameter& /*param*/,
                           const abstract_sum<QssLevel, 4>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void model_init(const parameter&            param,
                       abstract_wsum<QssLevel, 2>& dyn) noexcept
{
    dyn.input_coeffs[0] = param.reals[qss_wsum_2_tag::coeff1];
    dyn.input_coeffs[1] = param.reals[qss_wsum_2_tag::coeff2];
}

template<size_t QssLevel>
static void parameter_init(parameter&                        param,
                           const abstract_wsum<QssLevel, 2>& dyn) noexcept
{
    param.reals[qss_wsum_2_tag::coeff1] = dyn.input_coeffs[0];
    param.reals[qss_wsum_2_tag::coeff2] = dyn.input_coeffs[1];
}

template<size_t QssLevel>
static void model_init(const parameter&            param,
                       abstract_wsum<QssLevel, 3>& dyn) noexcept
{
    dyn.input_coeffs[0] = param.reals[qss_wsum_3_tag::coeff1];
    dyn.input_coeffs[1] = param.reals[qss_wsum_3_tag::coeff2];
    dyn.input_coeffs[2] = param.reals[qss_wsum_3_tag::coeff3];
}

template<size_t QssLevel>
static void parameter_init(parameter&                        param,
                           const abstract_wsum<QssLevel, 3>& dyn) noexcept
{
    param.reals[qss_wsum_3_tag::coeff1] = dyn.input_coeffs[0];
    param.reals[qss_wsum_3_tag::coeff2] = dyn.input_coeffs[1];
    param.reals[qss_wsum_3_tag::coeff3] = dyn.input_coeffs[2];
}

template<size_t QssLevel>
static void model_init(const parameter&            param,
                       abstract_wsum<QssLevel, 4>& dyn) noexcept
{
    dyn.input_coeffs[0] = param.reals[qss_wsum_4_tag::coeff1];
    dyn.input_coeffs[1] = param.reals[qss_wsum_4_tag::coeff2];
    dyn.input_coeffs[2] = param.reals[qss_wsum_4_tag::coeff3];
    dyn.input_coeffs[3] = param.reals[qss_wsum_4_tag::coeff4];
}

template<size_t QssLevel, std::size_t PortNumber>
static void parameter_init(
  parameter&                                 param,
  const abstract_wsum<QssLevel, PortNumber>& dyn) noexcept
{
    param.reals[qss_wsum_4_tag::coeff1] = dyn.input_coeffs[0];
    param.reals[qss_wsum_4_tag::coeff2] = dyn.input_coeffs[1];
    param.reals[qss_wsum_4_tag::coeff3] = dyn.input_coeffs[2];
    param.reals[qss_wsum_4_tag::coeff4] = dyn.input_coeffs[3];
}

template<size_t QssLevel>
static void model_init(const parameter&          param,
                       abstract_cross<QssLevel>& dyn) noexcept
{
    dyn.threshold        = param.reals[qss_cross_tag::threshold];
    dyn.output_values[0] = param.reals[qss_cross_tag::up_value];
    dyn.output_values[1] = param.reals[qss_cross_tag::bottom_value];
}

template<size_t QssLevel, bool IsMax>
static void model_init(const parameter& /*param*/,
                       abstract_min_max_hold<QssLevel, IsMax>& /*dyn*/) noexcept
{}

template<size_t QssLevel, bool IsMax>
static void parameter_init(
  parameter& /*param*/,
  const abstract_min_max_hold<QssLevel, IsMax>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void parameter_init(parameter&                      param,
                           const abstract_cross<QssLevel>& dyn) noexcept
{
    param.reals[qss_cross_tag::threshold]    = dyn.threshold;
    param.reals[qss_cross_tag::up_value]     = dyn.output_values[0];
    param.reals[qss_cross_tag::bottom_value] = dyn.output_values[1];
}

template<size_t QssLevel>
static void model_init(const parameter& /*param*/,
                       abstract_flipflop<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void parameter_init(parameter& /*param*/,
                           const abstract_flipflop<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void model_init(const parameter&                param,
                       abstract_sample_hold<QssLevel>& dyn) noexcept
{
    dyn.ts = time_domain::from_real(param.reals[sample_hold_tag::ts]);
}

template<size_t QssLevel>
static void parameter_init(parameter&                            param,
                           const abstract_sample_hold<QssLevel>& dyn) noexcept
{
    param.reals[sample_hold_tag::ts] = time_domain::to_real(dyn.ts);
}

static void model_init(const parameter& /*param*/,
                       zero_order_hold& /*dyn*/) noexcept
{}

static void parameter_init(parameter& /*param*/,
                           const zero_order_hold& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void model_init(const parameter&              param,
                       abstract_quantizer<QssLevel>& dyn) noexcept
{
    dyn.q = param.reals[quantizer_tag::step];
}

template<size_t QssLevel>
static void parameter_init(parameter&                          param,
                           const abstract_quantizer<QssLevel>& dyn) noexcept
{
    param.reals[quantizer_tag::step] = dyn.q;
}

template<size_t QssLevel>
static void model_init(const parameter&                       param,
                       abstract_integrate_and_fire<QssLevel>& dyn) noexcept
{
    dyn.theta = param.reals[integrate_and_fire_tag::threshold];
}

template<size_t QssLevel>
static void parameter_init(
  parameter&                                   param,
  const abstract_integrate_and_fire<QssLevel>& dyn) noexcept
{
    param.reals[integrate_and_fire_tag::threshold] = dyn.theta;
}

template<size_t QssLevel>
static void model_init(const parameter&                       param,
                       abstract_threshold_crossing<QssLevel>& dyn) noexcept
{
    dyn.threshold = param.reals[threshold_crossing_tag::level];
}

template<size_t QssLevel>
static void parameter_init(
  parameter&                                   param,
  const abstract_threshold_crossing<QssLevel>& dyn) noexcept
{
    param.reals[threshold_crossing_tag::level] = dyn.threshold;
}

template<size_t QssLevel>
static void model_init(const parameter&        param,
                       abstract_pwm<QssLevel>& dyn) noexcept
{
    dyn.period    = param.reals[pwm_tag::period];
    dyn.amplitude = param.reals[pwm_tag::amplitude];
}

template<size_t QssLevel>
static void parameter_init(parameter&                    param,
                           const abstract_pwm<QssLevel>& dyn) noexcept
{
    param.reals[pwm_tag::period]    = dyn.period;
    param.reals[pwm_tag::amplitude] = dyn.amplitude;
}

template<size_t QssLevel>
static void model_init(const parameter& /*param*/,
                       abstract_sqrt<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void parameter_init(parameter& /*param*/,
                           const abstract_sqrt<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void model_init(const parameter& /*param*/,
                       abstract_atan<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void parameter_init(parameter& /*param*/,
                           const abstract_atan<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void model_init(const parameter& /*param*/,
                       abstract_tan<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void parameter_init(parameter& /*param*/,
                           const abstract_tan<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void model_init(const parameter& /*param*/,
                       abstract_tanh<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void parameter_init(parameter& /*param*/,
                           const abstract_tanh<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void model_init(const parameter& /*param*/,
                       abstract_sigmoid<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void parameter_init(parameter& /*param*/,
                           const abstract_sigmoid<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void model_init(const parameter& /*param*/,
                       abstract_division<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void parameter_init(parameter& /*param*/,
                           const abstract_division<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void model_init(const parameter& /*param*/,
                       abstract_atan2<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void parameter_init(parameter& /*param*/,
                           const abstract_atan2<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void model_init(const parameter& /*param*/,
                       abstract_abs<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void parameter_init(parameter& /*param*/,
                           const abstract_abs<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void model_init(const parameter& /*param*/,
                       abstract_sign<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void parameter_init(parameter& /*param*/,
                           const abstract_sign<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel, bool IsMax>
static void model_init(const parameter& /*param*/,
                       abstract_min_max<QssLevel, IsMax>& /*dyn*/) noexcept
{}

template<size_t QssLevel, bool IsMax>
static void parameter_init(
  parameter& /*param*/,
  const abstract_min_max<QssLevel, IsMax>& /*dyn*/) noexcept
{}

template<size_t QssLevel, size_t PortNumber>
static void model_init(const parameter&                         param,
                       abstract_priority<QssLevel, PortNumber>& dyn) noexcept
{
    for (size_t i = 0; i != PortNumber; ++i) {
        const auto type_i = param.integers[i];
        dyn.selections[i] = 0 <= type_i and
                                type_i < std::ssize(priority_selection_names)
                              ? enum_cast<priority_selection>(type_i)
                              : priority_selection::maximum;
    }
}

template<size_t QssLevel, size_t PortNumber>
static void parameter_init(
  parameter&                                     param,
  const abstract_priority<QssLevel, PortNumber>& dyn) noexcept
{
    for (size_t i = 0; i != PortNumber; ++i)
        param.integers[i] = static_cast<i64>(ordinal(dyn.selections[i]));
}

template<size_t QssLevel>
static void model_init(const parameter&               param,
                       abstract_saturation<QssLevel>& dyn) noexcept
{
    dyn.lower = param.reals[saturation_tag::lower];
    dyn.upper = param.reals[saturation_tag::upper];
}

template<size_t QssLevel>
static void parameter_init(parameter&                           param,
                           const abstract_saturation<QssLevel>& dyn) noexcept
{
    param.reals[saturation_tag::lower] = dyn.lower;
    param.reals[saturation_tag::upper] = dyn.upper;
}

template<size_t QssLevel>
static void model_init(const parameter&              param,
                       abstract_dead_zone<QssLevel>& dyn) noexcept
{
    dyn.lower = param.reals[dead_zone_tag::lower];
    dyn.upper = param.reals[dead_zone_tag::upper];
}

template<size_t QssLevel>
static void parameter_init(parameter&                          param,
                           const abstract_dead_zone<QssLevel>& dyn) noexcept
{
    param.reals[dead_zone_tag::lower] = dyn.lower;
    param.reals[dead_zone_tag::upper] = dyn.upper;
}

template<size_t QssLevel>
static void model_init(const parameter&               param,
                       abstract_hysteresis<QssLevel>& dyn) noexcept
{
    dyn.lower    = param.reals[hysteresis_tag::lower];
    dyn.upper    = param.reals[hysteresis_tag::upper];
    dyn.out_low  = param.reals[hysteresis_tag::out_low];
    dyn.out_high = param.reals[hysteresis_tag::out_high];
}

template<size_t QssLevel>
static void parameter_init(parameter&                           param,
                           const abstract_hysteresis<QssLevel>& dyn) noexcept
{
    param.reals[hysteresis_tag::lower]    = dyn.lower;
    param.reals[hysteresis_tag::upper]    = dyn.upper;
    param.reals[hysteresis_tag::out_low]  = dyn.out_low;
    param.reals[hysteresis_tag::out_high] = dyn.out_high;
}

template<size_t QssLevel>
static void model_init(const parameter&         param,
                       abstract_wrap<QssLevel>& dyn) noexcept
{
    dyn.origin = param.reals[wrap_tag::origin];
    dyn.modulo = param.reals[wrap_tag::modulo];
}

template<size_t QssLevel>
static void parameter_init(parameter&                     param,
                           const abstract_wrap<QssLevel>& dyn) noexcept
{
    param.reals[wrap_tag::origin] = dyn.origin;
    param.reals[wrap_tag::modulo] = dyn.modulo;
}

template<size_t QssLevel>
static void model_init(const parameter&                       param,
                       abstract_bounded_integrator<QssLevel>& dyn) noexcept
{
    dyn.X     = param.reals[bounded_integrator_tag::X];
    dyn.dQ    = param.reals[bounded_integrator_tag::dQ];
    dyn.lower = param.reals[bounded_integrator_tag::lower];
    dyn.upper = param.reals[bounded_integrator_tag::upper];
}

template<size_t QssLevel>
static void parameter_init(
  parameter&                                   param,
  const abstract_bounded_integrator<QssLevel>& dyn) noexcept
{
    param.reals[bounded_integrator_tag::X]     = dyn.X;
    param.reals[bounded_integrator_tag::dQ]    = dyn.dQ;
    param.reals[bounded_integrator_tag::lower] = dyn.lower;
    param.reals[bounded_integrator_tag::upper] = dyn.upper;
}

template<size_t QssLevel>
static void model_init(const parameter&          param,
                       abstract_table<QssLevel>& dyn) noexcept
{
    dyn.content = param.integers[table_tag::source_content];
    dyn.points  = static_cast<i32>(param.integers[table_tag::points]);
    dyn.outside = param.integers[table_tag::outside] ==
                      ordinal(table_outside::extend)
                    ? table_outside::extend
                    : table_outside::hold;
}

template<size_t QssLevel>
static void parameter_init(parameter&                      param,
                           const abstract_table<QssLevel>& dyn) noexcept
{
    param.integers[table_tag::source_content] = dyn.content;
    param.integers[table_tag::points]         = dyn.points;
    param.integers[table_tag::outside]        = ordinal(dyn.outside);
}

template<size_t QssLevel>
static void model_init(const parameter&          param,
                       abstract_power<QssLevel>& dyn) noexcept
{
    dyn.n = param.reals[qss_power_tag::exponent];
}

template<size_t QssLevel>
static void parameter_init(parameter&                      param,
                           const abstract_power<QssLevel>& dyn) noexcept
{
    param.reals[qss_power_tag::exponent] = dyn.n;
}

template<size_t QssLevel>
static void model_init(const parameter& /*param*/,
                       abstract_square<QssLevel>& /*dyn*/) noexcept
{}

template<size_t QssLevel>
static void parameter_init(parameter& /*param*/,
                           const abstract_square<QssLevel>& /*dyn*/) noexcept
{}

template<typename AbstractLogicalTester, std::size_t PortNumber>
static void model_init(
  const parameter& /*param*/,
  abstract_logical<AbstractLogicalTester, PortNumber>& /*dyn*/) noexcept
{}

template<typename AbstractLogicalTester, std::size_t PortNumber>
static void parameter_init(
  parameter& /*param*/,
  const abstract_logical<AbstractLogicalTester, PortNumber>& /*dyn*/) noexcept
{}

static void model_init(const parameter& /*param*/,
                       logical_invert& /*dyn*/) noexcept
{}

static void parameter_init(parameter& /*param*/,
                           const logical_invert& /*dyn*/) noexcept
{}

static void model_init(const parameter& /*param*/,
                       logical_d_flipflop& /*dyn*/) noexcept
{}

static void model_init(const parameter& param, logical_memory& dyn) noexcept
{
    dyn.content.reset(param.integers[logical_memory_tag::source_content]);
    dyn.content_size = static_cast<i32>(
      param.integers[logical_memory_tag::content_size]);
}

static void parameter_init(parameter& param, const logical_memory& dyn) noexcept
{
    param.integers[logical_memory_tag::source_content] = from_source(
      dyn.content);
    param.integers[logical_memory_tag::content_size] = dyn.content_size;
}

static void model_init(const parameter& param, logical_clock& dyn) noexcept
{
    dyn.period = time_domain::from_real(param.reals[logical_clock_tag::period]);
    dyn.offset = time_domain::from_real(param.reals[logical_clock_tag::offset]);
}

static void parameter_init(parameter& param, const logical_clock& dyn) noexcept
{
    param.reals[logical_clock_tag::period] = time_domain::to_real(dyn.period);
    param.reals[logical_clock_tag::offset] = time_domain::to_real(dyn.offset);
}

static void parameter_init(parameter& /*param*/,
                           const logical_d_flipflop& /*dyn*/) noexcept
{}

static void model_init(const parameter& param, hsm_wrapper& dyn) noexcept
{
    dyn.id      = enum_cast<hsm_id>(param.integers[hsm_wrapper_tag::id]);
    dyn.exec.i1 = static_cast<i32>(param.integers[hsm_wrapper_tag::i1]);
    dyn.exec.i2 = static_cast<i32>(param.integers[hsm_wrapper_tag::i2]);

    dyn.exec.source_value.reset(param.integers[hsm_wrapper_tag::source_value]);

    dyn.exec.r1    = param.reals[hsm_wrapper_tag::r1];
    dyn.exec.r2    = param.reals[hsm_wrapper_tag::r2];
    dyn.exec.timer = time_domain::from_real(
      param.reals[hsm_wrapper_tag::timer]);
}

static void parameter_init(parameter& param, const hsm_wrapper& dyn) noexcept
{
    param.integers[hsm_wrapper_tag::id] = ordinal(dyn.id);
    param.integers[hsm_wrapper_tag::i1] = static_cast<i64>(dyn.exec.i1);
    param.integers[hsm_wrapper_tag::i2] = static_cast<i64>(dyn.exec.i2);

    param.integers[hsm_wrapper_tag::source_value] = from_source(
      dyn.exec.source_value);

    param.reals[hsm_wrapper_tag::r1]    = dyn.exec.r1;
    param.reals[hsm_wrapper_tag::r2]    = dyn.exec.r2;
    param.reals[hsm_wrapper_tag::timer] = time_domain::to_real(dyn.exec.timer);
}

static void model_init(const parameter& param, simulation_wrapper& dyn) noexcept
{
    switch (param.integers[simulation_wrapper_tag::run]) {
    case ordinal(simulation_wrapper::run_type::complete):
        dyn.run = simulation_wrapper::run_type::complete;
        break;
    case ordinal(simulation_wrapper::run_type::bag):
        dyn.run = simulation_wrapper::run_type::bag;
        break;
    case ordinal(simulation_wrapper::run_type::time):
        dyn.run = simulation_wrapper::run_type::time;
        break;
    case ordinal(simulation_wrapper::run_type::until):
        dyn.run = simulation_wrapper::run_type::until;
        break;
    case ordinal(simulation_wrapper::run_type::during):
        dyn.run = simulation_wrapper::run_type::during;
        break;
    default:
        dyn.run = simulation_wrapper::run_type::complete;
        break;
    }

    dyn.sim_id = enum_cast<embedded_simulation_id>(
      param.integers[simulation_wrapper_tag::id]);
}

static void parameter_init(parameter&                param,
                           const simulation_wrapper& dyn) noexcept
{
    param.integers[simulation_wrapper_tag::run] = ordinal(dyn.run);
    param.integers[simulation_wrapper_tag::id]  = ordinal(dyn.sim_id);
}

static void model_init(const parameter& param, time_func& dyn) noexcept
{
    dyn.offset   = time_domain::from_real(param.reals[time_func_tag::offset]);
    dyn.timestep = time_domain::from_real(param.reals[time_func_tag::timestep]);

    const auto raw_type     = param.integers[time_func_tag::i_type];
    const auto clamped_type = raw_type < 0 ? 0
                              : raw_type > static_cast<i64>(
                                             time_func::function_type_count)
                                ? static_cast<i64>(
                                    time_func::function_type_count)
                                : raw_type;

    dyn.function = enum_cast<time_func::function_type>(clamped_type);
}

static void parameter_init(parameter& param, const time_func& dyn) noexcept
{
    param.reals[time_func_tag::offset]    = time_domain::to_real(dyn.offset);
    param.reals[time_func_tag::timestep]  = time_domain::to_real(dyn.timestep);
    param.integers[time_func_tag::i_type] = ordinal(dyn.function);
}

parameter::parameter(const model& mdl) noexcept
{
    dispatch(mdl, [&]<typename Dynamics>(const Dynamics& dyn) noexcept {
        parameter_init(*this, dyn);
    });
}

parameter::parameter(const dynamics_type type) noexcept { init_from(type); }

void parameter::copy_to(model& mdl) const noexcept
{
    dispatch(mdl, [&]<typename Dynamics>(Dynamics& dyn) noexcept {
        model_init(*this, dyn);
    });
}

void parameter::copy_from(const model& mdl) noexcept
{
    clear();

    dispatch(mdl, [&]<typename Dynamics>(const Dynamics& dyn) noexcept {
        parameter_init(*this, dyn);
    });
};

void parameter::init_from(const dynamics_type type) noexcept
{
    clear();

    dispatch(
      type,
      []<typename Tag>(const Tag, [[maybe_unused]] parameter& param) noexcept {
          if constexpr (std::is_same_v<Tag, qss_integrator_tag>) {
              param.set_integrator(zero, 0.01);
          }

          if constexpr (std::is_same_v<Tag, bounded_integrator_tag>) {
              constexpr auto inf = std::numeric_limits<real>::infinity();
              param.set_bounded_integrator(zero, 0.01, -inf, inf);
          }

          if constexpr (std::is_same_v<Tag, table_tag>) {
              param.integers[table_tag::points] = 2;
          }

          if constexpr (std::is_same_v<Tag, qss_power_tag>) {
              param.set_power(1.0);
          }

          if constexpr (std::is_same_v<Tag, sample_hold_tag>) {
              param.reals[sample_hold_tag::ts] = 0.1;
          }

          if constexpr (std::is_same_v<Tag, quantizer_tag>) {
              param.reals[quantizer_tag::step] = 0.1;
          }

          if constexpr (std::is_same_v<Tag, integrate_and_fire_tag>) {
              param.reals[integrate_and_fire_tag::threshold] = one;
          }

          if constexpr (std::is_same_v<Tag, threshold_crossing_tag>) {
              param.reals[threshold_crossing_tag::level] = zero;
          }

          if constexpr (std::is_same_v<Tag, pwm_tag>) {
              param.reals[pwm_tag::period]    = one;
              param.reals[pwm_tag::amplitude] = one;
          }

          if constexpr (std::is_same_v<Tag, saturation_tag>) {
              param.reals[saturation_tag::lower] = -one;
              param.reals[saturation_tag::upper] = one;
          }

          if constexpr (std::is_same_v<Tag, dead_zone_tag>) {
              param.reals[dead_zone_tag::lower] = -one;
              param.reals[dead_zone_tag::upper] = one;
          }

          if constexpr (std::is_same_v<Tag, hysteresis_tag>) {
              param.reals[hysteresis_tag::lower]    = zero;
              param.reals[hysteresis_tag::upper]    = one;
              param.reals[hysteresis_tag::out_low]  = zero;
              param.reals[hysteresis_tag::out_high] = one;
          }

          if constexpr (std::is_same_v<Tag, wrap_tag>) {
              param.reals[wrap_tag::origin] = zero;
              param.reals[wrap_tag::modulo] = one;
          }

          if constexpr (std::is_same_v<Tag, qss_cross_tag>) {
              param.set_cross(zero, one, one);
          }

          if constexpr (std::is_same_v<Tag, qss_wsum_2_tag>) {
              param.set_wsum2(one, one);
          }

          if constexpr (std::is_same_v<Tag, qss_wsum_3_tag>) {
              param.set_wsum3(one, one, one);
          }

          if constexpr (std::is_same_v<Tag, qss_wsum_4_tag>) {
              param.set_wsum4(one, one, one, one);
          }

          if constexpr (std::is_same_v<Tag, qss_compare_tag>) {
              param.set_compare(one, one);
          }

          if constexpr (std::is_same_v<Tag, qss_gain_tag>) {
              param.set_gain(one);
          }

          if constexpr (std::is_same_v<Tag, time_func_tag>) {
              param.set_time_func(zero, 0.01, 0);
          }

          if constexpr (std::is_same_v<Tag, logical_clock_tag>) {
              param.set_logical_clock(one);
          }

          if constexpr (std::is_same_v<Tag, queue_tag>) {
              param.set_queue(one);
          }

          if constexpr (std::is_same_v<Tag, single_server_queue_tag>) {
              param.set_single_server_queue_rate(one);
          }

          if constexpr (std::is_same_v<Tag, queue_tag> or
                        std::is_same_v<Tag, dynamic_queue_tag> or
                        std::is_same_v<Tag, priority_queue_tag> or
                        std::is_same_v<Tag, single_server_queue_tag>) {
              param.set_queue_fifo(fifo_overflow::grow, default_fifo_capacity);
          }
      },
      *this);
};

parameter& parameter::clear() noexcept
{
    reals.fill(0);
    integers.fill(0);

    return *this;
}

parameter& parameter::set_constant(real value, real offset) noexcept
{
    reals[constant_tag::value]     = value;
    reals[constant_tag::offset]    = std::isfinite(offset) ? std::abs(offset)
                                                           : 0.0;
    integers[constant_tag::i_type] = ordinal(constant::init_type::constant);
    integers[constant_tag::i_port] = 0;

    return *this;
}

parameter& parameter::set_cross(real threshold,
                                real up_value,
                                real down_value) noexcept
{
    reals[qss_cross_tag::threshold] = std::isfinite(threshold) ? threshold
                                                               : 0.0;
    reals[qss_cross_tag::up_value]  = std::isfinite(up_value) ? up_value : one;
    reals[qss_cross_tag::bottom_value] = std::isfinite(down_value) ? down_value
                                                                   : one;

    return *this;
}

parameter& parameter::set_power(real expoonent) noexcept
{
    reals[qss_power_tag::exponent] = std::isfinite(expoonent) ? expoonent : 1.0;
    return *this;
}

parameter& parameter::set_compare(real equal, real not_equal) noexcept
{
    reals[qss_compare_tag::equal]     = std::isfinite(equal) ? equal : one;
    reals[qss_compare_tag::not_equal] = std::isfinite(not_equal) ? not_equal
                                                                 : one;

    return *this;
}

parameter& parameter::set_gain(real k) noexcept
{
    reals[qss_gain_tag::k] = std::isfinite(k) ? k : one;

    return *this;
}

parameter& parameter::set_bounded_integrator(const real X,
                                             const real dQ,
                                             const real lower,
                                             const real upper) noexcept
{
    set_integrator(X, dQ);
    reals[bounded_integrator_tag::lower] = lower;
    reals[bounded_integrator_tag::upper] = upper;

    return *this;
}

parameter& parameter::set_integrator(real X, real dQ) noexcept
{
    reals[qss_integrator_tag::X]  = std::isfinite(X) ? X : 0.0;
    reals[qss_integrator_tag::dQ] = std::isfinite(dQ) ? dQ : 0.01;
    return *this;
}

parameter& parameter::set_logical_clock(real period, real offset) noexcept
{
    reals[logical_clock_tag::period] = period;
    reals[logical_clock_tag::offset] = offset;
    return *this;
}

parameter& parameter::set_time_func(real offset,
                                    real timestep,
                                    int  type) noexcept
{
    reals[time_func_tag::offset]    = std::isfinite(offset) ? std::abs(offset)
                                                            : 0.0;
    reals[time_func_tag::timestep]  = std::isfinite(timestep)
                                        ? timestep <= 0.0 ? 0.1 : timestep
                                        : 0.1;
    integers[time_func_tag::i_type] = type < 0 ? 0 : type > 2 ? 2 : type;
    return *this;
}

parameter& parameter::set_wsum2(real coeff1, real coeff2) noexcept
{
    reals[qss_wsum_4_tag::coeff1] = std::isfinite(coeff1) ? coeff1 : 1.0;
    reals[qss_wsum_4_tag::coeff2] = std::isfinite(coeff2) ? coeff2 : 1.0;
    return *this;
}

parameter& parameter::set_wsum3(real coeff1, real coeff2, real coeff3) noexcept
{
    reals[qss_wsum_4_tag::coeff1] = std::isfinite(coeff1) ? coeff1 : 1.0;
    reals[qss_wsum_4_tag::coeff2] = std::isfinite(coeff2) ? coeff2 : 1.0;
    reals[qss_wsum_4_tag::coeff3] = std::isfinite(coeff3) ? coeff3 : 1.0;
    return *this;
}

parameter& parameter::set_wsum4(real coeff1,
                                real coeff2,
                                real coeff3,
                                real coeff4) noexcept
{
    reals[qss_wsum_4_tag::coeff1] = std::isfinite(coeff1) ? coeff1 : 1.0;
    reals[qss_wsum_4_tag::coeff2] = std::isfinite(coeff2) ? coeff2 : 1.0;
    reals[qss_wsum_4_tag::coeff3] = std::isfinite(coeff3) ? coeff3 : 1.0;
    reals[qss_wsum_4_tag::coeff4] = std::isfinite(coeff4) ? coeff4 : 1.0;
    return *this;
}

parameter& parameter::set_queue(real sigma) noexcept
{
    reals[queue_tag::sigma] = std::isfinite(sigma) ? sigma : 1.0;
    return *this;
}

parameter& parameter::set_queue_fifo(fifo_overflow overflow,
                                     i32           capacity) noexcept
{
    const auto is_valid = capacity > 0 and
                          capacity < std::numeric_limits<i32>::max();

    integers[queue_tag::i_overflow] = ordinal(overflow);
    integers[queue_tag::i_capacity] = is_valid ? capacity
                                               : default_fifo_capacity;
    return *this;
}

parameter& parameter::set_hsm_wrapper(const u32 id) noexcept
{
    integers[hsm_wrapper_tag::id] = id;

    return *this;
}

parameter& parameter::set_hsm_wrapper(i64  i1,
                                      i64  i2,
                                      real r1,
                                      real r2,
                                      time timer) noexcept
{
    integers[hsm_wrapper_tag::i1] = i1;
    integers[hsm_wrapper_tag::i2] = i2;
    reals[hsm_wrapper_tag::r1]    = r1;
    reals[hsm_wrapper_tag::r2]    = r2;
    reals[hsm_wrapper_tag::timer] = time_domain::to_real(
      time_domain::is_nan(timer) ? time_domain::infinity : timer);

    return *this;
}

parameter& parameter::set_hsm_wrapper_value(const source_type   type,
                                            const source_any_id id) noexcept
{
    integers[hsm_wrapper_tag::source_value] = from_source(type, id);
    return *this;
}

parameter& parameter::set_generator_ta(const source_type   type,
                                       const source_any_id id) noexcept
{
    bitflags<generator::option> flags(integers[generator_tag::i_options]);
    flags.set(generator::option::ta_use_source, true);

    integers[generator_tag::i_options] = static_cast<i64>(flags.to_unsigned());
    integers[generator_tag::source_ta] = from_source(type, id);
    return *this;
}

parameter& parameter::set_generator_value(const source_type   type,
                                          const source_any_id id) noexcept
{
    bitflags<generator::option> flags(integers[generator_tag::i_options]);
    flags.set(generator::option::value_use_source, true);
    integers[generator_tag::i_options] = static_cast<i64>(flags.to_unsigned());

    integers[generator_tag::source_value] = from_source(type, id);
    return *this;
}

parameter& parameter::set_dynamic_queue_ta(const source_type   type,
                                           const source_any_id id) noexcept
{
    integers[dynamic_queue_tag::source_ta] = from_source(type, id);
    return *this;
}

parameter& parameter::set_priority_queue_ta(const source_type   type,
                                            const source_any_id id) noexcept
{
    integers[priority_queue_tag::source_ta] = from_source(type, id);
    return *this;
}

parameter& parameter::set_single_server_queue_ta(
  const source_type   type,
  const source_any_id id) noexcept
{
    integers[single_server_queue_tag::source_ta] = from_source(type, id);
    return *this;
}

parameter& parameter::set_single_server_queue_rate(const real rate) noexcept
{
    reals[single_server_queue_tag::rate] = rate;
    return *this;
}

parameter& parameter::set_logical_memory(const source_type   type,
                                         const source_any_id id,
                                         const i32           size) noexcept
{
    integers[logical_memory_tag::source_content] = from_source(type, id);
    integers[logical_memory_tag::content_size]   = size;
    return *this;
}

parameter& parameter::set_logical_memory(
  const external_source_definition::id id,
  const i32                            size) noexcept
{
    integers[logical_memory_tag::source_content] = ordinal(id);
    integers[logical_memory_tag::content_size]   = size;
    return *this;
}

parameter& parameter::set_table(const source_type   type,
                                const source_any_id id,
                                const i32           points,
                                const table_outside outside) noexcept
{
    integers[table_tag::source_content] = from_source(type, id);
    integers[table_tag::points]         = points;
    integers[table_tag::outside]        = ordinal(outside);
    return *this;
}

parameter& parameter::set_table(const external_source_definition::id id,
                                const i32                            points,
                                const table_outside outside) noexcept
{
    integers[table_tag::source_content] = ordinal(id);
    integers[table_tag::points]         = points;
    integers[table_tag::outside]        = ordinal(outside);
    return *this;
}

parameter& parameter::set_generator_ta_scale(real ta) noexcept
{
    bitflags<generator::option> flags(integers[generator_tag::i_options]);
    flags.set(generator::option::ta_source_scaled, true);

    integers[generator_tag::i_options] = static_cast<i64>(flags.to_unsigned());
    reals[generator_tag::sigma]        = ta;

    return *this;
}

parameter& parameter::set_generator_ta(real ta) noexcept
{
    bitflags<generator::option> flags(integers[generator_tag::i_options]);
    flags.set(generator::option::ta_use_source, false);
    flags.set(generator::option::ta_source_scaled, false);

    integers[generator_tag::i_options] = static_cast<i64>(flags.to_unsigned());
    integers[generator_tag::source_ta] = 0;
    reals[generator_tag::sigma]        = ta;

    return *this;
}

parameter& parameter::set_generator_ta(
  const external_source_definition::id id) noexcept
{
    bitflags<generator::option> flags(integers[generator_tag::i_options]);
    flags.set(generator::option::ta_use_source, true);

    integers[generator_tag::i_options] = static_cast<i64>(flags.to_unsigned());
    integers[generator_tag::source_ta] = ordinal(id);
    return *this;
}

parameter& parameter::set_generator_value(
  const external_source_definition::id id) noexcept
{
    bitflags<generator::option> flags(integers[generator_tag::i_options]);
    flags.set(generator::option::value_use_source, true);
    integers[generator_tag::i_options] = static_cast<i64>(flags.to_unsigned());

    integers[generator_tag::source_value] = ordinal(id);
    return *this;
}

parameter& parameter::set_dynamic_queue_ta(
  const external_source_definition::id id) noexcept
{
    integers[dynamic_queue_tag::source_ta] = ordinal(id);
    return *this;
}

parameter& parameter::set_priority_queue_ta(
  const external_source_definition::id id) noexcept
{
    integers[priority_queue_tag::source_ta] = ordinal(id);
    return *this;
}

parameter& parameter::set_single_server_queue_ta(
  const external_source_definition::id id) noexcept
{
    integers[single_server_queue_tag::source_ta] = ordinal(id);
    return *this;
}

} // namespace irt
