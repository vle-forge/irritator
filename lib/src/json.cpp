// Copyright (c) 2022 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/archiver.hpp>
#include <irritator/core.hpp>
#include <irritator/dot-parser.hpp>
#include <irritator/file.hpp>
#include <irritator/format.hpp>
#include <irritator/helpers.hpp>
#include <irritator/io.hpp>
#include <irritator/modeling-helpers.hpp>
#include <irritator/modeling.hpp>

#include <fmt/format.h>

#include <rapidjson/document.h>
#include <rapidjson/error/en.h>
#include <rapidjson/filereadstream.h>
#include <rapidjson/filewritestream.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/rapidjson.h>
#include <rapidjson/reader.h>
#include <rapidjson/writer.h>

#include <limits>
#include <optional>
#include <string_view>
#include <utility>

#include <cerrno>
#include <cstdint>

using namespace std::literals;

namespace irt {

static constexpr std::string_view grid_wrap_names[] = { "none", "vertical",
                                                        "horizontal", "torus" };

/// The names of `grid_component::wrap` before its renaming, in the same order.
static constexpr std::string_view grid_option_names[] = {
    "none", "row_cylinder", "column_cylinder", "torus"
};

static constexpr std::string_view grid_port_names[] = { "single", "cardinal",
                                                        "offset" };

static constexpr std::string_view grid_neighborhood_names[] = { "four", "eight",
                                                                "six" };

/// The names of `table_outside`, in the same order.
static constexpr std::string_view table_outside_names[] = { "hold", "extend" };

static constexpr std::string_view plot_type_option_names[] = { "none", "line",
                                                               "dash" };

/// The global parameters of a project are in the space of the simulation: the
/// identifiers of components, sources and the ports of the constants differ
/// from the modeling, so these dynamics keep their raw reals and integers.
static constexpr bool is_parameter_written_by_name(
  const dynamics_type type) noexcept
{
    return type != dynamics_type::constant and
           type != dynamics_type::hsm_wrapper and
           type != dynamics_type::simulation_wrapper and
           type != dynamics_type::generator and
           type != dynamics_type::logical_memory and
           type != dynamics_type::qss1_table and
           type != dynamics_type::qss2_table and
           type != dynamics_type::qss3_table;
}

enum class connection_type : u8 {
    internal,
    input,
    output,
    input_pack,
    output_pack
};

struct json_reader {
    project* m_pj = nullptr;

    table<u64, u64>                            model_mapping;
    table<u64, external_source_definition::id> srcs_mapping;

    std::string_view m_path;

    /// The registry of the file read: its references without registry are
    /// searched there first.
    registred_path_id m_reg = undefined<registred_path_id>();

    i64          temp_i64    = 0;
    u64          temp_u64    = 0;
    double       temp_double = 0.0;
    bool         temp_bool   = false;
    vector<char> temp_string;

    std::string_view temp_string_sv() const noexcept
    {
        return std::string_view(temp_string.data(), temp_string.size());
    }

    bool string_equal_to(std::string_view other) const noexcept
    {
        return temp_string_sv() == other;
    }

    small_vector<small_string<255>, 16> stack;

    /// The read failed because a component it depends on is not read yet.
    bool         missing_dependency = false;
    component_id waited_for         = undefined<component_id>();

    // The messages are kept until the end of the read: a read that waits for
    // a dependency is retried later and must not fill the log.
    bool                               has_error = false;
    small_string<255>                  first_error;
    small_string<255>                  first_error_context;
    small_vector<small_string<255>, 8> warnings;
    int                                dropped_warnings = 0;

    template<typename... T>
    void warning(fmt::format_string<T...> fmt, T&&... args) noexcept
    {
        if (warnings.can_alloc(1))
            warnings.emplace_back(format_n<255>(fmt, std::forward<T>(args)...));
        else
            ++dropped_warnings;
    }

    /// Only the first error is kept: the next ones are its consequences.
    template<typename... T>
    bool error(fmt::format_string<T...> fmt, T&&... args) noexcept
    {
        if (not has_error) {
            has_error   = true;
            first_error = format_n<255>(fmt, std::forward<T>(args)...);

            first_error_context.clear();
            for (const auto& e : stack) {
                if (not first_error_context.empty())
                    first_error_context.append(" > ");
                first_error_context.append(e.sv());
            }
        }

        return false;
    }

    template<typename... T>
    bool wait_for(fmt::format_string<T...> fmt, T&&... args) noexcept
    {
        missing_dependency = true;
        return error(fmt, std::forward<T>(args)...);
    }

    void flush_log(const bool success) noexcept
    {
        if (not success and missing_dependency) {
            log(log_level::debug, [&](auto& msg) {
                format(msg, "json {}: {}", m_path, first_error.sv());
            });
            return;
        }

        if (not success)
            log(log_level::error, [&](auto& msg) {
                format(msg, "json error {}: {} (in {})", m_path,
                       first_error.sv(), first_error_context.sv());
            });

        for (const auto& w : warnings)
            log(log_level::warning, [&](auto& msg) {
                format(msg, "json warning {}: {}", m_path, w.sv());
            });

        if (dropped_warnings > 0)
            log(log_level::warning, [&](auto& msg) {
                format(msg, "json warning {}: and {} more", m_path,
                       dropped_warnings);
            });
    }

    project& pj() const noexcept
    {
        debug::ensure(m_pj);
        return *m_pj;
    }

    explicit json_reader(const std::string_view path) noexcept
      : m_path(path)
    {}

    json_reader(project& pj, const std::string_view path) noexcept
      : m_pj(&pj)
      , m_path(path)
    {}

    struct auto_stack {
        auto_stack(json_reader* r_, const std::string_view id) noexcept
          : r(r_)
        {
            fatal::ensure(r->stack.can_alloc(1));
            r->stack.emplace_back(id);
        }

        ~auto_stack() noexcept { r->stack.pop_back(); }

        json_reader* r = nullptr;
    };

    template<typename Function, typename... Args>
    bool for_each_array(const rapidjson::Value& array,
                        Function&&              f,
                        Args&&... args) noexcept
    {
        if (!array.IsArray())
            return error("json value is not an array");

        rapidjson::SizeType i = 0, e = array.GetArray().Size();
        for (; i != e; ++i) {

            if (!std::invoke(std::forward<Function>(f), i, array.GetArray()[i],
                             std::forward<Args>(args)...))
                return false;
        }

        return true;
    }

    template<size_t N, typename Function>
    bool for_members(const rapidjson::Value& val,
                     const std::string_view (&names)[N],
                     Function&& fn) noexcept
    {
        if (!val.IsObject())
            return error("json value is not an object");

        auto       it = val.MemberBegin();
        const auto et = val.MemberEnd();

        while (it != et) {
            const auto x = binary_find(
              std::begin(names), std::end(names),
              std::string_view{ it->name.GetString(),
                                it->name.GetStringLength() });

            if (x == std::end(names)) {
                warning("unknown element {}", it->name.GetString());
            } else {
                if (not std::invoke(std::forward<Function>(fn),
                                    std::distance(std::begin(names), x),
                                    it->value))
                    return false;
            }

            ++it;
        }

        return true;
    }

    template<typename Function, typename... Args>
    bool for_each_member(const rapidjson::Value& val,
                         Function&&              f,
                         Args&&... args) noexcept
    {
        if (!val.IsObject())
            return error("json value is not an object");

        for (auto it = val.MemberBegin(), et = val.MemberEnd(); it != et;
             ++it) {
            if (!std::invoke(std::forward<Function>(f), it->name.GetString(),
                             it->value, std::forward<Args>(args)...))
                return false;
        }

        return true;
    }

    template<typename Function, typename... Args>
    bool for_first_member(const rapidjson::Value& val,
                          std::string_view        name,
                          Function&&              f,
                          Args&&... args) noexcept
    {
        if (!val.IsObject())
            return error("json value is not an object");

        for (auto it = val.MemberBegin(), et = val.MemberEnd(); it != et; ++it)
            if (name == it->name.GetString())
                return std::invoke(std::forward<Function>(f), it->value,
                                   std::forward<Args>(args)...);

        return error("json object member {} not found", name);
    }

    bool read_temp_i64(const rapidjson::Value& val) noexcept
    {
        if (!val.IsInt64())
            return error("missing integer");

        temp_i64 = val.GetInt64();

        return true;
    }

    bool read_temp_bool(const rapidjson::Value& val) noexcept
    {
        if (!val.IsBool())
            return error("missing bool");

        temp_bool = val.GetBool();

        return true;
    }

    bool read_bool(const rapidjson::Value& val, bool& b) noexcept
    {
        if (not read_temp_bool(val))
            return false;

        b = temp_bool;

        return true;
    }

    bool read_temp_u64(const rapidjson::Value& val) noexcept
    {
        if (!val.IsUint64())
            return error("missing u64");

        temp_u64 = val.GetUint64();

        return true;
    }

    bool read_real(const rapidjson::Value& val, double& r) noexcept
    {
        if (val.IsDouble()) {
            r = val.GetDouble();
            return true;
        }

        return error("missing double");
    }

    bool read_temp_real(const rapidjson::Value& val) noexcept
    {
        if (!val.IsDouble())
            return error("missing double");

        temp_double = val.GetDouble();

        return true;
    }

    bool read_temp_string(const rapidjson::Value& val) noexcept
    {
        if (!val.IsString())
            return error("missing string");

        const auto  len = val.GetStringLength();
        const auto* ptr = val.GetString();

        temp_string.assign(ptr, ptr + len);

        return true;
    }

    bool copy_string_to(std::optional<constant::init_type>& type) noexcept
    {
        if (string_equal_to("constant"sv))
            type = constant::init_type::constant;
        else if (string_equal_to("incoming_component_all"sv))
            type = constant::init_type::incoming_component_all;
        else if (string_equal_to("outcoming_component_all"sv))
            type = constant::init_type::outcoming_component_all;
        else if (string_equal_to("incoming_component_n"sv))
            type = constant::init_type::incoming_component_n;
        else if (string_equal_to("outcoming_component_n"sv))
            type = constant::init_type::outcoming_component_n;
        else
            return error("bad constant init type {}", temp_string_sv());

        return true;
    }

    bool copy_string_to(connection_type& type) noexcept
    {
        if (string_equal_to("internal"sv))
            type = connection_type::internal;
        else if (string_equal_to("output"sv))
            type = connection_type::output;
        else if (string_equal_to("input"sv))
            type = connection_type::input;
        else if (string_equal_to("input-pack"sv))
            type = connection_type::input_pack;
        else if (string_equal_to("output-pack"sv))
            type = connection_type::output_pack;
        else
            return error("bad connection type {}", temp_string_sv());

        return true;
    }

    bool copy_string_to(child_type& dst_1, dynamics_type& dst_2) noexcept
    {
        if (string_equal_to("component"sv)) {
            dst_1 = child_type::component;
            return true;
        } else {
            dst_1 = child_type::model;

            if (auto opt = get_dynamics_type(temp_string_sv());
                opt.has_value()) {
                dst_2 = opt.value();
                return true;
            } else {
                return error("bad dynamics type {}", temp_string_sv());
            }
        }
    }

    bool copy_i64_to(grid_component::port_names& dst) noexcept
    {
        if (0 <= temp_i64 && temp_i64 < std::ssize(grid_port_names)) {
            dst = enum_cast<grid_component::port_names>(temp_i64);
            return true;
        }

        return error("bad grid port names {}", temp_i64);
    }

    bool copy_string_to(component_type& dst) noexcept
    {
        if (auto opt = get_component_type(temp_string_sv()); opt.has_value()) {
            dst = opt.value();
            return true;
        }

        return error("bad component type {}", temp_string_sv());
    }

    template<typename Enum, typename Names>
    bool copy_name_to(const Names&           names,
                      Enum&                  out,
                      const std::string_view what) noexcept
    {
        for (std::size_t i = 0; i < std::size(names); ++i) {
            if (string_equal_to(names[i])) {
                out = enum_cast<Enum>(i);
                return true;
            }
        }

        return error("bad {} {}", what, temp_string_sv());
    }

    bool copy_string_to(plot_type_options& type) noexcept
    {
        return copy_name_to(plot_type_option_names, type, "plot type");
    }

    bool copy_string_to(port_option& type) noexcept
    {
        return copy_name_to(port_option_names, type, "port type");
    }

    template<std::size_t Length>
    bool copy_string_to(small_string<Length>& dst) noexcept
    {
        if (std::cmp_less(Length, temp_string.size()))
            return error("string label tool long {} (max: {})",
                         temp_string_sv(), Length);

        dst.assign(temp_string_sv());

        return true;
    }

    template<std::size_t Length>
    bool copy_string_to(std::optional<small_string<Length>>& dst) noexcept
    {
        if (std::cmp_less(Length, temp_string.size()))
            return error("string label tool long {} (max: {})",
                         temp_string_sv(), Length);

        dst = temp_string_sv();

        return true;
    }

    bool copy_real_to(double& dst) const noexcept
    {
        dst = temp_double;

        return true;
    }

    bool copy_time_to(time& dst) const noexcept
    {
        dst = time_domain::from_real(temp_double);

        return true;
    }

    bool copy_i64_to(i64& dst) const noexcept
    {
        dst = temp_i64;

        return true;
    }

    bool copy_i64_to(i32& dst) noexcept
    {
        if (!(INT32_MIN <= temp_i64 && temp_i64 <= INT32_MAX))
            return error("not a 32 bits integer: {}", temp_i64);

        dst = static_cast<i32>(temp_i64);

        return true;
    }

    bool copy_u64_to(u16& dst) noexcept
    {
        if (!(temp_u64 <= UINT16_MAX))
            return error("not a 16 bits unsigned integer: {}", temp_u64);

        dst = static_cast<u16>(temp_u64);

        return true;
    }

    bool copy_u64_to(u8& dst) noexcept
    {
        if (!(temp_u64 <= UINT8_MAX))
            return error("not a 8 bits unsigned integer: {}", temp_u64);

        dst = static_cast<u8>(temp_u64);

        return true;
    }

    bool copy_i64_to(hierarchical_state_machine::action_type& dst) noexcept
    {
        if (!(0 <= temp_i64 &&
              temp_i64 < hierarchical_state_machine::action_type_count))
            return error("bad HSM action type: {}", temp_i64);

        dst = enum_cast<hierarchical_state_machine::action_type>(temp_i64);

        return true;
    }

    bool copy_i64_to(hierarchical_state_machine::condition_type& dst) noexcept
    {
        if (!(0 <= temp_i64 &&
              temp_i64 < hierarchical_state_machine::condition_type_count))
            return error("bad HSM condition type: {}", temp_i64);

        dst = enum_cast<hierarchical_state_machine::condition_type>(temp_i64);

        return true;
    }

    bool copy_i64_to(hierarchical_state_machine::variable& dst) noexcept
    {
        if (!(0 <= temp_i64 &&
              temp_i64 < hierarchical_state_machine::variable_count))
            return error("bad HSM variable type: {}", temp_i64);

        dst = enum_cast<hierarchical_state_machine::variable>(temp_i64);

        return true;
    }

    template<typename T>
    bool require(const std::optional<T>& v, std::string_view name) noexcept
    {
        return v.has_value() or error("missing element {}", name);
    }

    bool copy_real_to(std::optional<double>& dst) noexcept
    {
        dst = temp_double;
        return true;
    }

    bool copy_u64_to(std::optional<u8>& dst) noexcept
    {
        if (!(temp_u64 <= UINT8_MAX))
            return error("bad 8 bits unsigned integer: {}", temp_u64);

        dst = static_cast<u8>(temp_u64);
        return true;
    }

    bool copy_u64_to(std::optional<u64>& dst) noexcept
    {
        dst = temp_u64;
        return true;
    }

    bool copy_i64_to(std::optional<i32>& dst) noexcept
    {
        if (!(INT32_MIN <= temp_i64 && temp_i64 <= INT32_MAX))
            return error("bad 32 bits integer: {}", temp_i64);

        dst = static_cast<int>(temp_i64);
        return true;
    }

    bool copy_real_to(float& dst) const noexcept
    {
        dst = static_cast<float>(temp_double);
        return true;
    }

    bool project_global_parameters_can_alloc(std::integral auto i) noexcept
    {
        if (not pj().parameters.can_alloc(i) and
            not pj().parameters.grow<3, 2>(1))
            return error("can not allocate more global parameters (max: {})",
                         pj().parameters.capacity());

        return true;
    }

    bool project_variable_observers_can_alloc(std::integral auto i) noexcept
    {
        if (not pj().variable_observers.can_alloc(i) and
            not pj().variable_observers.grow<2, 1>())
            return error("can not allocate more variable observers (max: {})",
                         pj().variable_observers.capacity());

        return true;
    }

    bool project_graph_observers_can_alloc(std::integral auto i) noexcept
    {
        if (not pj().graph_observers.can_alloc(i) and
            not pj().graph_observers.grow<2, 1>())
            return error("can not allocate more graph observers (max: {})",
                         pj().graph_observers.capacity());

        return true;
    }

    bool project_memory_observers_can_alloc(std::integral auto i) noexcept
    {
        if (not pj().memory_observers.can_alloc(i) and
            not pj().memory_observers.grow<2, 1>())
            return error("can not allocate more memory observers (max: {})",
                         pj().memory_observers.capacity());

        return true;
    }

    bool project_grid_observers_can_alloc(std::integral auto i) noexcept
    {
        if (not pj().grid_observers.can_alloc(i) and
            not pj().grid_observers.grow<2, 1>())
            return error("can not allocate more grid observers (max: {})",
                         pj().grid_observers.capacity());

        return true;
    }

    bool generic_can_alloc(generic_component& compo,
                           std::integral auto i) noexcept
    {
        if (not compo.grow_children(static_cast<int>(i)))
            return error(
              "can not allocate more child in generic component (max: {})",
              compo.children.capacity());

        return true;
    }

    bool is_double_greater_than(double excluded_min) noexcept
    {
        if (temp_double <= excluded_min)
            return error("bad real greater than {} > {}", temp_double,
                         excluded_min);

        return true;
    }

    bool is_double_greater_equal_than(double included_min) noexcept
    {
        if (temp_double < included_min)
            return error("bad real greater or equal {} >= {}", temp_double,
                         included_min);

        return true;
    }

    bool is_i64_less_than(int excluded_max) noexcept
    {
        if (temp_i64 >= excluded_max)
            return error("bad integer less than {} < {}", temp_i64,
                         excluded_max);

        return true;
    }

    bool is_i64_greater_equal_than(int included_min) noexcept
    {
        if (temp_i64 < included_min)
            return error("bad integer greater or equal {} >= {}", temp_i64,
                         included_min);

        return true;
    }

    bool is_value_array_size_equal(const rapidjson::Value& val, int to) noexcept
    {
        debug::ensure(val.IsArray());

        if (std::cmp_equal(val.GetArray().Size(), to))
            return true;

        return error("bad number of elements in array (expected {})", to);
    }

    bool is_value_array(const rapidjson::Value& val) noexcept
    {
        if (!val.IsArray())
            return error("value is not an array");

        return true;
    }

    bool copy_array_size(const rapidjson::Value& val, i64& dst) noexcept
    {
        debug::ensure(val.IsArray());

        dst = static_cast<i64>(val.GetArray().Size());

        return true;
    }

    bool is_value_array_size_less(const rapidjson::Value& val,
                                  std::integral auto      i) noexcept
    {
        debug::ensure(val.IsArray());

        if (std::cmp_less(val.GetArray().Size(), i))
            return true;

        return error("too many elements in array ({} vs {})", i,
                     val.GetArray().Size());
    }

    bool is_value_object(const rapidjson::Value& val) noexcept
    {
        if (!val.IsObject())
            return error("json value is not an object");

        return true;
    }

    bool affect_configurable_to(bitflags<child_flags>& flag) const noexcept
    {
        flag.set(child_flags::configurable, temp_bool);

        return true;
    }

    bool affect_observable_to(bitflags<child_flags>& flag) const noexcept
    {
        flag.set(child_flags::observable, temp_bool);

        return true;
    }

    template<typename Tag>
    bool read_dynamics(const rapidjson::Value& /*val*/,
                       Tag,
                       parameter& /*p*/) noexcept
    {
        return true;
    }

    /// A bound not written is infinite: JSON has no infinite number.
    bool read_dynamics(const rapidjson::Value& val,
                       bounded_integrator_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics bounded integrator");

        constexpr auto inf = std::numeric_limits<real>::infinity();

        p.reals[bounded_integrator_tag::lower] = -inf;
        p.reals[bounded_integrator_tag::upper] = inf;

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("X"sv == name)
                  return read_real(value, p.reals[bounded_integrator_tag::X]);
              if ("dQ"sv == name)
                  return read_real(value, p.reals[bounded_integrator_tag::dQ]);
              if ("lower"sv == name)
                  return read_real(value,
                                   p.reals[bounded_integrator_tag::lower]);
              if ("upper"sv == name)
                  return read_real(value,
                                   p.reals[bounded_integrator_tag::upper]);

              return error("unknown element");
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       table_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics table");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("source-id"sv == name)
                  return read_temp_u64(value) and
                         copy_source_to_parameter(
                           p.integers[table_tag::source_content]);

              if ("points"sv == name)
                  return read_temp_i64(value) and
                         copy_i64_to(p.integers[table_tag::points]);

              if ("outside"sv == name) {
                  if (not read_temp_string(value))
                      return false;

                  const std::string_view str(temp_string.data(),
                                             temp_string.size());

                  for (auto i = 0; i != length(table_outside_names); ++i) {
                      if (str == table_outside_names[i]) {
                          p.integers[table_tag::outside] = i;
                          return true;
                      }
                  }

                  return error("unknown table outside option");
              }

              return error("unknown element");
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       qss_integrator_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics qss integrator");

        static constexpr std::string_view n[] = { "X", "dQ" };

        return for_members(val, n, [&](auto idx, const auto& value) noexcept {
            switch (idx) {
            case 0:
                return read_real(value, p.reals[qss_integrator_tag::X]);
            case 1:
                return read_real(value, p.reals[qss_integrator_tag::dQ]);
            default:
                return error("unknown element");
            }
        });
    }

    bool copy_string_to(priority_selection& type) noexcept
    {
        return copy_name_to(priority_selection_names, type,
                            "priority selection");
    }

    bool copy_string_to(fifo_overflow& type) noexcept
    {
        return copy_name_to(fifo_overflow_names, type, "fifo overflow");
    }

    /// Reads the members of the fifo of the queues.
    /// @return std::nullopt if @a name is not a member of the fifo.
    std::optional<bool> read_fifo(const std::string_view  name,
                                  const rapidjson::Value& value,
                                  parameter&              p) noexcept
    {
        if ("overflow"sv == name) {
            auto overflow = fifo_overflow::grow;
            return read_temp_string(value) && copy_string_to(overflow) &&
                   copy(ordinal(overflow), p.integers[queue_tag::i_overflow]);
        }

        if ("capacity"sv == name)
            return read_temp_i64(value) && is_i64_greater_equal_than(1) &&
                   is_i64_less_than(std::numeric_limits<i32>::max()) &&
                   copy_i64_to(p.integers[queue_tag::i_capacity]);

        return std::nullopt;
    }

    template<std::size_t PortNumber>
    bool read_priority(const rapidjson::Value& val, parameter& p) noexcept
    {
        static constexpr std::string_view n[] = { "selection-0", "selection-1",
                                                  "selection-2",
                                                  "selection-3" };

        return for_members(
          val, n, [&](const auto idx, const auto& value) noexcept -> bool {
              if (std::cmp_greater_equal(idx, PortNumber))
                  return error("unknown element");

              auto type = priority_selection::maximum;
              return read_temp_string(value) && copy_string_to(type) &&
                     copy(ordinal(type), p.integers[idx]);
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       qss_priority_2_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics qss priority 2");
        return read_priority<2>(val, p);
    }

    bool read_dynamics(const rapidjson::Value& val,
                       qss_priority_3_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics qss priority 3");
        return read_priority<3>(val, p);
    }

    bool read_dynamics(const rapidjson::Value& val,
                       qss_priority_4_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics qss priority 4");
        return read_priority<4>(val, p);
    }

    bool read_dynamics(const rapidjson::Value& val,
                       qss_wsum_2_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics qss wsum 2");

        static constexpr std::string_view n[] = { "coeff-0", "coeff-1" };

        return for_members(
          val, n, [&](const auto idx, const auto& value) noexcept -> bool {
              switch (idx) {
              case 0:
                  return read_real(value, p.reals[qss_wsum_2_tag::coeff1]);
              case 1:
                  return read_real(value, p.reals[qss_wsum_2_tag::coeff2]);
              default:
                  return true;
              }
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       qss_wsum_3_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics qss wsum 3");

        static constexpr std::string_view n[] = { "coeff-0", "coeff-1",
                                                  "coeff-2" };

        return for_members(
          val, n, [&](const auto idx, const auto& value) noexcept -> bool {
              switch (idx) {
              case 0:
                  return read_real(value, p.reals[qss_wsum_3_tag::coeff1]);
              case 1:
                  return read_real(value, p.reals[qss_wsum_3_tag::coeff2]);
              case 2:
                  return read_real(value, p.reals[qss_wsum_3_tag::coeff3]);
              default:
                  return true;
              }
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       qss_wsum_4_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics qss wsum 4");

        static constexpr std::string_view n[] = { "coeff-0", "coeff-1",
                                                  "coeff-2", "coeff-3" };

        return for_members(
          val, n, [&](const auto idx, const auto& value) noexcept -> bool {
              switch (idx) {
              case 0:
                  return read_real(value, p.reals[qss_wsum_4_tag::coeff1]);
              case 1:
                  return read_real(value, p.reals[qss_wsum_4_tag::coeff2]);
              case 2:
                  return read_real(value, p.reals[qss_wsum_4_tag::coeff3]);
              case 3:
                  return read_real(value, p.reals[qss_wsum_4_tag::coeff4]);
              default:
                  return true;
              }
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       qss_compare_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics compare");

        static constexpr std::string_view n[] = { "a-less-b", "not-a-less-b" };

        return for_members(val, n, [&](auto idx, const auto& value) noexcept {
            switch (idx) {
            case 0:
                return read_real(value, p.reals[qss_compare_tag::equal]);
            case 1:
                return read_real(value, p.reals[qss_compare_tag::not_equal]);

            default:
                return true;
            }
        });
    }

    bool copy_string_to(counter::observation_type& type) noexcept
    {
        return copy_name_to(counter::observation_type_names, type,
                            "counter observation type");
    }

    bool read_dynamics(const rapidjson::Value& val,
                       counter_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics counter");

        auto type = counter::observation_type{};

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("observation-type"sv == name)
                  return read_temp_string(value) && copy_string_to(type) &&
                         copy(ordinal(type),
                              p.integers[counter_tag::i_obs_type]);

              return error("unknown element");
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       queue_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics queue");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("ta"sv == name)
                  return read_temp_real(value) && is_double_greater_than(0.0) &&
                         copy_real_to(p.reals[queue_tag::sigma]);

              if (const auto ret = read_fifo(name, value, p))
                  return *ret;

              return error("unknown element");
          });
    }

    bool copy_to_source_type(source_type& type) noexcept
    {
        if (string_equal_to("constant"sv))
            type = source_type::constant;
        else if (string_equal_to("binary-file"sv))
            type = source_type::binary_file;
        else if (string_equal_to("text-file"sv))
            type = source_type::text_file;
        else if (string_equal_to("random"sv))
            type = source_type::random;
        else
            return error("bad source type {}", temp_string_sv());

        return true;
    }

    bool copy_source_to_parameter(i64& param) noexcept
    {
        auto id = undefined<external_source_definition::id>();

        return cache_srcs_mapping_get(temp_u64, id) and
               copy(ordinal(id), param);
    }

    bool read_dynamics(const rapidjson::Value& val,
                       dynamic_queue_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics_dynamic_queue");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("source-id"sv == name)
                  return read_temp_u64(value) &&
                         copy_source_to_parameter(
                           p.integers[dynamic_queue_tag::source_ta]);

              if (const auto ret = read_fifo(name, value, p))
                  return *ret;

              return error("unknown element");
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       single_server_queue_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics single server queue");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("source-id"sv == name)
                  return read_temp_u64(value) &&
                         copy_source_to_parameter(
                           p.integers[single_server_queue_tag::source_ta]);

              if ("rate"sv == name)
                  return read_temp_real(value) && is_double_greater_than(0.0) &&
                         copy_real_to(p.reals[single_server_queue_tag::rate]);

              if (const auto ret = read_fifo(name, value, p))
                  return *ret;

              return error("unknown element");
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       priority_queue_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics priority queue");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("source-id"sv == name)
                  return read_temp_u64(value) &&
                         copy_source_to_parameter(
                           p.integers[priority_queue_tag::source_ta]);

              if (const auto ret = read_fifo(name, value, p))
                  return *ret;

              return error("unknown element");
          });
    }

    bool copy_to_generator_options(bool ta_use_source,
                                   bool value_use_source,
                                   bool ta_source_scaled,
                                   i64& options) noexcept
    {
        bitflags<generator::option> flags;

        if (ta_use_source)
            flags.set(generator::option::ta_use_source);
        if (value_use_source)
            flags.set(generator::option::value_use_source);
        if (ta_use_source and ta_source_scaled)
            flags.set(generator::option::ta_source_scaled);

        options = static_cast<i64>(flags.to_unsigned());

        return true;
    }

    bool read_dynamics(const rapidjson::Value& val,
                       generator_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics generator");

        auto ta_use_source    = false;
        auto value_use_source = false;
        auto ta_source_scaled = false;

        return for_each_member(
                 val,
                 [&](const auto name, const auto& value) noexcept -> bool {
                     if ("ta-is-external"sv == name)
                         return read_bool(value, ta_use_source);

                     if ("value-is-external"sv == name)
                         return read_bool(value, value_use_source);

                     if ("ta-is-scaled"sv == name)
                         return read_bool(value, ta_source_scaled);

                     if ("source-ta-id"sv == name)
                         return read_temp_u64(value) &&
                                copy_source_to_parameter(
                                  p.integers[generator_tag::source_ta]);

                     if ("source-value-id"sv == name)
                         return read_temp_u64(value) &&
                                copy_source_to_parameter(
                                  p.integers[generator_tag::source_value]);

                     if ("sigma"sv == name)
                         return read_temp_real(value) and
                                copy_real_to(p.reals[generator_tag::sigma]);

                     if ("value"sv == name)
                         return read_temp_real(value) and
                                copy_real_to(p.reals[generator_tag::value]);

                     return error("unknown element");
                 }) and
               copy_to_generator_options(ta_use_source, value_use_source,
                                         ta_source_scaled,
                                         p.integers[generator_tag::i_options]);
    }

    bool copy_string_to_constant_port(component&                compo,
                                      const constant::init_type type,
                                      i64&                      p) noexcept

    {
        if (type != constant::init_type::incoming_component_n and
            type != constant::init_type::outcoming_component_n)
            return error("constant port not necessary");

        const auto port = type == constant::init_type::incoming_component_n
                            ? compo.get_or_add_x(temp_string_sv())
                            : compo.get_or_add_y(temp_string_sv());

        p = ordinal(port);

        return true;
    }

    bool read_modeling_dynamics(const rapidjson::Value& val,
                                component&              compo,
                                constant_tag,
                                parameter& p) noexcept
    {
        auto_stack a(this, "dynamics constant");

        std::optional<constant::init_type> type;

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("value"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[constant_tag::value]);

              if ("offset"sv == name)
                  return read_temp_real(value) &&
                         is_double_greater_equal_than(0.0) &&
                         copy_real_to(p.reals[constant_tag::offset]);

              if ("type"sv == name)
                  return read_temp_string(value) && copy_string_to(type) &&
                         copy(ordinal(*type), p.integers[constant_tag::i_type]);

              if ("port"sv == name and type.has_value())
                  return read_temp_string(value) &&
                         copy_string_to_constant_port(
                           compo, *type, p.integers[constant_tag::i_port]);

              return true;
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       qss_cross_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics qss cross");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("threshold"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[qss_cross_tag::threshold]);
              if ("up"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[qss_cross_tag::up_value]);
              if ("bottom"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[qss_cross_tag::bottom_value]);

              return true;
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       sample_hold_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics sample_hold_tag");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("ts"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[sample_hold_tag::ts]);

              return error("unknown element");
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       quantizer_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics quantizer_tag");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("step"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[quantizer_tag::step]);

              return error("unknown element");
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       integrate_and_fire_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics integrate_and_fire_tag");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("threshold"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(
                           p.reals[integrate_and_fire_tag::threshold]);

              return error("unknown element");
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       threshold_crossing_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics threshold_crossing_tag");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("threshold"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[threshold_crossing_tag::level]);

              return error("unknown element");
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       pwm_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics pwm");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("period"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[pwm_tag::period]);
              if ("amplitude"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[pwm_tag::amplitude]);

              return error("unknown element");
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       saturation_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics saturation_tag");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("lower"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[saturation_tag::lower]);
              if ("upper"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[saturation_tag::upper]);

              return error("unknown element");
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       dead_zone_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics dead_zone_tag");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("lower"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[dead_zone_tag::lower]);
              if ("upper"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[dead_zone_tag::upper]);

              return error("unknown element");
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       hysteresis_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics hysteresis_tag");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("lower"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[hysteresis_tag::lower]);
              if ("upper"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[hysteresis_tag::upper]);
              if ("out-low"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[hysteresis_tag::out_low]);
              if ("out-high"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[hysteresis_tag::out_high]);

              return error("unknown element");
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       wrap_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics wrap_tag");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("origin"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[wrap_tag::origin]);
              if ("modulo"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[wrap_tag::modulo]);

              return error("unknown element");
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       qss_power_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics qss power");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("n"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[qss_power_tag::exponent]);

              return error("unknown element");
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       qss_gain_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics qss gain");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("k"sv == name)
                  return read_temp_real(value) &&
                         copy_real_to(p.reals[qss_gain_tag::k]);

              return error("unknown element");
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       logical_memory_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics logical memory");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("source-content-id"sv == name)
                  return read_temp_u64(value) and
                         copy_source_to_parameter(
                           p.integers[logical_memory_tag::source_content]);

              if ("content-size"sv == name)
                  return read_temp_i64(value) and
                         copy_i64_to(
                           p.integers[logical_memory_tag::content_size]);

              return error("unknown element");
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       logical_clock_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics logical clock");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("period"sv == name)
                  return read_real(value, p.reals[logical_clock_tag::period]);

              if ("offset"sv == name)
                  return read_real(value, p.reals[logical_clock_tag::offset]);

              return error("unknown element");
          });
    }

    bool read_dynamics(const rapidjson::Value& val,
                       time_func_tag,
                       parameter& p) noexcept
    {
        auto_stack a(this, "dynamics time func");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("function"sv == name)
                  return read_temp_string(value) &&
                         copy_string_to_time_function(
                           p.integers[time_func_tag::i_type]);

              if ("offset"sv == name)
                  return read_real(value, p.reals[time_func_tag::offset]);

              if ("timestep"sv == name)
                  return read_real(value, p.reals[time_func_tag::timestep]);

              return error("unknown element");
          });
    }

    bool copy_string_to_time_function(i64& type) noexcept
    {
        if (string_equal_to("time"sv))
            type = 0;
        else if (string_equal_to("square"sv))
            type = 1;
        else if (string_equal_to("sin"sv))
            type = 2;
        else
            return error("bad time function {}", temp_string_sv());

        return true;
    }

    bool read_hsm_condition_action(
      const rapidjson::Value&                       val,
      hierarchical_state_machine::condition_action& s) noexcept
    {
        auto_stack          a(this, "dynamics hsm condition action");
        std::optional<u8>   port;
        std::optional<u8>   mask;
        std::optional<i32>  i;
        std::optional<real> f;

        auto ret = for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("var-1"sv == name)
                  return read_temp_i64(value) && is_i64_greater_equal_than(0) &&
                         is_i64_less_than(
                           hierarchical_state_machine::variable_count) &&
                         copy_i64_to(s.var1);

              if ("var-2"sv == name)
                  return read_temp_i64(value) && is_i64_greater_equal_than(0) &&
                         is_i64_less_than(
                           hierarchical_state_machine::variable_count) &&
                         copy_i64_to(s.var2);

              if ("type"sv == name)
                  return read_temp_i64(value) && is_i64_greater_equal_than(0) &&
                         is_i64_less_than(
                           hierarchical_state_machine::condition_type_count) &&
                         copy_i64_to(s.type);

              if ("port"sv == name)
                  return read_temp_u64(value) && copy_u64_to(port);

              if ("mask"sv == name)
                  return read_temp_u64(value) && copy_u64_to(mask);

              if ("constant-i"sv == name)
                  return read_temp_i64(value) && copy_i64_to(i);

              if ("constant-r"sv == name)
                  return read_temp_real(value) && copy_real_to(f);

              return error("unknown element");
          });

        if (not ret)
            return ret;

        if (port.has_value() and mask.has_value())
            s.set(*port, *mask);
        else if (i.has_value())
            s.constant.i = *i;
        else if (f.has_value())
            s.constant.f = static_cast<float>(*f);

        return true;
    }

    bool read_hsm_state_action(
      const rapidjson::Value&                   val,
      hierarchical_state_machine::state_action& s) noexcept
    {
        auto_stack          a(this, "dynamics hsm state action");
        std::optional<i32>  i;
        std::optional<real> f;

        auto ret = for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("var-1"sv == name)
                  return read_temp_i64(value) && is_i64_greater_equal_than(0) &&
                         is_i64_less_than(
                           hierarchical_state_machine::variable_count) &&
                         copy_i64_to(s.var1);

              if ("var-2"sv == name)
                  return read_temp_i64(value) && is_i64_greater_equal_than(0) &&
                         is_i64_less_than(
                           hierarchical_state_machine::variable_count) &&
                         copy_i64_to(s.var2);

              if ("type"sv == name)
                  return read_temp_i64(value) && is_i64_greater_equal_than(0) &&
                         is_i64_less_than(
                           hierarchical_state_machine::action_type_count) &&
                         copy_i64_to(s.type);

              if ("constant-i"sv == name)
                  return read_temp_i64(value) && copy_i64_to(i);

              if ("constant-r"sv == name)
                  return read_temp_real(value) && copy_real_to(f);

              return error("unknown element");
          });

        if (not ret)
            return ret;

        if (i.has_value())
            s.constant.i = *i;
        else if (f.has_value())
            s.constant.f = static_cast<float>(*f);

        return true;
    }

    bool read_hsm_state(
      const rapidjson::Value&                                      val,
      std::array<hierarchical_state_machine::state,
                 hierarchical_state_machine::max_number_of_state>& states,
      std::array<name_str, hierarchical_state_machine::max_number_of_state>&
        names,
      std::array<position, hierarchical_state_machine::max_number_of_state>&
        positions) noexcept
    {
        auto_stack a(this, "dynamics hsm state");

        std::optional<int>                id;
        hierarchical_state_machine::state s;
        name_str                          state_name;
        position                          pos;

        if (not for_each_member(
              val, [&](const auto name, const auto& value) noexcept -> bool {
                  if ("id"sv == name)
                      return read_temp_i64(value) and copy_i64_to(id);

                  if ("name"sv == name)
                      return read_temp_string(value) and
                             copy_string_to(state_name);

                  if ("enter"sv == name)
                      return read_hsm_state_action(value, s.enter_action);

                  if ("exit"sv == name)
                      return read_hsm_state_action(value, s.exit_action);

                  if ("if"sv == name)
                      return read_hsm_state_action(value, s.if_action);

                  if ("else"sv == name)
                      return read_hsm_state_action(value, s.else_action);

                  if ("condition"sv == name)
                      return read_hsm_condition_action(value, s.condition);

                  if ("if-transition"sv == name)
                      return read_temp_u64(value) &&
                             copy_u64_to(s.if_transition);

                  if ("else-transition"sv == name)
                      return read_temp_u64(value) &&
                             copy_u64_to(s.else_transition);

                  if ("super-id"sv == name)
                      return read_temp_u64(value) && copy_u64_to(s.super_id);

                  if ("sub-id"sv == name)
                      return read_temp_u64(value) && copy_u64_to(s.sub_id);

                  if ("x"sv == name)
                      return read_temp_real(value) && copy_real_to(pos.x);

                  if ("y"sv == name)
                      return read_temp_real(value) && copy_real_to(pos.y);

                  return error("unknown element");
              }))
            return false;

        if (not id.has_value())
            return error("missing hsm state id");

        if (not(0 <= *id and
                *id < hierarchical_state_machine::max_number_of_state))
            return error("bad hsm state id {}", *id);

        states[*id]    = s;
        names[*id]     = state_name;
        positions[*id] = pos;

        return true;
    }

    bool read_hsm_states(
      const rapidjson::Value&                                      val,
      std::array<hierarchical_state_machine::state,
                 hierarchical_state_machine::max_number_of_state>& states,
      std::array<name_str, hierarchical_state_machine::max_number_of_state>&
        names,
      std::array<position, hierarchical_state_machine::max_number_of_state>&
        positions) noexcept
    {
        auto_stack a(this, "dynamics hsm states");

        return for_each_array(
          val, [&](const auto /*i*/, const auto& value) noexcept -> bool {
              return read_hsm_state(value, states, names, positions);
          });
    }

    bool try_modeling_copy_component_id(const file_access&      files,
                                        const component_access& ids,
                                        const std::string_view  reg,
                                        const std::string_view  dir,
                                        const std::string_view  file,
                                        component_id&           c_id) noexcept
    {
        auto_stack a(this, "try modeling copy component id");

        const auto  file_id = files.find_file(reg, dir, file, m_reg);
        const auto* f       = files.file_paths.try_to_get(file_id);
        if (not f)
            return error("unknown component file in {} / {} / {}", reg, dir,
                         file);

        const auto compo_id = [&]() -> component_id {
            for (const auto id : ids)
                if (ids.component_file_paths[id].file == file_id)
                    return id;

            return undefined<component_id>();
        }();

        if (not ids.exists(compo_id))
            return error("unknown component in {} / {} / {}", reg, dir, file);

        const auto& c = ids.components[compo_id];
        if (not is_loaded(c.file_status)) {
            waited_for = compo_id;
            return wait_for("waiting for the component {}{}{}/{}", reg,
                            reg.empty() ? "" : ":", dir, file);
        }

        c_id = compo_id;

        return true;
    }

    bool copy_string_to_simluation_wrapper_type(i64& p) noexcept
    {
        const auto* result = binary_find(
          std::begin(simulation_wrapper::run_type_names),
          std::end(simulation_wrapper::run_type_names), temp_string_sv());

        if (result == std::end(simulation_wrapper::run_type_names))
            return error("bad simulation wrapper run type {}",
                         temp_string_sv());

        p = static_cast<i64>(std::distance(
          std::begin(simulation_wrapper::run_type_names), result));

        return true;
    }

    bool read_modeling_dynamics(const rapidjson::Value& val,
                                const file_access&      files,
                                const component_access& ids,
                                simulation_wrapper_tag,
                                parameter& p) noexcept
    {
        auto_stack a(this, "dynamics simulation wrapper");

        static constexpr std::string_view n[] = { "factors", "run-type",
                                                  "selections", "sim" };

        const auto ret = for_members(
          val, n, [&](auto idx, const auto& value) noexcept {
              switch (idx) {
              case 0:
                  return read_temp_i64(value) &&
                         copy_i64_to(
                           p.integers[simulation_wrapper_tag::factors]);

              case 1:
                  return read_temp_string(value) &&
                         copy_string_to_simluation_wrapper_type(
                           p.integers[simulation_wrapper_tag::run]);

              case 2:
                  return read_temp_i64(value) &&
                         copy_i64_to(
                           p.integers[simulation_wrapper_tag::selections]);

              case 3: {
                  auto c = undefined<component_id>();
                  if (read_component_path(value, files, ids, c)) {
                      p.integers[simulation_wrapper_tag::id] = static_cast<i64>(
                        c);
                      return true;
                  }
                  return false;
              }

              default:
                  return error("unknown element");
              }
          });

        return ret;
    }

    bool read_modeling_dynamics(const rapidjson::Value& val,
                                const file_access&      files,
                                const component_access& ids,
                                hsm_wrapper_tag,
                                parameter& p) noexcept
    {
        auto_stack a(this, "dynamics hsm");

        static constexpr std::string_view n[] = { "hsm",    "i1", "i2",
                                                  "r1",     "r2", "source-id",
                                                  "timeout" };

        return for_members(val, n, [&](auto idx, const auto& value) noexcept {
            switch (idx) {
            case 0: {
                component_id c;
                if (read_component_path(value, files, ids, c)) {
                    p.integers[hsm_wrapper_tag::id] = static_cast<i64>(c);
                    return true;
                }

                p.integers[hsm_wrapper_tag::id] = 0;
                return false;
            }
            case 1:
                return read_temp_i64(value) &&
                       copy_i64_to(p.integers[hsm_wrapper_tag::i1]);
            case 2:
                return read_temp_i64(value) &&
                       copy_i64_to(p.integers[hsm_wrapper_tag::i2]);
            case 3:
                return read_temp_real(value) &&
                       copy_real_to(p.reals[hsm_wrapper_tag::r1]);
            case 4:
                return read_temp_real(value) &&
                       copy_real_to(p.reals[hsm_wrapper_tag::r2]);
            case 5:
                return read_temp_u64(value) &&
                       copy_source_to_parameter(
                         p.integers[hsm_wrapper_tag::source_value]);
            case 6:
                return read_temp_real(value) &&
                       copy_real_to(p.reals[hsm_wrapper_tag::timer]);
            default:
                return error("unknown element");
            }
        });
    }

    ////

    template<std::integral T, std::integral R>
    bool copy(T from, R& to) noexcept
    {
        if (std::cmp_greater_equal(from, std::numeric_limits<R>::min()) &&
            std::cmp_less_equal(from, std::numeric_limits<R>::max())) {
            to = from;
            return true;
        }

        return error("integer convertion error");
    }

    bool fix_child_name(generic_component&        generic,
                        generic_component::child& c) noexcept
    {
        if (c.flags[child_flags::configurable] or
            c.flags[child_flags::observable]) {
            const auto id  = generic.children.get_id(c);
            const auto idx = get_index(id);

            if (generic.children_names[idx].empty())
                generic.children_names[idx] = generic.make_unique_name_id(id);
        }

        return true;
    }

    bool read_child(const rapidjson::Value&   val,
                    generic_component&        generic,
                    generic_component::child& c,
                    child_id                  c_id) noexcept
    {
        auto_stack a(this, "child");

        std::optional<u64> id;

        return for_each_member(
                 val,
                 [&](const auto name, const auto& value) noexcept -> bool {
                     if ("id"sv == name)
                         return read_temp_u64(value) && copy_u64_to(id);
                     if ("x"sv == name)
                         return read_temp_real(value) and
                                copy_real_to(
                                  generic.children_positions[c_id].x);
                     if ("y"sv == name)
                         return read_temp_real(value) and
                                copy_real_to(
                                  generic.children_positions[c_id].y);
                     if ("name"sv == name)
                         return read_temp_string(value) and
                                copy_string_to(generic.children_names[c_id]);
                     if ("configurable"sv == name)
                         return read_temp_bool(value) and
                                affect_configurable_to(c.flags);
                     if ("observable"sv == name)
                         return read_temp_bool(value) and
                                affect_observable_to(c.flags);

                     return true;
                 }) &&
               require(id, "id") &&
               cache_model_mapping_add(*id, ordinal(c_id)) &&
               fix_child_name(generic, c);
    }

    bool read_child_model_dynamics(const rapidjson::Value&   val,
                                   const file_access&        files,
                                   const component_access&   ids,
                                   component&                compo,
                                   generic_component&        gen,
                                   generic_component::child& c) noexcept
    {
        auto_stack a(this, "child model dynamics");

        const auto c_id  = gen.children.get_id(c);
        const auto c_idx = get_index(c_id);

        auto& param = gen.children_parameters[c_idx];
        param.clear();

        return for_first_member(
          val, "dynamics"sv, [&](const auto& value) noexcept -> bool {
              return dispatch(
                c.id.mdl_type,
                [&]<typename Tag>(const Tag tag) noexcept -> bool {
                    if constexpr (std::is_same_v<Tag, hsm_wrapper_tag>) {
                        return read_modeling_dynamics(value, files, ids, tag,
                                                      param);
                    } else if constexpr (std::is_same_v<
                                           Tag, simulation_wrapper_tag>) {
                        return read_modeling_dynamics(value, files, ids, tag,
                                                      param);
                    } else if constexpr (std::is_same_v<Tag, constant_tag>) {
                        return read_modeling_dynamics(value, compo, tag, param);
                    } else {
                        return read_dynamics(value, tag, param);
                    }
                });
          });
    }

    bool read_child_model(const rapidjson::Value&   val,
                          const file_access&        files,
                          const component_access&   ids,
                          component&                compo,
                          generic_component&        gen,
                          const dynamics_type       type,
                          generic_component::child& c) noexcept
    {
        auto_stack a(this, "child model");

        c.type        = child_type::model;
        c.id.mdl_type = type;

        return read_child_model_dynamics(val, files, ids, compo, gen, c);
    }

    bool read_component_path(const rapidjson::Value& val,
                             const file_access&      files,
                             const component_access& ids,
                             component_id&           c_id) noexcept
    {
        auto_stack a(this, "component path");

        name_str           reg_name;
        directory_path_str dir_path;
        file_path_str      file_path;

        return for_each_member(
                 val,
                 [&](const auto name, const auto& value) noexcept -> bool {
                     if ("path"sv == name)
                         return read_temp_string(value) &&
                                copy_string_to(reg_name);

                     if ("directory"sv == name)
                         return read_temp_string(value) &&
                                copy_string_to(dir_path);

                     if ("file"sv == name)
                         return read_temp_string(value) &&
                                copy_string_to(file_path);

                     return true;
                 }) &&
               try_modeling_copy_component_id(files, ids, reg_name.sv(),
                                              dir_path.sv(), file_path.sv(),
                                              c_id);
    }

    bool dispatch_child_component_type(const rapidjson::Value& val,
                                       const file_access&      files,
                                       const component_access& ids,
                                       component_type          type,
                                       component_id&           c_id) noexcept
    {
        auto_stack a(this, "dispatch child component type");

        switch (type) {
        case component_type::none:
            return true;

        case component_type::generic:
        case component_type::grid:
        case component_type::graph:
        case component_type::hsm:
            return read_component_path(val, files, ids, c_id);

        case component_type::simulation:
            break;
        }

        return error("unknown element");
    }

    bool read_child_component(const rapidjson::Value& val,
                              const file_access&      files,
                              const component_access& ids,
                              component_id&           c_id) noexcept
    {
        auto_stack a(this, "read child component");

        component_type type = component_type::none;

        return for_first_member(
          val, "component-type", [&](const auto& value) noexcept -> bool {
              return read_temp_string(value) && copy_string_to(type) &&
                     dispatch_child_component_type(val, files, ids, type, c_id);
          });
    }

    bool dispatch_child_component_or_model(const rapidjson::Value&   val,
                                           const file_access&        files,
                                           const component_access&   ids,
                                           component&                compo,
                                           generic_component&        generic,
                                           dynamics_type             d_type,
                                           generic_component::child& c) noexcept
    {
        auto_stack a(this, "dispatch child component or model");

        return c.type == child_type::component
                 ? read_child_component(val, files, ids, c.id.compo_id)
                 : read_child_model(val, files, ids, compo, generic, d_type, c);
    }

    bool read_child_component_or_model(const rapidjson::Value&   val,
                                       const file_access&        files,
                                       const component_access&   ids,
                                       component&                compo,
                                       generic_component&        generic,
                                       generic_component::child& c) noexcept
    {
        auto_stack a(this, "child component or model");

        dynamics_type type = dynamics_type::constant;

        return for_first_member(val, "type"sv,
                                [&](const auto& value) noexcept -> bool {
                                    return read_temp_string(value) &&
                                           copy_string_to(c.type, type);
                                }) &&
               dispatch_child_component_or_model(val, files, ids, compo,
                                                 generic, type, c);
    }

    bool read_children_array(const rapidjson::Value& val,
                             const file_access&      files,
                             const component_access& ids,
                             component&              compo,
                             generic_component&      generic) noexcept
    {
        auto_stack a(this, "children array");

        i64 size = 0;

        return is_value_array(val) && copy_array_size(val, size) &&
               generic_can_alloc(generic, size) &&
               for_each_array(
                 val,
                 [&](const auto /*i*/, const auto& value) noexcept -> bool {
                     auto& new_child = generic.children.alloc(
                       undefined<component_id>());
                     auto new_child_id = generic.children.get_id(new_child);
                     return read_child(value, generic, new_child,
                                       new_child_id) &&
                            read_child_component_or_model(
                              value, files, ids, compo, generic, new_child);
                 });
    }

    bool cache_model_mapping_sort() noexcept
    {
        model_mapping.sort();

        return true;
    }

    bool read_children(const rapidjson::Value& val,
                       const file_access&      files,
                       const component_access& ids,
                       component&              compo,
                       generic_component&      generic) noexcept
    {
        auto_stack a(this, "children");

        return read_children_array(val, files, ids, compo, generic) &&
               cache_model_mapping_sort();
    }

    bool constant_buffer_size_can_alloc(std::integral auto i) noexcept
    {
        if (std::cmp_greater_equal(i, 0) &&
            std::cmp_less_equal(i, external_source_chunk_size))
            return true;

        return error(
          "can not allocate more data in constant source 0 <= {} < {}", i,
          external_source_chunk_size);
    }

    bool read_constant_parameters(
      const rapidjson::Value&                      val,
      external_source_definition::constant_source& src) noexcept
    {
        auto_stack s(this, "srcs constant source");

        i64 len = 0;

        return is_value_array(val) && copy_array_size(val, len) &&
               constant_buffer_size_can_alloc(len) &&
               for_each_array(
                 val,
                 [&](const auto /*i*/, const auto& value) noexcept -> bool {
                     if (not read_temp_real(value))
                         return error("invalid constant source parameter");
                     src.data.emplace_back(temp_double);
                     return true;
                 });
    }

    bool read_constant_source(const rapidjson::Value&        value,
                              component&                     compo,
                              external_source_definition::id id) noexcept
    {
        auto_stack s(this, "srcs constant source");

        std::optional<u64> id_in_file;

        compo.srcs.emplace(id, source_type::constant);
        auto& s_name = compo.srcs.data.get<name_str>(id);

        return for_each_member(
                 value,
                 [&](const auto name, const auto& value) noexcept -> bool {
                     if ("id"sv == name)
                         return read_temp_u64(value) && copy_u64_to(id_in_file);

                     if ("name"sv == name)
                         return read_temp_string(value) &&
                                copy_string_to(s_name);

                     if ("parameters"sv == name)
                         return read_constant_parameters(
                           value,
                           compo.srcs.data
                             .get<external_source_definition::source_element>(
                               id)
                             .cst);

                     return true;
                 }) &&
               require(id_in_file, "id") and
               cache_srcs_mapping_add(*id_in_file, id);
    }

    bool external_source_definition_reserve(external_source_definition& srcs,
                                            std::integral auto i) noexcept
    {
        auto_stack s(this, "external source definition reserve");

        return srcs.data.can_alloc(i) or srcs.data.reserve(i) or
               error("can not allocate {} external sources", i);
    }

    bool alloc_and_read_source(const rapidjson::Value& value,
                               const file_access&      files,
                               component_access&       ids,
                               source_type             type,
                               component_id            compo_id) noexcept
    {
        auto_stack s(this, "alloc and read source");

        auto& compo = ids.components[compo_id];
        auto  id    = compo.srcs.data.alloc_id();

        switch (type) {
        case source_type::constant:
            return read_constant_source(value, compo, id);

        case source_type::binary_file:
            return read_binary_source(value, files, ids, compo_id, compo, id);

        case source_type::text_file:
            return read_text_source(value, files, ids, compo_id, compo, id);

        case source_type::random:
            return read_random_source(value, compo, id);
        }

        return true;
    }

    bool read_source(const rapidjson::Value& val,
                     const file_access&      files,
                     component_access&       ids,
                     component_id            compo_id) noexcept
    {
        auto_stack s(this, "source");

        source_type type = source_type::constant;

        return for_first_member(
          val, "type"sv, [&](const auto& value) noexcept -> bool {
              return read_temp_string(value) and copy_to_source_type(type) and
                     alloc_and_read_source(val, files, ids, type, compo_id);
          });
    }

    bool read_sources(const rapidjson::Value& val,
                      const file_access&      files,
                      component_access&       ids,
                      component_id            compo_id) noexcept
    {
        auto_stack s(this, "sources");

        auto& compo = ids.components[compo_id];
        i64   len   = 0;

        return is_value_array(val) and copy_array_size(val, len) and
               external_source_definition_reserve(compo.srcs, len) and
               for_each_array(
                 val,
                 [&](const auto /*i*/, const auto& value) noexcept -> bool {
                     return read_source(value, files, ids, compo_id);
                 });
    }

    bool search_file_from_dir_component(const component_access& ids,
                                        const file_access&      files,
                                        const component_id      compo_id,
                                        file_path_id& out) const noexcept
    {
        out = get_file_from_component(ids, files, compo_id, temp_string_sv());

        return is_defined(out);
    }

    bool cache_srcs_mapping_add(
      const u64                            id_in_file,
      const external_source_definition::id id) noexcept
    {
        auto_stack s(this, "cache srcs mapping add");

        if (const auto* ptr = srcs_mapping.get(id_in_file)) {
            if (*ptr != id)
                return error("multiple external sources with identifier {}",
                             id_in_file);

            return true;
        }

        if (not(srcs_mapping.data.can_alloc(1) or
                srcs_mapping.data.grow<2, 1>()))
            return error("Failed to allocate more external sources");

        srcs_mapping.set(id_in_file, id);
        return true;
    }

    bool cache_srcs_mapping_get(const u64                       id_in_file,
                                external_source_definition::id& id) noexcept
    {
        auto_stack s(this, "cache srcs mapping get");

        if (const auto* ptr = srcs_mapping.get(id_in_file)) {
            id = *ptr;
        } else {
            warning("unknown source (id: {})", id_in_file);
            id = undefined<external_source_definition::id>();
        }

        return true;
    }

    bool read_binary_source(const rapidjson::Value&        value,
                            const file_access&             files,
                            component_access&              ids,
                            const component_id             compo_id,
                            component&                     compo,
                            external_source_definition::id id) noexcept
    {
        auto_stack s(this, "srcs binary file sources");

        std::optional<u64> id_in_file;

        compo.srcs.emplace(id, source_type::binary_file);
        auto& s_name = compo.srcs.data.get<name_str>(id);

        return for_each_member(
                 value,
                 [&](const auto name, const auto& value) noexcept -> bool {
                     if ("id"sv == name)
                         return read_temp_u64(value) && copy_u64_to(id_in_file);

                     if ("name"sv == name)
                         return read_temp_string(value) &&
                                copy_string_to(s_name);

                     if ("path"sv == name)
                         return read_temp_string(value) &&
                                search_file_from_dir_component(
                                  ids, files, compo_id,
                                  compo.srcs.data
                                    .get<external_source_definition::
                                           source_element>(id)
                                    .bin.file);

                     return true;
                 }) &&
               require(id_in_file, "id") and
               cache_srcs_mapping_add(*id_in_file, id);
    }

    bool read_text_source(const rapidjson::Value&        value,
                          const file_access&             files,
                          component_access&              ids,
                          const component_id             compo_id,
                          component&                     compo,
                          external_source_definition::id id) noexcept
    {
        auto_stack s(this, "srcs text file sources");

        std::optional<u64> id_in_file;

        compo.srcs.emplace(id, source_type::text_file);
        auto& s_name = compo.srcs.data.get<name_str>(id);

        return for_each_member(
                 value,
                 [&](const auto name, const auto& value) noexcept -> bool {
                     if ("id"sv == name)
                         return read_temp_u64(value) && copy_u64_to(id_in_file);

                     if ("name"sv == name)
                         return read_temp_string(value) &&
                                copy_string_to(s_name);

                     if ("path"sv == name)
                         return read_temp_string(value) &&
                                search_file_from_dir_component(
                                  ids, files, compo_id,
                                  compo.srcs.data
                                    .get<external_source_definition::
                                           source_element>(id)
                                    .txt.file);

                     return true;
                 }) &&
               require(id_in_file, "id") and
               cache_srcs_mapping_add(*id_in_file, id);
    }

    bool read_random_source(const rapidjson::Value&        value,
                            component&                     compo,
                            external_source_definition::id id) noexcept
    {
        auto_stack s(this, "srcs random sources");

        std::optional<u64> id_in_file;

        compo.srcs.emplace(id, source_type::random);
        auto& s_name = compo.srcs.data.get<name_str>(id);
        auto& rnd    = compo.srcs.data
                      .get<external_source_definition::source_element>(id)
                      .rnd;

        return for_each_member(
                 value,
                 [&](const auto name, const auto& value) noexcept -> bool {
                     if ("id"sv == name)
                         return read_temp_u64(value) && copy_u64_to(id_in_file);

                     if ("name"sv == name)
                         return read_temp_string(value) &&
                                copy_string_to(s_name);

                     return true;
                 }) &&
               read_random(value, rnd.type, rnd.reals, rnd.ints) &&
               require(id_in_file, "id") &&
               cache_srcs_mapping_add(*id_in_file, id);
    }

    /** Older files store the distribution of a random source under a second
     * "type" member, after the "random" source type. */
    std::optional<distribution_type> find_distribution_type(
      const rapidjson::Value& value) noexcept
    {
        for (const auto key : { "distribution"sv, "type"sv }) {
            for (auto it = value.MemberBegin(), et = value.MemberEnd();
                 it != et; ++it) {
                if (key != it->name.GetString() or not it->value.IsString())
                    continue;

                if (auto type = get_distribution_type(std::string_view(
                      it->value.GetString(), it->value.GetStringLength()));
                    type.has_value())
                    return type;
            }
        }

        return std::nullopt;
    }

    struct distribution_parameter {
        std::string_view name;
        bool             is_integer;
        u8               index;
    };

    static std::span<const distribution_parameter> distribution_parameters(
      const distribution_type type) noexcept
    {
        using dp = distribution_parameter;

        static constexpr dp a_b[] = { { "a", false, 0 }, { "b", false, 1 } };
        static constexpr dp int_a_b[] = { { "a", true, 0 }, { "b", true, 1 } };
        static constexpr dp p[]       = { { "p", false, 0 } };
        static constexpr dp t_p[]     = { { "t", true, 0 }, { "p", false, 0 } };
        static constexpr dp n[]       = { { "n", false, 0 } };
        static constexpr dp m_n[]    = { { "m", false, 0 }, { "n", false, 1 } };
        static constexpr dp m_s[]    = { { "m", false, 0 }, { "s", false, 1 } };
        static constexpr dp mean[]   = { { "mean", false, 0 } };
        static constexpr dp lambda[] = { { "lambda", false, 0 } };
        static constexpr dp alpha_beta[]  = { { "alpha", false, 0 },
                                              { "beta", false, 1 } };
        static constexpr dp mean_stddev[] = { { "mean", false, 0 },
                                              { "stddev", false, 1 } };

        switch (type) {
        case distribution_type::bernouilli:
        case distribution_type::geometric:
            return p;
        case distribution_type::binomial:
        case distribution_type::negative_binomial:
            return t_p;
        case distribution_type::cauchy:
        case distribution_type::exterme_value:
        case distribution_type::uniform_real:
        case distribution_type::weibull:
            return a_b;
        case distribution_type::chi_squared:
        case distribution_type::student_t:
            return n;
        case distribution_type::exponential:
            return lambda;
        case distribution_type::fisher_f:
            return m_n;
        case distribution_type::gamma:
            return alpha_beta;
        case distribution_type::lognormal:
            return m_s;
        case distribution_type::normal:
            return mean_stddev;
        case distribution_type::poisson:
            return mean;
        case distribution_type::uniform_int:
            return int_a_b;
        }

        unreachable();
    }

    bool read_random(const rapidjson::Value& value,
                     distribution_type&      type,
                     std::span<real, 2>      reals,
                     std::span<i32, 2>       ints) noexcept
    {
        auto_stack s(this, "read random distribution");

        reals[0] = 0;
        reals[1] = 1;

        if (not value.IsObject())
            return error("json value is not an object");

        if (auto found = find_distribution_type(value); found.has_value())
            type = *found;
        else
            return error("missing random distribution type");

        const auto params = distribution_parameters(type);

        return for_each_member(
          value, [&](const auto name, const auto& member) noexcept -> bool {
              for (const auto& p : params)
                  if (p.name == name)
                      return p.is_integer ? read_temp_i64(member) &&
                                              copy_i64_to(ints[p.index])
                                          : read_temp_real(member) &&
                                              copy_real_to(reals[p.index]);

              return true;
          });
    }

    bool modeling_connect(generic_component&     compo,
                          const child_id         src,
                          const connection::port p_src,
                          const child_id         dst,
                          const connection::port p_dst) noexcept
    {
        auto_stack a(this, "component generic connect");

        if (auto* c_src = compo.children.try_to_get(src); c_src) {
            if (auto* c_dst = compo.children.try_to_get(dst); c_dst) {
                const auto ret = compo.connect(*c_src, p_src, *c_dst, p_dst);
                if (ret)
                    return true;

                // A file written before the port types were checked can hold
                // such a connection: dropping it keeps the file readable.
                if (ret.error() ==
                    error_code(
                      modeling_errc::generic_connection_compatibility_error)) {
                    warning("skip the connection between incompatible ports "
                            "{} ({}) and {} ({})",
                            dynamics_type_names[ordinal(c_src->id.mdl_type)],
                            p_src.model,
                            dynamics_type_names[ordinal(c_dst->id.mdl_type)],
                            p_dst.model);
                    return true;
                }
            }
        }

        return error("fail to connect generic component children");
    }

    bool modeling_connect_input(generic_component& compo,
                                port_id            src_port,
                                child_id           dst,
                                connection::port   p_dst) noexcept
    {
        auto_stack a(this, "component generic connect input");

        if (auto* c_dst = compo.children.try_to_get(dst); c_dst)
            if (compo.connect_input(src_port, *c_dst, p_dst))
                return true;

        return error("fail to connect generic component children");
    }

    bool modeling_connect_output(generic_component& compo,
                                 child_id           src,
                                 connection::port   p_src,
                                 port_id            dst_port) noexcept
    {
        auto_stack a(this, "component generic connect output");

        if (auto* c_src = compo.children.try_to_get(src); c_src)
            if (compo.connect_output(dst_port, *c_src, p_src))
                return true;

        return error("fail to connect generic component children");
    }

    bool cache_model_mapping_to(child_id& dst) noexcept
    {
        if (auto* elem = model_mapping.get(temp_u64); elem) {
            dst = enum_cast<child_id>(*elem);
            return true;
        }

        return error("unknown generic component child");
    }

    bool cache_model_mapping_to(std::optional<child_id>& dst) noexcept
    {
        if (auto* elem = model_mapping.get(temp_u64); elem) {
            dst = enum_cast<child_id>(*elem);
            return true;
        }

        return error("unknown generic component child");
    }

    /// The ports of a simulation wrapper depend on its embedded simulation:
    /// they are checked when the simulation is built.
    static bool is_model_port(
      const dynamics_type                     type,
      const int                               port,
      const std::span<const std::string_view> names) noexcept
    {
        return type == dynamics_type::simulation_wrapper or
               (0 <= port and port < std::ssize(names));
    }

    bool get_x_port(const component_access&                ids,
                    generic_component&                     generic,
                    const child_id                         dst_id,
                    const std::optional<small_string<64>>& dst_str_port,
                    const std::optional<int>&              dst_int_port,
                    std::optional<connection::port>&       out) noexcept
    {
        auto_stack a(this, "component generic x port");

        if (auto* child = generic.children.try_to_get(dst_id); child) {
            if (dst_int_port.has_value()) {
                if (child->type != child_type::model)
                    return error("unknwon generic component port");

                if (not is_model_port(child->id.mdl_type, *dst_int_port,
                                      get_input_port_names(child->id.mdl_type)))
                    return error("unknown input port {} of the model",
                                 *dst_int_port);

                out = std::make_optional(
                  connection::port{ .model = *dst_int_port });
                return true;
            } else if (dst_str_port.has_value()) {
                if (child->type != child_type::component)
                    return error("unknwon generic component port");

                if (ids.exists(child->id.compo_id)) {
                    const auto& compo = ids.components[child->id.compo_id];
                    auto        p_id  = compo.get_x(dst_str_port->sv());
                    if (is_undefined(p_id))
                        return error("unknown input component");
                    out = std::make_optional(connection::port{ .compo = p_id });
                    return true;
                } else {
                    return error("unknown component");
                }
            } else {
                return error("missing generic component port");
            }
        }

        return error("unknown element");
    }

    bool get_y_port(const component_access&                ids,
                    generic_component&                     generic,
                    const child_id                         src_id,
                    const std::optional<small_string<64>>& src_str_port,
                    const std::optional<int>&              src_int_port,
                    std::optional<connection::port>&       out) noexcept
    {
        auto_stack a(this, "component generic y port");

        if (auto* child = generic.children.try_to_get(src_id); child) {
            if (src_int_port.has_value()) {
                if (child->type != child_type::model)
                    return error("unknwon generic component port");

                if (not is_model_port(
                      child->id.mdl_type, *src_int_port,
                      get_output_port_names(child->id.mdl_type)))
                    return error("unknown output port {} of the model",
                                 *src_int_port);

                out = std::make_optional(
                  connection::port{ .model = *src_int_port });
                return true;
            } else if (src_str_port.has_value()) {
                if (child->type != child_type::component)
                    return error("unknwon generic component port");

                if (ids.exists(child->id.compo_id)) {
                    const auto& compo = ids.components[child->id.compo_id];
                    auto        p_id  = compo.get_y(src_str_port->sv());
                    if (is_undefined(p_id))
                        return error("unknown output component");

                    out = std::make_optional(connection::port{ .compo = p_id });
                    return true;
                } else {
                    return error("unknown component");
                }
            } else {
                return error("missing generic component port");
            }
        }

        return error("unknown element");
    }

    bool get_x_port(component&                             compo,
                    const std::optional<small_string<64>>& str_port,
                    std::optional<port_id>&                out) noexcept
    {
        if (!str_port.has_value())
            return error("unknown input port");

        auto port_id = compo.get_x(str_port->sv());
        if (is_undefined(port_id))
            return error("missing input port in component");

        out = port_id;
        return true;
    }

    bool get_y_port(component&                             compo,
                    const std::optional<small_string<64>>& str_port,
                    std::optional<port_id>&                out) noexcept
    {
        if (!str_port.has_value())
            return error("unknown output port");

        auto port_id = compo.get_y(str_port->sv());
        if (is_undefined(port_id))
            return error("missing output port in component");

        out = port_id;
        return true;
    }

    bool read_internal_connection(const rapidjson::Value& val,
                                  const component_access& ids,
                                  generic_component&      gen) noexcept
    {
        auto_stack s(this, "component generic internal connection");

        std::optional<child_id>         src_id;
        std::optional<child_id>         dst_id;
        std::optional<small_string<64>> src_str_port;
        std::optional<small_string<64>> dst_str_port;
        std::optional<int>              src_int_port;
        std::optional<int>              dst_int_port;
        std::optional<connection::port> src_port;
        std::optional<connection::port> dst_port;

        return for_each_member(
                 val,
                 [&](const auto name, const auto& value) noexcept -> bool {
                     if ("source"sv == name)
                         return read_temp_u64(value) &&
                                cache_model_mapping_to(src_id);

                     if ("destination"sv == name)
                         return read_temp_u64(value) &&
                                cache_model_mapping_to(dst_id);

                     if ("port-source"sv == name)
                         return value.IsString()
                                  ? read_temp_string(value) &&
                                      copy_string_to(src_str_port)
                                  : read_temp_i64(value) &&
                                      copy_i64_to(src_int_port);

                     if ("port-destination"sv == name)
                         return value.IsString()
                                  ? read_temp_string(value) &&
                                      copy_string_to(dst_str_port)
                                  : read_temp_i64(value) &&
                                      copy_i64_to(dst_int_port);

                     return true;
                 }) &&
               require(src_id, "source") &&
               get_y_port(ids, gen, *src_id, src_str_port, src_int_port,
                          src_port) &&
               require(dst_id, "destination") &&
               get_x_port(ids, gen, *dst_id, dst_str_port, dst_int_port,
                          dst_port) &&
               require(src_port, "port-source") &&
               require(dst_port, "port-destination") &&
               gen.connections.can_alloc() &&
               modeling_connect(gen, *src_id, *src_port, *dst_id, *dst_port);
    }

    bool read_output_connection(const rapidjson::Value& val,
                                const component_access& ids,
                                component&              compo,
                                generic_component&      gen) noexcept
    {
        auto_stack s(this, "component generic output connection");

        child_id src_id = undefined<child_id>();

        std::optional<connection::port> src_port;
        std::optional<small_string<64>> src_str_port;
        std::optional<int>              src_int_port;

        std::optional<port_id>          port;
        std::optional<small_string<64>> str_port;

        return for_each_member(
                 val,
                 [&](const auto name, const auto& value) noexcept -> bool {
                     if ("source"sv == name)
                         return read_temp_u64(value) &&
                                cache_model_mapping_to(src_id);
                     if ("port-source"sv == name)
                         return value.IsString()
                                  ? read_temp_string(value) &&
                                      copy_string_to(src_str_port)
                                  : read_temp_i64(value) &&
                                      copy_i64_to(src_int_port);
                     if ("port"sv == name)
                         return read_temp_string(value) &&
                                copy_string_to(str_port);

                     return true;
                 }) &&
               get_y_port(compo, str_port, port) &&
               get_y_port(ids, gen, src_id, src_str_port, src_int_port,
                          src_port) &&
               gen.output_connections.can_alloc() &&
               require(src_port, "port-source") && require(port, "port") &&
               modeling_connect_output(gen, src_id, *src_port, *port);
    }

    bool read_input_connection(const rapidjson::Value& val,
                               const component_access& ids,
                               component&              compo,
                               generic_component&      gen) noexcept
    {
        auto_stack s(this, "component generic input connection");

        child_id dst_id = undefined<child_id>();

        std::optional<connection::port> dst_port;
        std::optional<small_string<64>> dst_str_port;
        std::optional<int>              dst_int_port;

        std::optional<port_id>          port;
        std::optional<small_string<64>> str_port;

        return for_each_member(
                 val,
                 [&](const auto name, const auto& value) noexcept -> bool {
                     if ("destination"sv == name)
                         return read_temp_u64(value) &&
                                cache_model_mapping_to(dst_id);
                     if ("port-destination"sv == name)
                         return value.IsString()
                                  ? read_temp_string(value) &&
                                      copy_string_to(dst_str_port)
                                  : read_temp_i64(value) &&
                                      copy_i64_to(dst_int_port);

                     if ("port"sv == name)
                         return read_temp_string(value) &&
                                copy_string_to(str_port);

                     return true;
                 }) &&
               get_x_port(compo, str_port, port) &&
               get_x_port(ids, gen, dst_id, dst_str_port, dst_int_port,
                          dst_port) &&
               gen.input_connections.can_alloc() &&
               require(dst_port, "port-destination") && require(port, "port") &&
               modeling_connect_input(gen, *port, dst_id, *dst_port);
    }

    /// A pack with a component path links a port of this component, a pack
    /// without links the port named @c child-port of every child.
    bool read_pack_connection(const rapidjson::Value& val,
                              const file_access&      files,
                              const component_access& ids,
                              component&              compo,
                              const bool              is_input) noexcept
    {
        auto_stack s(this, "component pack connection");

        connection_pack pack;

        const bool by_component = val.HasMember("component-type") or
                                  val.HasMember("path");
        if (by_component and
            not read_component_path(val, files, ids, pack.child_component))
            return false;

        if (auto it = val.FindMember("port"); it != val.MemberEnd()) {
            if (read_temp_string(it->value))
                pack.parent_port = is_input ? compo.get_x(temp_string_sv())
                                            : compo.get_y(temp_string_sv());
            else
                return error("bad pack connection port");
        }

        if (auto it = val.FindMember("child-port"); it != val.MemberEnd()) {
            if (not read_temp_string(it->value))
                return error("bad pack connection child-port");

            if (by_component) {
                const auto& child = ids.components[pack.child_component];
                pack.child_port   = is_input ? child.get_x(temp_string_sv())
                                             : child.get_y(temp_string_sv());
            } else {
                if (temp_string_sv().empty() or
                    not pack.child_port_name.can_assign(temp_string_sv()))
                    return error("bad pack connection child-port");
                pack.child_port_name = temp_string_sv();
            }
        }

        (is_input ? compo.input_connection_pack : compo.output_connection_pack)
          .push_back(pack);

        return true;
    }

    bool read_input_pack_connection(const rapidjson::Value& val,
                                    const file_access&      files,
                                    const component_access& ids,
                                    component&              compo) noexcept
    {
        return read_pack_connection(val, files, ids, compo, true);
    }

    bool read_output_pack_connection(const rapidjson::Value& val,
                                     const file_access&      files,
                                     const component_access& ids,
                                     component&              compo) noexcept
    {
        return read_pack_connection(val, files, ids, compo, false);
    }

    bool dispatch_connection_type(const rapidjson::Value& val,
                                  const file_access&      files,
                                  const component_access& ids,
                                  connection_type         type,
                                  component&              compo,
                                  generic_component&      gen) noexcept
    {
        auto_stack s(this, "component generic dispatch connection");

        switch (type) {
        case connection_type::internal:
            return read_internal_connection(val, ids, gen);
        case connection_type::output:
            return read_output_connection(val, ids, compo, gen);
        case connection_type::input:
            return read_input_connection(val, ids, compo, gen);
        case connection_type::input_pack:
            return read_input_pack_connection(val, files, ids, compo);
        case connection_type::output_pack:
            return read_output_pack_connection(val, files, ids, compo);
        }

        unreachable();
    }

    /** The connections of a file may exceed the default capacities. */
    bool generic_connections_can_alloc(generic_component&        gen,
                                       const rapidjson::SizeType n) noexcept
    {
        const auto fit = [n](auto& connections) noexcept {
            return connections.can_alloc(n) or
                   connections.reserve(connections.size() + n);
        };

        if (fit(gen.connections) and fit(gen.input_connections) and
            fit(gen.output_connections))
            return true;

        return error("can not allocate {} connections", n);
    }

    bool read_connections(const rapidjson::Value& val,
                          const file_access&      files,
                          const component_access& ids,
                          component&              compo,
                          generic_component&      gen) noexcept
    {
        auto_stack s(this, "component generic connections");

        return is_value_array(val) &&
               generic_connections_can_alloc(gen, val.GetArray().Size()) &&
               for_each_array(
                 val,
                 [&](const auto /*i*/, const auto& val_con) noexcept -> bool {
                     return for_each_member(
                       val_con,
                       [&](const auto  name,
                           const auto& value) noexcept -> bool {
                           if ("type"sv == name) {
                               connection_type type = connection_type::internal;
                               return read_temp_string(value) &&
                                      copy_string_to(type) &&
                                      dispatch_connection_type(
                                        val_con, files, ids, type, compo, gen);
                           }

                           return true;
                       });
                 });
    }

    bool read_generic_component(const rapidjson::Value& val,
                                const file_access&      files,
                                component_access&       ids,
                                component&              compo) noexcept
    {
        auto_stack s(this, "component generic");

        if (not ids.can_alloc_generic_component(1))
            return error("too much generic components");

        auto& generic       = ids.generic_components.alloc();
        compo.type          = component_type::generic;
        compo.id.generic_id = ids.generic_components.get_id(generic);

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("children"sv == name)
                  return read_children(value, files, ids, compo, generic);

              if ("connections"sv == name)
                  return read_connections(value, files, ids, compo, generic);

              return true;
          });
    }

    bool grid_children_set(grid_component&    grid,
                           std::integral auto idx,
                           component_id       c_id) noexcept
    {
        debug::ensure(std::cmp_less(idx, grid.cells_number()));
        grid.set_child(static_cast<i32>(idx), c_id);
        return true;
    }

    bool read_grid_children(const rapidjson::Value& val,
                            const file_access&      files,
                            const component_access& ids,
                            grid_component&         compo) noexcept
    {
        auto_stack s(this, "component grid children");

        return is_value_array(val) &&
               is_value_array_size_equal(val, compo.cells_number()) &&
               for_each_array(
                 val, [&](const auto i, const auto& value) noexcept -> bool {
                     component_id c_id = undefined<component_id>();

                     return read_child_component(value, files, ids, c_id) &&
                            grid_children_set(compo, i, c_id);
                 });
    }

    bool dispatch_graph_type(const rapidjson::Value& val,
                             const rapidjson::Value& name,
                             const file_access&      files,
                             file_path_id&           file) noexcept
    {
        auto_stack s(this, "component graph type");

        debug::ensure(name.IsString());

        if ("dot-file"sv == name.GetString()) {
            file = undefined<file_path_id>();
            return read_dot_graph_param(val, files, file);
        }

        if ("scale-free"sv == name.GetString() or
            "small-world"sv == name.GetString())
            return error("random graph component: generate the graph in the "
                         "graph editor to save it in a dot file");

        return error("bad graph component type");
    }

    bool read_dot_graph_param(const rapidjson::Value& val,
                              const file_access&      files,
                              file_path_id&           file) noexcept
    {
        auto_stack s(this, "read dot graph parameters");

        name_str           reg_path;
        directory_path_str dir_path;
        file_path_str      file_path;

        const auto read = for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("path"sv == name)
                  return read_temp_string(value) && copy_string_to(reg_path);

              if ("dir"sv == name)
                  return read_temp_string(value) && copy_string_to(dir_path);

              if ("file"sv == name)
                  return read_temp_string(value) && copy_string_to(file_path);

              return true;
          });

        if (read) {
            const auto file_id = files.find_file(reg_path.sv(), dir_path.sv(),
                                                 file_path.sv(), m_reg);

            if (files.file_paths.try_to_get(file_id))
                file = file_id;
            else
                warning("graph-component: fail to found file {}/{}",
                        dir_path.sv(), file_path.sv());

            return true;
        }

        return read;
    }

    bool is_grid_valid(const grid_component& grid) noexcept
    {
        return std::cmp_equal(grid.cells_number(), grid.children().size()) or
               error("grid children size differs from rows x columns");
    }

    struct connection_ports {
        port_id port;
        port_id child_port;
    };

    std::optional<connection_ports> find_connection_ports(
      const component_access& ids,
      const component&        compo,
      const component_id      child,
      const std::string_view  child_port,
      const std::string_view  port,
      const bool              is_input) const noexcept
    {
        if (not ids.exists(child))
            return std::nullopt;

        const auto& c       = ids.components[child];
        const auto  p_child = is_input ? c.get_x(child_port)
                                       : c.get_y(child_port);
        const auto  p       = is_input ? compo.get_x(port) : compo.get_y(port);

        if (is_undefined(p_child) or is_undefined(p))
            return std::nullopt;

        return connection_ports{ .port = p, .child_port = p_child };
    }

    template<typename ChildConnection>
    bool read_connection_by_type(const rapidjson::Value& val,
                                 const file_access&      files,
                                 const component_access& ids,
                                 component&              compo,
                                 ChildConnection&&       read_child) noexcept
    {
        return for_first_member(
          val, "type", [&](const auto& value) noexcept -> bool {
              if (not read_temp_string(value))
                  return false;

              if (string_equal_to("input"))
                  return read_child(true);
              if (string_equal_to("output"))
                  return read_child(false);
              if (string_equal_to("input-pack"))
                  return read_input_pack_connection(val, files, ids, compo);
              if (string_equal_to("output-pack"))
                  return read_output_pack_connection(val, files, ids, compo);

              return error("bad connection type {}", temp_string_sv());
          });
    }

    bool read_grid_child_connection(const rapidjson::Value& val,
                                    const component_access& ids,
                                    const component&        compo,
                                    grid_component&         grid,
                                    const bool              is_input) noexcept
    {
        auto_stack s(this, "component grid connection");

        std::optional<int>              row, col;
        std::optional<small_string<64>> child_port, port;
        const auto                      port_key = is_input ? "x"sv : "y"sv;

        if (not for_each_member(
              val, [&](const auto name, const auto& value) noexcept -> bool {
                  if ("row"sv == name)
                      return read_temp_i64(value) and copy_i64_to(row);
                  if ("col"sv == name)
                      return read_temp_i64(value) and copy_i64_to(col);
                  if ("id"sv == name)
                      return read_temp_string(value) and
                             copy_string_to(child_port);
                  if (port_key == name)
                      return read_temp_string(value) and copy_string_to(port);

                  return true;
              }))
            return false;

        if (not(row and col and child_port and port))
            return error("missing row, col, id or {} in grid connection",
                         port_key);

        if (not grid.is_coord_valid(*row, *col))
            return error("bad child coordinates {}x{}", *row, *col);

        const auto ports = find_connection_ports(
          ids, compo, grid.children()[grid.pos(*row, *col)], child_port->sv(),
          port->sv(), is_input);

        if (not ports) {
            warning("grid connection {}x{} {} {}: unknown port", *row, *col,
                    child_port->sv(), port->sv());
            return true;
        }

        const auto connected = is_input
                                 ? grid
                                     .connect_input(ports->port, *row, *col,
                                                    ports->child_port)
                                     .has_value()
                                 : grid
                                     .connect_output(ports->port, *row, *col,
                                                     ports->child_port)
                                     .has_value();

        return connected or
               error("fail to connect grid child {}x{}", *row, *col);
    }

    bool read_grid_connection(const rapidjson::Value& val,
                              const file_access&      files,
                              const component_access& ids,
                              component&              compo,
                              grid_component&         grid) noexcept
    {
        return read_connection_by_type(val, files, ids, compo,
                                       [&](const bool is_input) noexcept {
                                           return read_grid_child_connection(
                                             val, ids, compo, grid, is_input);
                                       });
    }

    bool read_grid_connections(const rapidjson::Value& val,
                               const file_access&      files,
                               const component_access& ids,
                               component&              compo,
                               grid_component&         grid) noexcept
    {
        auto_stack s(this, "component grid");

        return is_value_array(val) and
               for_each_array(
                 val,
                 [&](const auto /*i*/, const auto& value) noexcept -> bool {
                     return is_value_object(value) and
                            read_grid_connection(value, files, ids, compo,
                                                 grid);
                 });
    }

    static bool try_resize_grid_component(grid_component&    grid,
                                          std::optional<i32> rows,
                                          std::optional<i32> columns) noexcept
    {
        if (rows.has_value() and columns.has_value())
            grid.resize(*rows, *columns, undefined<component_id>());

        return true;
    }

    bool read_grid_component(const rapidjson::Value& val,
                             const file_access&      files,
                             component_access&       ids,
                             component&              compo) noexcept
    {
        auto_stack s(this, "component grid");

        if (not ids.can_alloc_grid_component(1))
            return error("too much grid components");

        auto& grid       = ids.grid_components.alloc();
        compo.type       = component_type::grid;
        compo.id.grid_id = ids.grid_components.get_id(grid);

        std::optional<i32> rows, columns;

        return for_each_member(
                 val,
                 [&](const auto name, const auto& value) noexcept -> bool {
                     if ("rows"sv == name)
                         return read_temp_i64(value) &&
                                is_i64_greater_equal_than(
                                  grid_component::slimit::lower_bound()) &&
                                is_i64_less_than(
                                  grid_component::slimit::upper_bound() + 1) &&
                                copy_i64_to(rows) &&
                                try_resize_grid_component(grid, rows, columns);

                     if ("columns"sv == name)
                         return read_temp_i64(value) &&
                                is_i64_greater_equal_than(
                                  grid_component::slimit::lower_bound()) &&
                                is_i64_less_than(
                                  grid_component::slimit::upper_bound() + 1) &&
                                copy_i64_to(columns) &&
                                try_resize_grid_component(grid, rows, columns);

                     if ("in-ports"sv == name)
                         return read_temp_string(value) &&
                                copy_name_to(grid_port_names, grid.in_ports,
                                             "grid input ports");

                     if ("out-ports"sv == name)
                         return read_temp_string(value) &&
                                copy_name_to(grid_port_names, grid.out_ports,
                                             "grid output ports");

                     if ("wrap"sv == name)
                         return read_temp_string(value) &&
                                copy_name_to(grid_wrap_names, grid.wrapping,
                                             "grid wrap");

                     if ("in-connection-type"sv == name)
                         return read_temp_i64(value) &&
                                copy_i64_to(grid.in_ports);

                     if ("out-connection-type"sv == name)
                         return read_temp_i64(value) &&
                                copy_i64_to(grid.out_ports);

                     if ("options"sv == name)
                         return read_temp_string(value) &&
                                copy_name_to(grid_option_names, grid.wrapping,
                                             "grid options");

                     if ("neighbors"sv == name)
                         return read_temp_string(value) &&
                                copy_name_to(grid_neighborhood_names,
                                             grid.neighbors, "grid neighbors");

                     if ("children"sv == name)
                         return read_grid_children(value, files, ids, grid);

                     if ("connections"sv == name)
                         return read_grid_connections(value, files, ids, compo,
                                                      grid);

                     return true;
                 }) &&
               is_grid_valid(grid);
    }

    /// The components of a dot file share its graph, read at the start of
    /// the modeling or now for a dot file written since.
    bool graph_component_build_graph(const file_access& files,
                                     component_access&  ids,
                                     graph_component&   graph,
                                     const file_path_id file) noexcept
    {
        auto_stack s(this, "component graph build graph");

        if (not files.file_paths.try_to_get(file))
            return false;

        if (const auto* g = ids.find_graph(file)) {
            graph.g_id = ids.graphs.get_id(*g);
            return true;
        }

        const auto path = files.get_fs_path(file);
        if (not path)
            return error("graph-component: no path for the dot file");

        auto parsed = parse_dot_file(files, ids, *path,
                                     files.registry_of(file));
        if (not parsed)
            return error("graph-component: fail to read the dot file {}",
                         path->sv());

        if (not ids.graphs.can_alloc(1) and not ids.graphs.grow<3, 2>())
            return error("too much graphs");

        auto& g    = ids.graphs.alloc(std::move(*parsed));
        g.file     = file;
        graph.g_id = ids.graphs.get_id(g);
        return true;
    }

    bool read_graph_child_connection(const rapidjson::Value& val,
                                     const component_access& ids,
                                     const component&        compo,
                                     graph_component&        graph,
                                     const bool              is_input) noexcept
    {
        auto_stack s(this, "component graph connection");

        std::optional<i32>              v;
        std::optional<small_string<64>> child_port, port;
        const auto                      port_key = is_input ? "x"sv : "y"sv;

        if (not for_each_member(
              val, [&](const auto name, const auto& value) noexcept -> bool {
                  if ("v"sv == name)
                      return read_temp_i64(value) and copy_i64_to(v);
                  if ("id"sv == name)
                      return read_temp_string(value) and
                             copy_string_to(child_port);
                  if (port_key == name)
                      return read_temp_string(value) and copy_string_to(port);

                  return true;
              }))
            return false;

        if (not(v and child_port and port))
            return error("missing v, id or {} in graph connection", port_key);

        const auto* g = ids.graph_of(graph);
        if (not g)
            return error("graph connection without graph");

        const auto id = g->nodes.get_from_index(*v);
        if (is_undefined(id))
            return error("bad child vertex {}", *v);

        const auto ports = find_connection_ports(
          ids, compo, g->node_components[id], child_port->sv(), port->sv(),
          is_input);

        if (not ports) {
            warning("graph connection {} {} {}: unknown port", *v,
                    child_port->sv(), port->sv());
            return true;
        }

        const auto connected = is_input ? graph
                                            .connect_input(ports->port, id,
                                                           ports->child_port)
                                            .has_value()
                                        : graph
                                            .connect_output(ports->port, id,
                                                            ports->child_port)
                                            .has_value();

        return connected or error("fail to connect graph vertex {}", *v);
    }

    bool read_graph_connection(const rapidjson::Value& val,
                               const file_access&      files,
                               const component_access& ids,
                               component&              compo,
                               graph_component&        graph) noexcept
    {
        return read_connection_by_type(val, files, ids, compo,
                                       [&](const bool is_input) noexcept {
                                           return read_graph_child_connection(
                                             val, ids, compo, graph, is_input);
                                       });
    }

    bool read_graph_connections(const rapidjson::Value& val,
                                const file_access&      files,
                                const component_access& ids,
                                component&              compo,
                                graph_component&        graph) noexcept
    {
        auto_stack s(this, "component graph connections");

        return is_value_array(val) and
               for_each_array(
                 val,
                 [&](const auto /*i*/, const auto& value) noexcept -> bool {
                     return is_value_object(value) and
                            read_graph_connection(value, files, ids, compo,
                                                  graph);
                 });
    }

    bool read_graph_component(const rapidjson::Value& val,
                              const file_access&      files,
                              component_access&       ids,
                              component&              compo) noexcept
    {
        auto_stack s(this, "component graph");

        if (not ids.can_alloc_graph_component(1))
            return error("too much graph components");

        auto& graph       = ids.graph_components.alloc();
        compo.type        = component_type::graph;
        compo.id.graph_id = ids.graph_components.get_id(graph);
        auto file         = undefined<file_path_id>();

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("graph-type"sv == name)
                  return value.IsString() &&
                         dispatch_graph_type(val, value, files, file) &&
                         graph_component_build_graph(files, ids, graph, file);

              if ("connections"sv == name)
                  return read_graph_connections(value, files, ids, compo,
                                                graph);

              return true;
          });
    }

    bool read_hsm_component(const rapidjson::Value& val,
                            component_access&       ids,
                            component&              compo) noexcept
    {
        auto_stack s(this, "component hsm");

        if (not ids.can_alloc_hsm_component(1))
            return error("too much hsm components");

        auto& hsm       = ids.hsm_components.alloc();
        compo.type      = component_type::hsm;
        compo.id.hsm_id = ids.hsm_components.get_id(hsm);

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("states"sv == name)
                  return read_hsm_states(value, hsm.machine.states, hsm.names,
                                         hsm.positions);

              if ("top"sv == name)
                  return read_temp_u64(value) &&
                         copy_u64_to(hsm.machine.top_state);

              if ("i1"sv == name)
                  return read_temp_i64(value) && copy_i64_to(hsm.i1);

              if ("i2"sv == name)
                  return read_temp_i64(value) && copy_i64_to(hsm.i2);

              if ("r1"sv == name)
                  return read_temp_real(value) && copy_real_to(hsm.r1);

              if ("r2"sv == name)
                  return read_temp_real(value) && copy_real_to(hsm.r2);

              if ("timeout"sv == name)
                  return read_temp_real(value) && copy_time_to(hsm.timeout);

              if ("source-id"sv == name)
                  return read_temp_u64(value) &&
                         cache_srcs_mapping_get(temp_u64, hsm.src);

              if ("constants"sv == name)
                  return is_value_array(value) and
                         is_value_array_size_less(
                           value,
                           hierarchical_state_machine::max_constants + 1) and
                         for_each_array(
                           value,
                           [&](const auto i, const auto& val) noexcept -> bool {
                               return read_temp_real(val) &&
                                      copy_real_to(hsm.machine.constants[i]);
                           });

              return true;
          });
    }

    bool copy_to_sim(const file_access&    files,
                     component_access&     ids,
                     simulation_component& sim,
                     std::string_view      reg,
                     std::string_view      dir,
                     std::string_view      file) noexcept
    {
        const auto f_id = files.find_file(reg, dir, file, m_reg);

        if (is_defined(f_id)) {
            sim.file_id = f_id;

            auto pj_opt = project::load(files, ids, f_id);
            if (pj_opt.has_value()) {
                sim.pj = std::move(*pj_opt);
                return true;
            } else {
                return wait_for("waiting for the project {}{}{}/{}", reg,
                                reg.empty() ? "" : ":", dir, file);
            }
        }

        return false;
    }

    bool read_simulation_component_factor(const rapidjson::Value& val,
                                          simulation_component&   sim,
                                          const factor_id         id) noexcept
    {
        auto_stack a(this, "simulation-component factor");

        if (const auto i = val.FindMember("name"); i != val.MemberEnd())
            if (i->value.IsString())
                sim.factors.get<name_str>(id) = i->value.GetString();

        if (const auto i = val.FindMember("type"); i != val.MemberEnd()) {
            if (i->value.IsString()) {
                const auto type_str = std::string_view(i->value.GetString());

                for (auto i = 0, e = length(factor_type_names); i != e; ++i) {
                    if (type_str == factor_type_names[i]) {
                        sim.factors.get<factor_type>(
                          id) = enum_cast<factor_type>(i);
                        break;
                    }
                }
            }
        }

        if (const auto i = val.FindMember("access"); i != val.MemberEnd()) {
            if (i->value.IsArray()) {
                unique_id_path path;
                if (not read_project_unique_id_path(i->value.GetArray(), path))
                    return error("simulation-component access error");

                sim.factors.get<unique_id_path>(id) = path;
            }
        }

        if (const auto i = val.FindMember("link"); i != val.MemberEnd()) {
            if (not i->value.IsUint())
                return error("bad factor link");

            sim.factors.get<factor_link>(id).group = i->value.GetUint();
        }

        switch (sim.factors.get<factor_type>(id)) {
        case factor_type::single:
        case factor_type::single_add:
        case factor_type::single_mult:
            if (const auto i = val.FindMember("value"); i != val.MemberEnd()) {
                if (i->value.IsDouble()) {
                    auto& f = sim.factors.get<single_factor>(id);
                    f.value = i->value.GetDouble();

                    return true;
                }
            }
            break;

        case factor_type::fixed:
        case factor_type::fixed_add:
        case factor_type::fixed_mult:
            if (const auto i = val.FindMember("values"); i != val.MemberEnd()) {
                if (i->value.IsArray()) {
                    const auto& array = i->value.GetArray();
                    auto&       v     = sim.factors.get<fixed_factor>(id);

                    for (rapidjson::SizeType i = 0, e = array.Size(); i != e;
                         ++i)
                        if (array[i].IsDouble())
                            v.values.emplace_back(array[i].GetDouble());

                    return true;
                }
            }
            break;

        case factor_type::random:
        case factor_type::random_add:
        case factor_type::random_mult:
            if (const auto i = val.FindMember("values"); i != val.MemberEnd()) {
                if (i->value.IsObject()) {
                    auto& r = sim.factors.get<random_factor>(id);

                    if (const auto c = val.FindMember("count");
                        c != val.MemberEnd()) {
                        if (not c->value.IsUint())
                            return error("bad random factor count");
                        r.count = c->value.GetUint();
                    }

                    return read_random(i->value.GetObject(), r.dist, r.reals,
                                       r.ints);
                }
            }
            break;
        }

        return error("file format error in simulation component factor");
    }

    bool read_simulation_component_factors(const rapidjson::Value& val,
                                           simulation_component&   sim) noexcept
    {
        auto_stack a(this, "component simulation factors");

        return is_value_array(val) and
               for_each_array(
                 val,
                 [&](const auto /*i*/, const auto& value) noexcept -> bool {
                     if (not(sim.factors.can_alloc(1) or
                             sim.factors.grow<2, 1>(1)))
                         return error("fail to allocate more factor in "
                                      "simulation component");

                     const auto factor_id = sim.factors.alloc_id();

                     return read_simulation_component_factor(value, sim,
                                                             factor_id);
                 });
    }

    bool read_simulation_component_selection(const rapidjson::Value& val,
                                             simulation_component&   sim,
                                             const selection_id id) noexcept
    {
        auto_stack a(this, "component simulation factor");

        if (const auto i = val.FindMember("name"); i != val.MemberEnd())
            if (i->value.IsString())
                sim.selections.get<name_str>(id) = i->value.GetString();

        if (const auto i = val.FindMember("criteria"); i != val.MemberEnd()) {
            if (i->value.IsString()) {
                const auto crit_str = std::string_view(i->value.GetString());

                for (auto i = 0, e = length(criteria_type_names); i != e; ++i) {
                    if (crit_str == criteria_type_names[i]) {
                        sim.selections.get<criteria_type>(
                          id) = enum_cast<criteria_type>(i);
                        break;
                    }
                }
            }
        }

        if (const auto i = val.FindMember("access"); i != val.MemberEnd()) {
            if (i->value.IsArray()) {
                unique_id_path path;
                if (not read_project_unique_id_path(i->value.GetArray(), path))
                    return error("component simulation access error");

                sim.selections.get<unique_id_path>(id) = path;

                return true;
            }
        }

        return error("file format error in simulation component selection");
    }

    bool read_simulation_component_selections(
      const rapidjson::Value& val,
      simulation_component&   sim) noexcept
    {
        auto_stack a(this, "component simulation selections");

        return is_value_array(val) and
               for_each_array(
                 val,
                 [&](const auto /*i*/, const auto& value) noexcept -> bool {
                     if (not(sim.selections.can_alloc(1) or
                             sim.selections.grow<2, 1>(1)))
                         return error("fail to allocate more factor in "
                                      "simulation component");

                     const auto factor_id = sim.selections.alloc_id();

                     return read_simulation_component_selection(value, sim,
                                                                factor_id);
                 });
    }

    bool copy_string_to_sim_objective_method(simulation_component& sim) noexcept
    {
        return copy_name_to(optimization_method_names, sim.objective.method,
                            "simulation component objective method");
    }

    bool copy_string_to_optimization_type(optimization_type& type) noexcept
    {
        return copy_name_to(optimization_type_names, type,
                            "simulation component objective type");
    }

    bool copy_string_to_norm_type(norm_type& type) noexcept
    {
        return copy_name_to(norm_type_names, type,
                            "simulation component objective norm");
    }

    bool copy_array_to(vector<optimization_type>&          types,
                       const rapidjson::Value::ConstArray& arr) noexcept
    {
        types.clear();
        types.reserve(arr.Size());

        for (rapidjson::SizeType i = 0, e = arr.Size(); i != e; ++i) {
            if (not read_temp_string(arr[i]))
                return false;

            optimization_type type;
            if (not copy_string_to_optimization_type(type))
                return false;

            types.emplace_back(type);
        }

        return true;
    }

    bool copy_array_to(vector<real>&                       values,
                       const rapidjson::Value::ConstArray& arr) noexcept
    {
        values.clear();
        values.reserve(arr.Size());

        for (rapidjson::SizeType i = 0, e = arr.Size(); i != e; ++i)
            if (arr[i].IsDouble())
                values.emplace_back(arr[i].GetDouble());

        return true;
    }

    bool read_simulation_component_weighted_sum_params(
      const rapidjson::Value& val,
      simulation_component&   sim) noexcept
    {
        auto_stack a(this, "component simulation weighted sum parameters");

        static const std::string_view names[] = { "norm", "types", "weights" };

        return is_value_object(val) and
               for_members(
                 val, names,
                 [&](const auto idx, const auto& value) noexcept -> bool {
                     switch (idx) {
                     case 0:
                         return read_temp_string(value) and
                                copy_string_to_norm_type(
                                  sim.objective.weighted_sum_params.norm);

                     case 1:
                         return is_value_array(value) and
                                copy_array_to(
                                  sim.objective.weighted_sum_params.types,
                                  value.GetArray());

                     case 2:
                         return is_value_array(value) and
                                copy_array_to(
                                  sim.objective.weighted_sum_params.weights,
                                  value.GetArray());
                     };

                     return true;
                 });
    }

    bool copy_array_to(vector<operation_type>&             operations,
                       const rapidjson::Value::ConstArray& arr) noexcept
    {
        operations.clear();
        operations.reserve(arr.Size());

        for (rapidjson::SizeType i = 0, e = arr.Size(); i != e; ++i) {
            auto op = operation_type::equal;
            if (not(read_temp_string(arr[i]) and
                    copy_name_to(operation_type_names, op, "operation")))
                return false;

            operations.emplace_back(op);
        }

        return true;
    }

    bool copy_string_to_selection_primary(const simulation_component& sim,
                                          selection_id& out) noexcept
    {
        const auto sel_id = [](auto& sim, auto name) noexcept -> selection_id {
            const auto& names = sim.selections.template get<name_str>();

            for (const auto id : sim.selections)
                if (names[id].sv() == name)
                    return id;

            return undefined<selection_id>();
        }(sim, temp_string_sv());

        if (is_defined(sel_id)) {
            out = sel_id;
        } else {
            warning(
              "simulation component objective primary selection not found: {}",
              temp_string_sv());
        }

        return true;
    }

    bool read_simulation_component_simple_params(
      const rapidjson::Value& val,
      simulation_component&   sim) noexcept
    {
        auto_stack a(this, "component simulation simple parameters");

        static const std::string_view names[] = { "primary" };

        return is_value_object(val) and
               for_members(
                 val, names,
                 [&](const auto idx, const auto& value) noexcept -> bool {
                     switch (idx) {
                     case 0:
                         return read_temp_string(value) and
                                copy_string_to_selection_primary(
                                  sim, sim.objective.simple_params.primary);
                     };

                     return true;
                 });
    }

    bool read_simulation_component_epsilon_constrained_parameters(
      const rapidjson::Value& val,
      simulation_component&   sim) noexcept
    {
        auto_stack a(this,
                     "component simulation epsilon constrained parameters");

        static const std::string_view names[] = { "epsilons", "operations",
                                                  "primary" };

        return is_value_object(val) and
               for_members(
                 val, names,
                 [&](const auto idx, const auto& value) noexcept -> bool {
                     switch (idx) {
                     case 0:
                         return is_value_array(value) and
                                copy_array_to(
                                  sim.objective.epsilon_constrained_params
                                    .epsilons,
                                  value.GetArray());

                     case 1:
                         return is_value_array(value) and
                                copy_array_to(
                                  sim.objective.epsilon_constrained_params
                                    .operations,
                                  value.GetArray());

                     case 2:
                         return read_temp_string(value) and
                                copy_string_to_selection_primary(
                                  sim, sim.objective.epsilon_constrained_params
                                         .primary);
                     };

                     return true;
                 });
    }

    bool read_simulation_component_objective(const rapidjson::Value& val,
                                             simulation_component& sim) noexcept
    {
        auto_stack a(this, "component simulation objective");

        static const std::string_view names[] = {
            "epsilon-constrained-parameters", "method", "simple-parameters",
            "type", "weighted-sum-parameters"
        };

        return is_value_object(val) and
               for_members(
                 val, names,
                 [&](const auto idx, const auto& value) noexcept -> bool {
                     switch (idx) {
                     case 0:
                         return read_simulation_component_epsilon_constrained_parameters(
                           value, sim);

                     case 1:
                         return read_temp_string(value) and
                                copy_string_to_sim_objective_method(sim);

                     case 2:
                         return read_simulation_component_simple_params(value,
                                                                        sim);

                     case 3:
                         return read_temp_string(value) and
                                copy_string_to_optimization_type(
                                  sim.objective.type);

                     case 4:
                         return read_simulation_component_weighted_sum_params(
                           value, sim);
                     };

                     return true;
                 });
    }

    bool read_simulation_component(const rapidjson::Value& val,
                                   const file_access&      files,
                                   component_access&       ids,
                                   component&              compo) noexcept
    {
        auto_stack _(this, "component simulation");

        if (not ids.can_alloc_sim_component(1))
            return error("too much simulation components");

        auto& sim       = ids.sim_components.alloc();
        compo.type      = component_type::simulation;
        compo.id.sim_id = ids.sim_components.get_id(sim);

        name_str           reg_name;
        directory_path_str dir_path;
        file_path_str      file_path;

        const auto read_project = for_each_member(
                                    val,
                                    [&](const auto  name,
                                        const auto& value) noexcept -> bool {
                                        if ("path"sv == name)
                                            return read_temp_string(value) &&
                                                   copy_string_to(reg_name);

                                        if ("directory"sv == name)
                                            return read_temp_string(value) &&
                                                   copy_string_to(dir_path);

                                        if ("file"sv == name)
                                            return read_temp_string(value) &&
                                                   copy_string_to(file_path);

                                        return true;
                                    }) &&
                                  copy_to_sim(files, ids, sim, reg_name.sv(),
                                              dir_path.sv(), file_path.sv());

        if (not read_project)
            return error("fail to access project file ({}, {}, {})",
                         reg_name.sv(), dir_path.sv(), file_path.sv());

        const auto read_component = for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("factors"sv == name)
                  return read_simulation_component_factors(value, sim);

              if ("selections"sv == name)
                  return read_simulation_component_selections(value, sim);

              if ("objective"sv == name)
                  return read_simulation_component_objective(value, sim);

              if ("replications"sv == name) {
                  if (not value.IsUint() or value.GetUint() < 1u)
                      return error("bad number of replications");
                  sim.replications = value.GetUint();
                  return true;
              }

              if ("seed"sv == name) {
                  if (not value.IsUint64())
                      return error("bad seed");
                  sim.seed = value.GetUint64();
                  return true;
              }

              return true;
          });

        if (not read_component)
            return error("fail to read simulation component");

        const auto nb = sim.selections.size();

        if (nb == 0) {
            sim.objective.weighted_sum_params.types.clear();
            sim.objective.weighted_sum_params.weights.clear();

            sim.objective.epsilon_constrained_params.epsilons.clear();
            sim.objective.epsilon_constrained_params.operations.clear();
            sim.objective.epsilon_constrained_params
              .primary = undefined<selection_id>();
        } else {
            sim.objective.weighted_sum_params.types.resize(
              nb, optimization_type::maximize);
            sim.objective.weighted_sum_params.weights.resize(nb, 1.0 / nb);
            sim.objective.epsilon_constrained_params.epsilons.resize(nb, 0.0);
            sim.objective.epsilon_constrained_params.operations.resize(
              nb, operation_type::less_equal);

            // The method can change in the editor: each primary needs a
            // valid selection, not only the one of the current method.
            if (not sim.selections.exists(
                  sim.objective.epsilon_constrained_params.primary))
                sim.objective.epsilon_constrained_params
                  .primary = *sim.selections.begin();

            if (not sim.selections.exists(sim.objective.simple_params.primary))
                sim.objective.simple_params.primary = *sim.selections.begin();
        }

        return true;
    }

    bool dispatch_component_type(const rapidjson::Value& val,
                                 const file_access&      files,
                                 component_access&       ids,
                                 component&              compo) noexcept
    {
        switch (compo.type) {
        case component_type::none:
            return true;

        case component_type::generic:
            return read_generic_component(val, files, ids, compo);

        case component_type::grid:
            return read_grid_component(val, files, ids, compo);

        case component_type::graph:
            return read_graph_component(val, files, ids, compo);

        case component_type::hsm:
            return read_hsm_component(val, ids, compo);

        case component_type::simulation:
            return read_simulation_component(val, files, ids, compo);
        }

        return error("unknown component type: {} ({})", ordinal(compo.type),
                     component_type_names[ordinal(compo.type)]);
        ;
    }

    bool convert_to_component(component& compo) noexcept
    {
        if (auto type = get_component_type(temp_string_sv());
            type.has_value()) {
            compo.type = type.value();
            return true;
        }

        return error("bad component type {}", temp_string_sv());
    }

    bool read_port(const rapidjson::Value& val,
                   component::port_type&   port,
                   port_id                 id) noexcept
    {
        auto_stack s(this, "component port");

        static constexpr std::string_view n[] = { "name", "type", "x", "y" };

        return for_members(val, n, [&](auto idx, const auto& value) noexcept {
            switch (idx) {
            case 0:
                return read_temp_string(value) &&
                       copy_string_to(port.get<port_str>(id));

            case 1:
                return read_temp_string(value) &&
                       copy_string_to(port.get<port_option>(id));

            case 2:
                return read_temp_real(value) &&
                       copy_real_to(port.get<position>(id).x);

            case 3:
                return read_temp_real(value) &&
                       copy_real_to(port.get<position>(id).y);

            default:
                return error("unknown element");
            }
        });
    }

    bool read_ports(const rapidjson::Value& val,
                    component::port_type&   port) noexcept
    {
        auto_stack s(this, "component ports");

        if (not is_value_array(val))
            return false;

        if (not port.can_alloc(val.GetArray().Size()))
            return error("can not allocate {} ports", val.GetArray().Size());

        return for_each_array(
          val, [&](const auto /*i*/, const auto& value) noexcept -> bool {
              return read_port(value, port, port.alloc_id());
          });
    }

    bool read_component_colors(const rapidjson::Value& val,
                               std::array<float, 4>&   color) noexcept
    {
        auto_stack s(this, "component color");

        return is_value_array(val) && is_value_array_size_equal(val, 4) &&
               for_each_array(
                 val, [&](const auto i, const auto& value) noexcept -> bool {
                     return read_temp_real(value) && copy_real_to(color[i]);
                 });
    }

    bool read_component(const rapidjson::Value& val,
                        const file_access&      files,
                        component_access&       ids,
                        component_id            compo_id) noexcept
    {
        auto_stack s(this, "component");

        auto& compo = ids.components[compo_id];

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("name"sv == name)
                  return read_temp_string(value) && copy_string_to(compo.name);
              if ("sources"sv == name)
                  return read_sources(value, files, ids, compo_id);
              if ("x"sv == name)
                  return read_ports(value, compo.x);
              if ("y"sv == name)
                  return read_ports(value, compo.y);
              if ("type"sv == name)
                  return read_temp_string(value) &&
                         convert_to_component(compo) &&
                         dispatch_component_type(val, files, ids, compo);
              if ("colors"sv == name)
                  return read_component_colors(value,
                                               ids.component_colors[compo_id]);

              return true;
          });
    }

    bool cache_model_mapping_add(u64 id_in_file, u64 id) noexcept
    {
        model_mapping.data.emplace_back(id_in_file, id);
        return true;
    }

    bool project_set(const component_access& ids,
                     const file_access&      fs,
                     component_id            c_id) noexcept
    {
        auto_stack s(this, "project set components");

        if (ids.exists(c_id)) {
            if (auto ret = pj().set(ids, fs, c_id); ret)
                return true;
            else
                return error("fail to build project");
        } else
            return error("fail to read component");
    }

    bool read_project_top_component(const rapidjson::Value& val,
                                    const file_access&      files,
                                    const component_access& ids) noexcept
    {
        auto_stack s(this, "project top component");

        small_string<64>   reg_name;
        directory_path_str dir_path;
        file_path_str      file_path;
        component_id       c_id = undefined<component_id>();

        return for_each_member(
                 val,
                 [&](const auto name, const auto& value) noexcept -> bool {
                     if ("component-path"sv == name)
                         return read_temp_string(value) &&
                                copy_string_to(reg_name);

                     if ("component-directory"sv == name)
                         return read_temp_string(value) &&
                                copy_string_to(dir_path);

                     if ("component-file"sv == name)
                         return read_temp_string(value) &&
                                copy_string_to(file_path);

                     return true;
                 }) &&
               try_modeling_copy_component_id(files, ids, reg_name.sv(),
                                              dir_path.sv(), file_path.sv(),
                                              c_id) and
               project_set(ids, files, c_id);
    }

    bool read_real_parameter(const rapidjson::Value& val,
                             std::array<real, 4>&    reals) noexcept
    {
        auto_stack s(this, "project real parameter");

        return is_value_array(val) && is_value_array_size_equal(val, 4) &&
               for_each_array(
                 val, [&](const auto i, const auto& value) noexcept -> bool {
                     return read_temp_real(value) && copy_real_to(reals[i]);
                 });
    }

    bool read_integer_parameter(const rapidjson::Value& val,
                                std::array<i64, 4>&     integers) noexcept
    {
        auto_stack s(this, "project integer parameter");

        return is_value_array(val) && is_value_array_size_equal(val, 4) &&
               for_each_array(
                 val, [&](const auto i, const auto& value) noexcept -> bool {
                     return read_temp_i64(value) && copy_i64_to(integers[i]);
                 });
    }

    bool read_parameter(const rapidjson::Value& val, parameter& param) noexcept
    {
        auto_stack s(this, "project parameter");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("real"sv == name)
                  return read_real_parameter(value, param.reals);
              if ("integer"sv == name)
                  return read_integer_parameter(value, param.integers);

              return true;
          });
    }

    bool global_parameter_init(const tree_node_id     tn_id,
                               const model_id         mdl_id,
                               const std::string_view name,
                               const parameter&       p) noexcept
    {
        const auto search = pj().get_parameter(tn_id, mdl_id);

        if (is_defined(search)) {
            pj().parameters.get<parameter>(search) = p;
            pj().apply_parameter(search);
            return true;
        }

        if (not pj().parameters.can_alloc(1) and
            not pj().parameters.grow<2, 1>(1))
            return error("can not allocate more global parameters");

        auto& names   = pj().parameters.get<name_str>();
        auto& tn_ids  = pj().parameters.get<tree_node_id>();
        auto& mdl_ids = pj().parameters.get<model_id>();
        auto& params  = pj().parameters.get<parameter>();

        const auto id  = pj().parameters.alloc_id();
        const auto idx = get_index(id);
        names[idx]     = name;
        tn_ids[idx]    = tn_id;
        mdl_ids[idx]   = mdl_id;
        params[idx]    = p;

        auto& built = pj().parameters.get<project::built_parameter>(id).value;
        if (pj().sim.models.exists(mdl_id))
            built = pj().sim.parameters[get_index(mdl_id)];
        else
            built = p;

        pj().apply_parameter(id);

        return true;
    }

    /// The named values of @c val replace the ones of the parameter built for
    /// the model @c mdl_id.
    bool read_global_parameter_dynamics(const rapidjson::Value&   val,
                                        const tree_node_id        tn_id,
                                        const model_id            mdl_id,
                                        std::optional<parameter>& out) noexcept
    {
        auto_stack s(this, "project global parameter dynamics");

        const auto* mdl = pj().sim.models.try_to_get(mdl_id);
        if (not mdl)
            return error("unknown model");

        if (not is_parameter_written_by_name(mdl->type))
            return error("dynamics without named parameters");

        const auto id = pj().get_parameter(tn_id, mdl_id);
        parameter
          p = is_defined(id)
                ? pj().parameters.get<project::built_parameter>(id).value
                : pj().sim.parameters[get_index(mdl_id)];

        if (not dispatch(mdl->type, [&]<typename Tag>(const Tag tag) noexcept {
                return read_dynamics(val, tag, p);
            }))
            return false;

        out = p;
        return true;
    }

    bool read_global_parameter(const rapidjson::Value& val) noexcept
    {
        auto_stack s(this, "project global parameter");

        std::optional<name_str>     name_opt;
        std::optional<tree_node_id> tn_id_opt;
        std::optional<model_id>     mdl_id_opt;
        std::optional<parameter>    parameter_opt;
        const rapidjson::Value*     dynamics = nullptr;

        return for_each_member(
                 val,
                 [&](const auto name, const auto& value) noexcept -> bool {
                     unique_id_path path;

                     if ("name"sv == name)
                         return read_temp_string(value) &&
                                copy_string_to(name_opt);

                     if ("access"sv == name)
                         return read_project_unique_id_path(value, path) &&
                                convert_to_tn_model_ids(path, tn_id_opt,
                                                        mdl_id_opt);

                     if ("parameter"sv == name) {
                         parameter p;
                         if (not read_parameter(value, p))
                             return false;

                         parameter_opt = p;
                         return true;
                     }

                     if ("dynamics"sv == name)
                         dynamics = &value;

                     return true;
                 }) and
               require(name_opt, "name") and require(tn_id_opt, "access") and
               require(mdl_id_opt, "access") and
               (dynamics == nullptr or
                read_global_parameter_dynamics(*dynamics, *tn_id_opt,
                                               *mdl_id_opt, parameter_opt)) and
               require(parameter_opt, "parameter") and
               global_parameter_init(*tn_id_opt, *mdl_id_opt, name_opt->sv(),
                                     *parameter_opt);
    }

    bool read_global_parameters(const rapidjson::Value& val) noexcept
    {
        auto_stack s(this, "project global parameters");

        i64 size = 0;

        return is_value_array(val) && copy_array_size(val, size) &&
               project_global_parameters_can_alloc(size) &&
               for_each_array(
                 val,
                 [&](const auto /*i*/, const auto& value) noexcept -> bool {
                     return read_global_parameter(value);
                 });
    }

    bool read_project_parameters(const rapidjson::Value& val) noexcept
    {
        auto_stack s(this, "project parameters");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("global"sv == name)
                  return read_global_parameters(value);

              return error("unknown element: {}", name);
          });
    }

    bool read_project_observations(const rapidjson::Value& val) noexcept
    {
        auto_stack s(this, "project parameters");

        return for_each_member(
          val, [&](const auto name, const auto& value) noexcept -> bool {
              if ("global"sv == name)
                  return read_project_plot_observations(value);

              if ("grid"sv == name)
                  return read_project_grid_observations(value);

              if ("graph"sv == name)
                  return read_project_graph_observations(value);

              if ("memory"sv == name)
                  return read_project_memory_observations(value);

              return error("unknown element: {}", name);
          });
    }

    bool convert_to_tn_model_ids(const unique_id_path&        path,
                                 std::optional<tree_node_id>& parent_id,
                                 std::optional<model_id>&     mdl_id) noexcept
    {
        auto_stack s(this, "project convert to tn model ids");

        if (auto ret_opt = pj().get_model_path(path); ret_opt.has_value()) {
            parent_id = ret_opt->first;
            mdl_id    = ret_opt->second;
            return true;
        }

        return error("fail to convert access to tree node and model ids");
    }

    bool convert_to_tn_id(const unique_id_path&        path,
                          std::optional<tree_node_id>& tn_id) noexcept
    {
        auto_stack s(this, "project convert to tn id");

        if (const auto id = pj().get_tn_id(path); is_defined(id)) {
            tn_id = id;
            return true;
        }

        return error("fail to convert access to tree node and model ids");
    }

    template<typename T, std::size_t L>
    bool clear(small_vector<T, L>& out) noexcept
    {
        out.clear();

        return true;
    }

    template<typename T, std::size_t L>
    bool push_back_string(small_vector<T, L>& out) noexcept
    {
        if (out.can_alloc(1)) {
            out.emplace_back(
              std::string_view{ temp_string.data(), temp_string.size() });
            return true;
        }
        return false;
    }

    bool read_project_unique_id_path(const rapidjson::Value& val,
                                     unique_id_path&         out) noexcept
    {
        auto_stack s(this, "project unique id path");

        return is_value_array(val) &&
               is_value_array_size_less(val, out.capacity()) && clear(out) &&
               for_each_array(
                 val,
                 [&](const auto /*i*/, const auto& value) noexcept -> bool {
                     return read_temp_string(value) && push_back_string(out);
                 });
    }

    bool read_color(const rapidjson::Value& val, color& c) noexcept
    {
        auto_stack s(this, "load color");

        return is_value_array(val) && is_value_array_size_equal(val, 4) &&
               for_each_array(
                 val, [&](const auto i, const auto& value) noexcept -> bool {
                     return read_temp_real(value) && copy_real_to(c[i]);
                 });
    }

    /// [numerator, denominator]: a real would lose the exact fraction.
    bool read_observer_timestep(const rapidjson::Value& val,
                                fraction&               timestep) noexcept
    {
        auto_stack s(this, "observer time step");

        std::array<i32, 2> v{};

        if (not(is_value_array(val) and is_value_array_size_equal(val, 2) and
                for_each_array(
                  val, [&](const auto i, const auto& value) noexcept -> bool {
                      return read_temp_i64(value) and copy_i64_to(v[i]);
                  })))
            return false;

        if (v[0] <= 0 or v[1] <= 0)
            return error("bad time step {}/{}", v[0], v[1]);

        timestep = fraction(v[0], v[1]);
        return true;
    }

    bool plot_observation_init(variable_observer&      plot,
                               const tree_node_id      parent_id,
                               const model_id          mdl_id,
                               const color&            c,
                               const plot_type_options t,
                               const std::string_view  name) noexcept
    {
        auto* tn = pj().tree_nodes.try_to_get(parent_id);
        if (not tn)
            return error("unknown plot observation tree node");

        const auto* uid = tn->model_id_to_unique_id.get(mdl_id);
        if (not uid)
            return error("plot observation of a model without unique id");

        plot.push_back(parent_id, mdl_id, c, t, name);
        tn->variable_observer_ids.set(*uid,
                                      pj().variable_observers.get_id(plot));
        return true;
    }

    bool read_project_plot_observation_child(const rapidjson::Value& val,
                                             variable_observer& plot) noexcept
    {
        auto_stack s(this, "project plot observation child");

        name_str                    str;
        std::optional<tree_node_id> parent_id;
        std::optional<model_id>     mdl_id;

        auto c = color{ 1.f, 0.5f, 1.0f, 0.f };
        auto t = plot_type_options::line;

        return for_each_member(
                 val,
                 [&](const auto name, const auto& value) noexcept -> bool {
                     unique_id_path path;
                     if ("name"sv == name)
                         return read_temp_string(value) && copy_string_to(str);

                     if ("access"sv == name)
                         return read_project_unique_id_path(value, path) &&
                                convert_to_tn_model_ids(path, parent_id,
                                                        mdl_id);

                     if ("color"sv == name)
                         return read_color(value, c);

                     if ("type"sv == name)
                         return read_temp_string(value) && copy_string_to(t);

                     return error("unknown element {}", name);
                 }) &&
               require(parent_id, "access") and require(mdl_id, "access") and
               plot_observation_init(plot, *parent_id, *mdl_id, c, t, str.sv());
    }

    bool read_project_plot_observation_children(
      const rapidjson::Value& val,
      variable_observer&      plot) noexcept
    {
        auto_stack s(this, "project plot observation children");

        i64 size = 0;

        return is_value_array(val) and
               copy_array_size(val, size) and // @TODO check un can-alloc
               for_each_array(
                 val,
                 [&](const auto /*i*/, const auto& value) noexcept -> bool {
                     return is_value_object(value) and
                            read_project_plot_observation_child(value, plot);
                 });
    }

    bool read_project_plot_observation(const rapidjson::Value& val) noexcept
    {
        auto_stack s(this, "project plot observation");

        auto vobs = undefined<variable_observer_id>();

        if (not for_first_member(
              val, "name"sv, [&](const rapidjson::Value& value) {
                  if (not read_temp_string(value))
                      return error("bad name attribute");

                  auto id = [&]() {
                      for (const auto& v : pj().variable_observers)
                          if (v.name == temp_string_sv())
                              return pj().variable_observers.get_id(v);

                      return undefined<variable_observer_id>();
                  }();

                  if (is_undefined(id)) {
                      if (not pj().variable_observers.can_alloc(1) and
                          not pj().variable_observers.grow<3, 2>())
                          return error(
                            "can not allocate more variable observers");

                      auto& new_vbos = pj().variable_observers.alloc();
                      new_vbos.name  = temp_string_sv();
                      id             = pj().variable_observers.get_id(new_vbos);
                  }

                  vobs = id;

                  return true;
              }))
            return false;

        // Missing in the older files.
        if (const auto it = val.FindMember("time-step");
            it != val.MemberEnd() and
            not read_observer_timestep(
              it->value, pj().variable_observers.get(vobs).timestep))
            return false;

        return for_first_member(val, "models"sv, [&](const auto& value) {
            return read_project_plot_observation_children(
              value, pj().variable_observers.get(vobs));
        });
    }

    bool read_project_plot_observations(const rapidjson::Value& val) noexcept
    {
        auto_stack s(this, "project plot observations");

        i64 size = 0;

        return is_value_array(val) && copy_array_size(val, size) &&
               project_variable_observers_can_alloc(size) &&
               for_each_array(
                 val,
                 [&](const auto /*i*/, const auto& value) noexcept -> bool {
                     return read_project_plot_observation(value);
                 });
    }

    bool graph_observation_init(graph_observer& graph,
                                tree_node_id    parent_id,
                                tree_node_id    graph_tn_id,
                                model_id        mdl_id) const
    {
        auto* parent     = pj().tree_nodes.try_to_get(parent_id);
        auto* mdl_parent = pj().tree_nodes.try_to_get(graph_tn_id);

        debug::ensure(parent and mdl_parent);

        if (parent and mdl_parent) {
            graph.parent_id = parent_id;
            graph.tn_id     = graph_tn_id;
            graph.mdl_id    = mdl_id;
            graph.compo_id  = mdl_parent->id;
            parent->graph_observer_ids.emplace_back(
              pj().graph_observers.get_id(graph));
            return true;
        }

        return false;
    }

    bool read_project_graph_observation(const rapidjson::Value& val,
                                        graph_observer&         graph) noexcept
    {
        auto_stack s(this, "project graph observation");

        std::optional<tree_node_id> parent_id;
        std::optional<tree_node_id> graph_tn_id;
        std::optional<model_id>     mdl_id;

        return for_each_member(
                 val,
                 [&](const auto name, const auto& value) noexcept -> bool {
                     unique_id_path path;

                     if ("name"sv == name)
                         return read_temp_string(value) &&
                                copy_string_to(graph.name);

                     if ("graph"sv == name)
                         return read_project_unique_id_path(value, path) &&
                                convert_to_tn_id(path, parent_id);

                     if ("access"sv == name)
                         return read_project_unique_id_path(value, path) &&
                                convert_to_tn_model_ids(path, graph_tn_id,
                                                        mdl_id);

                     if ("scale-min"sv == name)
                         return read_temp_real(value) &&
                                copy_real_to(graph.scale_min);

                     if ("scale-max"sv == name)
                         return read_temp_real(value) &&
                                copy_real_to(graph.scale_max);

                     if ("auto-scale"sv == name)
                         return read_bool(value, graph.auto_scale);

                     if ("hide-unobserved"sv == name)
                         return read_bool(value, graph.hide_unobserved);

                     if ("color-map"sv == name)
                         return read_temp_i64(value) &&
                                copy_i64_to(graph.color_map);

                     if ("time-step"sv == name)
                         return read_observer_timestep(value, graph.timestep);

                     return true;
                 }) and
               require(parent_id, "graph") and
               require(graph_tn_id, "access") and require(mdl_id, "access") and
               graph_observation_init(graph, *parent_id, *graph_tn_id, *mdl_id);
    }

    bool read_project_graph_observations(const rapidjson::Value& val) noexcept
    {
        auto_stack s(this, "project graph observations");

        i64 size = 0;

        return is_value_array(val) && copy_array_size(val, size) &&
               project_graph_observers_can_alloc(size) &&
               for_each_array(
                 val,
                 [&](const auto /*i*/, const auto& value) noexcept -> bool {
                     auto& graph = pj().graph_observers.alloc();
                     return read_project_graph_observation(value, graph);
                 });
    }

    bool grid_observation_init(grid_observer& grid,
                               tree_node_id   parent_id,
                               tree_node_id   grid_tn_id,
                               model_id       mdl_id) const
    {
        auto* parent     = pj().tree_nodes.try_to_get(parent_id);
        auto* mdl_parent = pj().tree_nodes.try_to_get(grid_tn_id);

        debug::ensure(parent and mdl_parent);

        if (parent and mdl_parent) {
            grid.parent_id = parent_id;
            grid.tn_id     = grid_tn_id;
            grid.mdl_id    = mdl_id;
            grid.compo_id  = mdl_parent->id;
            parent->grid_observer_ids.emplace_back(
              pj().grid_observers.get_id(grid));
            return true;
        }

        return false;
    }

    bool read_project_grid_observation(const rapidjson::Value& val,
                                       grid_observer&          grid) noexcept
    {
        auto_stack s(this, "project grid observation");

        std::optional<tree_node_id> parent_id;
        std::optional<tree_node_id> grid_tn_id;
        std::optional<model_id>     mdl_id;

        return for_each_member(
                 val,
                 [&](const auto name, const auto& value) noexcept -> bool {
                     unique_id_path path;

                     if ("name"sv == name)
                         return read_temp_string(value) &&
                                copy_string_to(grid.name);

                     if ("grid"sv == name)
                         return read_project_unique_id_path(value, path) &&
                                convert_to_tn_id(path, parent_id);

                     if ("access"sv == name)
                         return read_project_unique_id_path(value, path) &&
                                convert_to_tn_model_ids(path, grid_tn_id,
                                                        mdl_id);

                     if ("scale-min"sv == name)
                         return read_temp_real(value) &&
                                copy_real_to(grid.scale_min);

                     if ("scale-max"sv == name)
                         return read_temp_real(value) &&
                                copy_real_to(grid.scale_max);

                     if ("auto-scale"sv == name)
                         return read_bool(value, grid.auto_scale);

                     if ("color-map"sv == name)
                         return read_temp_i64(value) &&
                                copy_i64_to(grid.color_map);

                     if ("time-step"sv == name)
                         return read_observer_timestep(value, grid.timestep);

                     return true;
                 }) and
               require(parent_id, "grid") and require(grid_tn_id, "access") and
               require(mdl_id, "access") and
               grid_observation_init(grid, *parent_id, *grid_tn_id, *mdl_id);
    }

    bool read_project_memory_observation(const rapidjson::Value& val,
                                         memory_observer&        mem) noexcept
    {
        auto_stack s(this, "project memory observation");

        std::optional<tree_node_id> tn_id;
        std::optional<model_id>     mdl_id;

        return for_each_member(
                 val,
                 [&](const auto name, const auto& value) noexcept -> bool {
                     unique_id_path path;

                     if ("name"sv == name)
                         return read_temp_string(value) &&
                                copy_string_to(mem.name);

                     if ("access"sv == name)
                         return read_project_unique_id_path(value, path) &&
                                convert_to_tn_model_ids(path, tn_id, mdl_id);

                     if ("address"sv == name)
                         return read_temp_u64(value) &&
                                copy_u64_to(mem.address);

                     if ("rows"sv == name)
                         return read_temp_i64(value) && copy_i64_to(mem.rows);

                     if ("columns"sv == name)
                         return read_temp_i64(value) && copy_i64_to(mem.cols);

                     if ("scale-min"sv == name)
                         return read_temp_real(value) &&
                                copy_real_to(mem.scale_min);

                     if ("scale-max"sv == name)
                         return read_temp_real(value) &&
                                copy_real_to(mem.scale_max);

                     if ("color-map"sv == name)
                         return read_temp_i64(value) &&
                                copy_i64_to(mem.color_map);

                     return true;
                 }) and
               require(tn_id, "access") and
               require(mdl_id, "access") and [&]() noexcept
        {
            mem.tn_id  = *tn_id;
            mem.mdl_id = *mdl_id;
            return true;
        }
        ();
    }

    bool read_project_memory_observations(const rapidjson::Value& val) noexcept
    {
        auto_stack s(this, "project memory observations");

        i64 size = 0;

        return is_value_array(val) && copy_array_size(val, size) &&
               project_memory_observers_can_alloc(size) &&
               for_each_array(
                 val,
                 [&](const auto /*i*/, const auto& value) noexcept -> bool {
                     auto& mem = pj().memory_observers.alloc();
                     return read_project_memory_observation(value, mem);
                 });
    }

    bool read_project_grid_observations(const rapidjson::Value& val) noexcept
    {
        auto_stack s(this, "project grid observations");

        i64 size = 0;

        return is_value_array(val) && copy_array_size(val, size) &&
               project_grid_observers_can_alloc(size) &&
               for_each_array(
                 val,
                 [&](const auto /*i*/, const auto& value) noexcept -> bool {
                     auto& grid = pj().grid_observers.alloc();
                     return read_project_grid_observation(value, grid);
                 });
    }

    bool project_time_limit_affect(const double b,
                                   const double e) const noexcept
    {
        pj().sim.limits.set_bound(time_domain::from_real(b),
                                  time_domain::from_real(e));

        return true;
    }

    bool read_project(const rapidjson::Value& val,
                      const file_access&      files,
                      const component_access& ids) noexcept
    {
        auto_stack s(this, "project");

        double begin = { 0 };
        double end   = { 100 };

        return read_project_top_component(val, files, ids) &&
               for_each_member(
                 val,
                 [&](const auto name, const auto& value) noexcept -> bool {
                     if ("begin"sv == name)
                         return read_temp_real(value) and copy_real_to(begin);

                     if ("end"sv == name)
                         return read_temp_real(value) and copy_real_to(end);

                     if ("parameters"sv == name)
                         return read_project_parameters(value);

                     if ("observations"sv == name)
                         return read_project_observations(value);

                     return true;
                 }) and
               project_time_limit_affect(begin, end);
    }

    status parse_component(const rapidjson::Document& doc,
                           const file_access&         files,
                           component_access&          ids,
                           component_id               compo_id) noexcept
    {
        // A component is read again until its dependencies are read: the
        // internal component of the previous attempt must be released.
        ids.clear(compo_id);
        auto& compo = ids.components[compo_id];
        compo       = component{};
        m_reg = files.registry_of(ids.component_file_paths[compo_id].file);

        const auto read = doc.IsObject() ? read_component(doc.GetObject(),
                                                          files, ids, compo_id)
                                         : error("the root is not an object");
        flush_log(read);

        if (read) {
            compo.file_status = component_file_status::saved;
            return success();
        }

        ids.clear(compo_id);
        compo.file_status = missing_dependency
                              ? component_file_status::pending
                              : component_file_status::unreadable;
        return error_code(modeling_errc::json_invalid_component_format);
    }

    status parse_project(const rapidjson::Document& doc,
                         const file_access&         files,
                         const component_access&    ids) noexcept
    {
        m_reg = files.registry_of(pj().project_file);
        pj().clear();
        pj().sim.clear();

        const auto read = doc.IsObject()
                            ? read_project(doc.GetObject(), files, ids)
                            : error("the root is not an object");
        flush_log(read);

        return read ? success()
                    : error_code(modeling_errc::json_invalid_project_format);
    }
};

static expected<vector<char>> read_file(file& f) noexcept
{
    debug::ensure(f.is_open());
    debug::ensure(f.get_mode()[file_open_options::read] or
                  f.get_mode()[file_open_options::extended]);

    if (not(f.is_open() and (f.get_mode()[file_open_options::read] or
                             f.get_mode()[file_open_options::extended])))
        return error_code(std::errc::invalid_argument);

    auto buffer = f.read_entire_file();
    if (buffer.empty())
        return error_code(std::errc::io_error);

    return buffer;
}

static status parse_json_data(std::span<const char>  buffer,
                              rapidjson::Document&   doc,
                              const std::string_view path) noexcept
{
    // Without the full precision, a real read can differ in its last bit from
    // the real written: a model read from a file is not the model saved.
    doc.Parse<rapidjson::kParseNanAndInfFlag |
              rapidjson::kParseFullPrecisionFlag>(buffer.data(), buffer.size());

    if (doc.HasParseError()) {
        log(log_level::error, [&](auto& msg) {
            format(msg, "json error {}: {} (at offset {})", path,
                   rapidjson::GetParseError_En(doc.GetParseError()),
                   doc.GetErrorOffset());
        });
        return error_code(std::errc::executable_format_error);
    }

    return success();
}

//
//

struct json_writer {
    /// The registry of the file written: its references to the same registry
    /// are written without registry, so that a directory of components keeps
    /// its links when moved to another registry.
    registred_path_id m_reg = undefined<registred_path_id>();

    template<typename Writer>
    void write_registry(Writer&                 w,
                        const std::string_view  key,
                        const file_access&      files,
                        const registred_path_id id) const noexcept
    {
        if (id == m_reg)
            return;

        if (const auto* r = files.registred_paths.try_to_get(id)) {
            w.Key(key.data(), static_cast<rapidjson::SizeType>(key.size()));
            w.String(r->name.begin(),
                     static_cast<rapidjson::SizeType>(r->name.size()));
        }
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const bounded_integrator_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("X");
        writer.Double(p.reals[bounded_integrator_tag::X]);
        writer.Key("dQ");
        writer.Double(p.reals[bounded_integrator_tag::dQ]);

        if (const auto lower = p.reals[bounded_integrator_tag::lower];
            std::isfinite(lower)) {
            writer.Key("lower");
            writer.Double(lower);
        }

        if (const auto upper = p.reals[bounded_integrator_tag::upper];
            std::isfinite(upper)) {
            writer.Key("upper");
            writer.Double(upper);
        }

        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const table_tag,
               const component& compo,
               const parameter& p) noexcept
    {
        const auto source = enum_cast<external_source_definition::id>(
          p.integers[table_tag::source_content]);
        const auto extend = p.integers[table_tag::outside] ==
                            ordinal(table_outside::extend);

        writer.StartObject();

        if (compo.srcs.data.exists(source)) {
            writer.Key("source-id");
            writer.Uint64(get_index(source));
        }

        const auto outside = table_outside_names[extend ? 1 : 0];
        writer.Key("points");
        writer.Int64(p.integers[table_tag::points]);
        writer.Key("outside");
        writer.String(outside.data(),
                      static_cast<rapidjson::SizeType>(outside.size()));
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_integrator_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("X");
        writer.Double(p.reals[qss_integrator_tag::X]);
        writer.Key("dQ");
        writer.Double(p.reals[qss_integrator_tag::dQ]);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_inverse_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_multiplier_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_sum_2_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_sum_3_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_sum_4_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write_fifo(Writer& writer, const parameter& p) noexcept
    {
        const auto overflow_i = p.integers[queue_tag::i_overflow];
        const auto overflow   = 0 <= overflow_i and
                                  overflow_i < std::ssize(fifo_overflow_names)
                                  ? enum_cast<fifo_overflow>(overflow_i)
                                  : fifo_overflow::grow;
        const auto sv         = fifo_overflow_names[ordinal(overflow)];

        const auto capacity_i = p.integers[queue_tag::i_capacity];

        writer.Key("overflow");
        writer.String(sv.data(), static_cast<rapidjson::SizeType>(sv.size()));
        writer.Key("capacity");
        writer.Int64(0 < capacity_i and
                         capacity_i < std::numeric_limits<i32>::max()
                       ? capacity_i
                       : default_fifo_capacity);
    }

    template<std::size_t PortNumber, typename Writer>
    void write_priority(Writer& writer, const parameter& p) noexcept
    {
        static constexpr std::string_view n[] = { "selection-0", "selection-1",
                                                  "selection-2",
                                                  "selection-3" };

        writer.StartObject();
        for (std::size_t i = 0; i != PortNumber; ++i) {
            const auto type_i = p.integers[i];
            const auto type   = 0 <= type_i and
                                  type_i < std::ssize(priority_selection_names)
                                  ? enum_cast<priority_selection>(type_i)
                                  : priority_selection::maximum;
            const auto sv     = priority_selection_names[ordinal(type)];

            writer.Key(n[i].data(),
                       static_cast<rapidjson::SizeType>(n[i].size()));
            writer.String(sv.data(),
                          static_cast<rapidjson::SizeType>(sv.size()));
        }
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_priority_2_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        write_priority<2>(writer, p);
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_priority_3_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        write_priority<3>(writer, p);
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_priority_4_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        write_priority<4>(writer, p);
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_wsum_2_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();

        writer.Key("coeff-0");
        writer.Double(p.reals[qss_wsum_2_tag::coeff1]);
        writer.Key("coeff-1");
        writer.Double(p.reals[qss_wsum_2_tag::coeff2]);

        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_wsum_3_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();

        writer.Key("coeff-0");
        writer.Double(p.reals[qss_wsum_3_tag::coeff1]);
        writer.Key("coeff-1");
        writer.Double(p.reals[qss_wsum_3_tag::coeff2]);
        writer.Key("coeff-2");
        writer.Double(p.reals[qss_wsum_3_tag::coeff3]);

        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_wsum_4_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();

        writer.Key("coeff-0");
        writer.Double(p.reals[qss_wsum_4_tag::coeff1]);
        writer.Key("coeff-1");
        writer.Double(p.reals[qss_wsum_4_tag::coeff2]);
        writer.Key("coeff-2");
        writer.Double(p.reals[qss_wsum_4_tag::coeff3]);
        writer.Key("coeff-3");
        writer.Double(p.reals[qss_wsum_4_tag::coeff4]);

        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_compare_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("a-less-b");
        writer.Double(p.reals[qss_compare_tag::equal]);
        writer.Key("not-a-less-b");
        writer.Double(p.reals[qss_compare_tag::not_equal]);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_sin_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_cos_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_log_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_exp_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const counter_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        const auto type_i = p.integers[counter_tag::i_obs_type];
        const auto type   = 0 <= type_i and
                                type_i <
                                  std::ssize(counter::observation_type_names)
                              ? enum_cast<counter::observation_type>(type_i)
                              : counter::observation_type::event_number;
        const auto sv     = counter::observation_type_names[ordinal(type)];

        writer.StartObject();
        writer.Key("observation-type");
        writer.String(sv.data(), static_cast<rapidjson::SizeType>(sv.size()));
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const queue_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("ta");
        writer.Double(p.reals[queue_tag::sigma]);
        write_fifo(writer, p);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const dynamic_queue_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("source-id");
        writer.Uint64(get_index(enum_cast<external_source_definition::id>(
          p.integers[dynamic_queue_tag::source_ta])));
        write_fifo(writer, p);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const priority_queue_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("source-id");
        writer.Uint64(get_index(enum_cast<external_source_definition::id>(
          p.integers[priority_queue_tag::source_ta])));
        write_fifo(writer, p);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const single_server_queue_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("source-id");
        writer.Uint64(get_index(enum_cast<external_source_definition::id>(
          p.integers[single_server_queue_tag::source_ta])));
        writer.Key("rate");
        writer.Double(p.reals[single_server_queue_tag::rate]);
        write_fifo(writer, p);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const generator_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        const auto options = to_unsigned(p.integers[generator_tag::i_options]);
        const auto flags   = bitflags<generator::option>(options);
        const auto use_ta_src  = flags[generator::option::ta_use_source];
        const auto use_val_src = flags[generator::option::value_use_source];
        const auto scaled      = use_ta_src and
                            flags[generator::option::ta_source_scaled];

        writer.StartObject();

        writer.Key("ta-is-external");
        writer.Bool(use_ta_src);
        writer.Key("value-is-external");
        writer.Bool(use_val_src);

        // The key is written only when set: the files without scale stay
        // the same.
        if (scaled) {
            writer.Key("ta-is-scaled");
            writer.Bool(true);
        }

        if (use_ta_src) {
            writer.Key("source-ta-id");
            writer.Uint64(get_index(enum_cast<external_source_definition::id>(
              p.integers[generator_tag::source_ta])));
        }

        if (not use_ta_src or scaled) {
            writer.Key("sigma");
            writer.Double(p.reals[generator_tag::sigma]);
        }

        if (use_val_src) {
            writer.Key("source-value-id");
            writer.Uint64(get_index(enum_cast<external_source_definition::id>(
              p.integers[generator_tag::source_value])));
        } else {
            writer.Key("value");
            writer.Double(p.reals[generator_tag::value]);
        }

        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const constant_tag,
               const component& compo,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("value");
        writer.Double(p.reals[constant_tag::value]);
        writer.Key("offset");
        writer.Double(p.reals[constant_tag::offset]);
        writer.Key("type");

        const auto type = (0 <= p.integers[constant_tag::i_type] &&
                           p.integers[constant_tag::i_type] < 5)
                            ? enum_cast<constant::init_type>(
                                p.integers[constant_tag::i_type])
                            : constant::init_type::constant;

        switch (type) {
        case constant::init_type::constant:
            writer.String("constant");
            break;
        case constant::init_type::incoming_component_all:
            writer.String("incoming_component_all");
            break;
        case constant::init_type::outcoming_component_all:
            writer.String("outcoming_component_all");
            break;
        case constant::init_type::incoming_component_n: {
            writer.String("incoming_component_n");
            writer.Key("port");

            const auto port = enum_cast<port_id>(
              p.integers[constant_tag::i_port]);
            if (compo.x.exists(port)) {
                const auto& str = compo.x.get<port_str>(port);
                writer.String(str.c_str());
            } else {
                writer.String("");
            }
        } break;
        case constant::init_type::outcoming_component_n: {
            writer.String("outcoming_component_n");
            writer.Key("port");

            const auto port = enum_cast<port_id>(
              p.integers[constant_tag::i_port]);
            if (compo.y.exists(port)) {
                const auto& str = compo.y.get<port_str>(port);
                writer.String(str.c_str());
            } else {
                writer.String("");
            }
        } break;
        }

        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const sample_hold_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("ts");
        writer.Double(p.reals[sample_hold_tag::ts]);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const zero_order_hold_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const quantizer_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("step");
        writer.Double(p.reals[quantizer_tag::step]);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const integrate_and_fire_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("threshold");
        writer.Double(p.reals[integrate_and_fire_tag::threshold]);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const threshold_crossing_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("threshold");
        writer.Double(p.reals[threshold_crossing_tag::level]);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const pwm_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("period");
        writer.Double(p.reals[pwm_tag::period]);
        writer.Key("amplitude");
        writer.Double(p.reals[pwm_tag::amplitude]);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const sqrt_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }
    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const atan_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }
    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const tan_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }
    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const tanh_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }
    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const sigmoid_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }
    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const division_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }
    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const atan2_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }
    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const abs_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }
    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const sign_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }
    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const minimum_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }
    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const maximum_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const saturation_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("lower");
        writer.Double(p.reals[saturation_tag::lower]);
        writer.Key("upper");
        writer.Double(p.reals[saturation_tag::upper]);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const dead_zone_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("lower");
        writer.Double(p.reals[dead_zone_tag::lower]);
        writer.Key("upper");
        writer.Double(p.reals[dead_zone_tag::upper]);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const hysteresis_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("lower");
        writer.Double(p.reals[hysteresis_tag::lower]);
        writer.Key("upper");
        writer.Double(p.reals[hysteresis_tag::upper]);
        writer.Key("out-low");
        writer.Double(p.reals[hysteresis_tag::out_low]);
        writer.Key("out-high");
        writer.Double(p.reals[hysteresis_tag::out_high]);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const wrap_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("origin");
        writer.Double(p.reals[wrap_tag::origin]);
        writer.Key("modulo");
        writer.Double(p.reals[wrap_tag::modulo]);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_cross_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("threshold");
        writer.Double(p.reals[qss_cross_tag::threshold]);
        writer.Key("up");
        writer.Double(p.reals[qss_cross_tag::up_value]);
        writer.Key("bottom");
        writer.Double(p.reals[qss_cross_tag::bottom_value]);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_max_hold_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_min_hold_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_flipflop_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_power_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("n");
        writer.Double(p.reals[qss_power_tag::exponent]);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_gain_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("k");
        writer.Double(p.reals[qss_gain_tag::k]);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const qss_square_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const accumulator_2_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const time_func_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("function");
        writer.String(p.integers[time_func_tag::i_type] == 0   ? "time"
                      : p.integers[time_func_tag::i_type] == 1 ? "square"
                                                               : "sin");
        writer.Key("timestep");
        writer.Double(p.reals[time_func_tag::timestep]);
        writer.Key("offset");
        writer.Double(p.reals[time_func_tag::offset]);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const logical_and_2_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const logical_and_3_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const logical_or_2_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const logical_or_3_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const logical_xor_2_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const logical_d_flipflop_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const logical_memory_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();

        if (p.integers[logical_memory_tag::content_size] > 0) {
            writer.Key("source-content-id");
            writer.Uint64(get_index(enum_cast<external_source_definition::id>(
              p.integers[logical_memory_tag::source_content])));
            writer.Key("content-size");
            writer.Int64(p.integers[logical_memory_tag::content_size]);
        }

        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const logical_clock_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();
        writer.Key("period");
        writer.Double(p.reals[logical_clock_tag::period]);
        writer.Key("offset");
        writer.Double(p.reals[logical_clock_tag::offset]);
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer& writer,
               const file_access& /*files*/,
               const component_access& /*ids*/,
               const logical_invert_tag,
               const component& /*compo*/,
               const parameter& /*p*/) noexcept
    {
        writer.StartObject();
        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer&                 writer,
               const file_access&      files,
               const component_access& ids,
               const simulation_wrapper_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();

        const auto id = enum_cast<component_id>(
          p.integers[simulation_wrapper_tag::id]);

        if (ids.exists(id)) {
            writer.Key("sim");
            writer.StartObject();
            write_child_component_path(writer, files,
                                       ids.component_file_paths[id]);
            writer.EndObject();
        }

        const auto run  = p.integers[simulation_wrapper_tag::run];
        const auto name = 0 <= run and
                              std::cmp_less(
                                run,
                                std::size(simulation_wrapper::run_type_names))
                            ? simulation_wrapper::run_type_names[run]
                            : simulation_wrapper::run_type_names[0];
        writer.Key("run-type");
        writer.String(name.data(),
                      static_cast<rapidjson::SizeType>(name.size()));

        // If the component and the simulation_component exist, we stores the
        // number of factors and selections to indirectly define the number of
        // input and output port.

        if (ids.ids.exists(id)) {
            const auto sim_id = ids.components[id].id.sim_id;
            if (const auto* sim_c = ids.sim_components.try_to_get(sim_id)) {
                writer.Key("factors");
                writer.Int64(sim_c->factors.size());

                writer.Key("selections");
                writer.Int64(sim_c->selections.size());
            }
        }

        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer&                 writer,
               const file_access&      files,
               const component_access& ids,
               const hsm_wrapper_tag,
               const component& /*compo*/,
               const parameter& p) noexcept
    {
        writer.StartObject();

        const auto id = enum_cast<component_id>(
          p.integers[hsm_wrapper_tag::id]);

        if (ids.exists(id)) {
            const auto& f = ids.component_file_paths[id];

            writer.Key("hsm");
            writer.StartObject();
            write_child_component_path(writer, files, f);
            writer.EndObject();

            writer.Key("i1");
            writer.Int64(p.integers[hsm_wrapper_tag::i1]);
            writer.Key("i2");
            writer.Int64(p.integers[hsm_wrapper_tag::i2]);
            writer.Key("r1");
            writer.Double(p.reals[hsm_wrapper_tag::r1]);
            writer.Key("r2");
            writer.Double(p.reals[hsm_wrapper_tag::r2]);
            writer.Key("timeout");
            writer.Double(p.reals[hsm_wrapper_tag::timer]);

            // A wrapper reads its source if it is defined.
            if (p.integers[hsm_wrapper_tag::source_value] != 0) {
                writer.Key("source-id");
                writer.Uint64(
                  get_index(enum_cast<external_source_definition::id>(
                    p.integers[hsm_wrapper_tag::source_value])));
            }
        }

        writer.EndObject();
    }

    template<typename Writer>
    void write(Writer&                                         writer,
               std::string_view                                name,
               const hierarchical_state_machine::state_action& state) noexcept
    {
        writer.Key(name.data(), static_cast<rapidjson::SizeType>(name.size()));
        writer.StartObject();
        writer.Key("var-1");
        writer.Int(static_cast<int>(state.var1));
        writer.Key("var-2");
        writer.Int(static_cast<int>(state.var2));
        writer.Key("type");
        writer.Int(static_cast<int>(state.type));

        if (state.var2 == hierarchical_state_machine::variable::constant_i) {
            writer.Key("constant-i");
            writer.Int(state.constant.i);
        } else if (state.var2 ==
                   hierarchical_state_machine::variable::constant_r) {
            writer.Key("constant-r");
            writer.Double(state.constant.f);
        }

        writer.EndObject();
    }

    template<typename Writer>
    void write(
      Writer&                                             writer,
      std::string_view                                    name,
      const hierarchical_state_machine::condition_action& state) noexcept
    {
        writer.Key(name.data(), static_cast<rapidjson::SizeType>(name.size()));
        writer.StartObject();
        writer.Key("var-1");
        writer.Int(static_cast<int>(state.var1));
        writer.Key("var-2");
        writer.Int(static_cast<int>(state.var2));
        writer.Key("type");
        writer.Int(static_cast<int>(state.type));

        if (state.type == hierarchical_state_machine::condition_type::port) {
            u8 port = 0, mask = 0;
            state.get(port, mask);

            writer.Key("port");
            writer.Int(static_cast<int>(port));
            writer.Key("mask");
            writer.Int(static_cast<int>(mask));
        }

        if (state.var2 == hierarchical_state_machine::variable::constant_i) {
            writer.Key("constant-i");
            writer.Int(state.constant.i);
        } else if (state.var2 ==
                   hierarchical_state_machine::variable::constant_r) {
            writer.Key("constant-r");
            writer.Double(state.constant.f);
        }

        writer.EndObject();
    }

    template<typename Writer>
    void write_constant_source(
      const external_source_definition::constant_source& cst,
      Writer&                                            w) noexcept
    {
        w.Key("parameters");
        w.StartArray();
        for (const auto v : cst.data)
            w.Double(v);
        w.EndArray();
    }

    template<typename Writer>
    void write_binary_source(
      const file_access&                               files,
      const external_source_definition::binary_source& bin,
      Writer&                                          w) noexcept
    {
        if (const auto* f = files.file_paths.try_to_get(bin.file)) {
            w.Key("path");
            w.String(f->path.data(),
                     static_cast<rapidjson::SizeType>(f->path.size()));
        }
    }

    template<typename Writer>
    void write_text_source(const file_access&                             files,
                           const external_source_definition::text_source& txt,
                           Writer& w) noexcept
    {
        if (const auto* f = files.file_paths.try_to_get(txt.file)) {
            w.Key("path");
            w.String(f->path.data(),
                     static_cast<rapidjson::SizeType>(f->path.size()));
        }
    }

    template<typename Writer>
    void write_random_source(std::span<const real, 2> reals,
                             std::span<const i32, 2>  ints,
                             distribution_type        type,
                             const char*              type_key,
                             Writer&                  w) noexcept
    {
        w.Key(type_key);
        w.String(distribution_str(type));

        switch (type) {
        case distribution_type::uniform_int:
            w.Key("a");
            w.Int(ints[0]);
            w.Key("b");
            w.Int(ints[1]);
            break;

        case distribution_type::uniform_real:
            w.Key("a");
            w.Double(reals[0]);
            w.Key("b");
            w.Double(reals[1]);
            break;

        case distribution_type::bernouilli:
            w.Key("p");
            w.Double(reals[0]);
            ;
            break;

        case distribution_type::binomial:
            w.Key("t");
            w.Int(ints[0]);
            w.Key("p");
            w.Double(reals[0]);
            break;

        case distribution_type::negative_binomial:
            w.Key("t");
            w.Int(ints[0]);
            w.Key("p");
            w.Double(reals[0]);
            break;

        case distribution_type::geometric:
            w.Key("p");
            w.Double(reals[0]);
            break;

        case distribution_type::poisson:
            w.Key("mean");
            w.Double(reals[0]);
            break;

        case distribution_type::exponential:
            w.Key("lambda");
            w.Double(reals[0]);
            break;

        case distribution_type::gamma:
            w.Key("alpha");
            w.Double(reals[0]);
            w.Key("beta");
            w.Double(reals[1]);
            break;

        case distribution_type::weibull:
            w.Key("a");
            w.Double(reals[0]);
            w.Key("b");
            w.Double(reals[1]);
            break;

        case distribution_type::exterme_value:
            w.Key("a");
            w.Double(reals[0]);
            w.Key("b");
            w.Double(reals[1]);
            break;

        case distribution_type::normal:
            w.Key("mean");
            w.Double(reals[0]);
            w.Key("stddev");
            w.Double(reals[1]);
            break;

        case distribution_type::lognormal:
            w.Key("m");
            w.Double(reals[0]);
            w.Key("s");
            w.Double(reals[1]);
            break;

        case distribution_type::chi_squared:
            w.Key("n");
            w.Double(reals[0]);
            break;

        case distribution_type::cauchy:
            w.Key("a");
            w.Double(reals[0]);
            w.Key("b");
            w.Double(reals[1]);
            break;

        case distribution_type::fisher_f:
            w.Key("m");
            w.Double(reals[0]);
            w.Key("n");
            w.Double(reals[1]);
            break;

        case distribution_type::student_t:
            w.Key("n");
            w.Double(reals[0]);
            break;
        }
    }

    template<typename Writer>
    void write_random_source(
      const external_source_definition::random_source& rnd,
      Writer&                                          w) noexcept
    {
        return write_random_source(rnd.reals, rnd.ints, rnd.type,
                                   "distribution", w);
    }

    template<typename Writer>
    void write_child_component_path(Writer&            w,
                                    const file_access& files,
                                    const dir_path&    dir,
                                    const file_path&   file) noexcept
    {
        write_registry(w, "path", files, dir.parent);

        w.Key("directory");
        w.String(dir.path.begin(),
                 static_cast<rapidjson::SizeType>(dir.path.size()));

        w.Key("file");
        w.String(file.path.begin(),
                 static_cast<rapidjson::SizeType>(file.path.size()));
    }

    template<typename Writer>
    void write_child_component_path(Writer&                    w,
                                    const file_access&         files,
                                    const component_file_path& file) noexcept
    {
        if (auto* f = files.file_paths.try_to_get(file.file)) {
            if (auto* d = files.dir_paths.try_to_get(f->parent)) {
                if (auto* r = files.registred_paths.try_to_get(d->parent)) {
                    debug::ensure(not r->path.empty());
                    debug::ensure(not r->name.empty());
                    debug::ensure(not d->path.empty());
                    debug::ensure(not f->path.empty());

                    write_child_component_path(w, files, *d, *f);
                }
            }
        }
    }

    template<typename Writer>
    void write_child_component(const file_access&      files,
                               const component_access& ids,
                               const component_id      compo_id,
                               Writer&                 w) noexcept
    {
        if (ids.exists(compo_id)) {
            const auto& compo = ids.components[compo_id];
            const auto& file  = ids.component_file_paths[compo_id];

            w.Key("component-type");
            w.String(component_type_names[ordinal(compo.type)]);

            switch (compo.type) {
            case component_type::none:
                break;
            case component_type::grid:
                write_child_component_path(w, files, file);
                break;
            case component_type::graph:
                write_child_component_path(w, files, file);
                break;
            case component_type::generic:
                write_child_component_path(w, files, file);
                break;
            case component_type::hsm:
                write_child_component_path(w, files, file);
                break;
            case component_type::simulation:
                write_child_component_path(w, files, file);
                break;
            }
        } else {
            w.Key("component-type");
            w.String(component_type_names[ordinal(component_type::none)]);
        }
    }

    // template<typename Writer>
    // void write_child_model(const modeling&  mod,
    //                        const component& compo,
    //                        model&           mdl,
    //                        const parameter& p,
    //                        Writer&          w) noexcept
    //{
    //     w.Key("dynamics");

    //    dispatch(mdl, [&]<typename Dynamics>(Dynamics& dyn) noexcept {
    //        if constexpr (std::is_same_v<Dynamics, hsm_wrapper>) {
    //            write_modeling_dynamics(mod, w, dyn, p);
    //        } else if constexpr (std::is_same_v<Dynamics, constant>) {
    //            write(w, compo, dyn, p);
    //        } else {
    //            write(w, dyn, p);
    //        }
    //    });
    //}

    template<typename Writer>
    void write_connection_pack(const file_access&      files,
                               const component_access& ids,
                               const component&        compo,
                               const connection_pack&  con,
                               const bool              is_input,
                               Writer&                 w) noexcept
    {
        const auto& ports = is_input ? compo.x : compo.y;
        if (not ports.exists(con.parent_port))
            return;

        const bool by_component = is_defined(con.child_component);
        if (by_component) {
            if (not ids.exists(con.child_component))
                return;

            const auto& child       = ids.components[con.child_component];
            const auto& child_ports = is_input ? child.x : child.y;
            if (not child_ports.exists(con.child_port))
                return;
        } else if (con.child_port_name.empty()) {
            return;
        }

        w.StartObject();
        w.Key("type");
        w.String(is_input ? "input-pack" : "output-pack");
        w.Key("port");
        w.String(ports.template get<port_str>(con.parent_port).c_str());
        w.Key("child-port");
        if (by_component) {
            const auto& child = ids.components[con.child_component];
            w.String((is_input ? child.x : child.y)
                       .template get<port_str>(con.child_port)
                       .c_str());
            write_child_component(files, ids, con.child_component, w);
        } else {
            w.String(con.child_port_name.c_str());
        }
        w.EndObject();
    }

    template<typename Writer>
    void write_connection_packs(const file_access&      files,
                                const component_access& ids,
                                const component&        compo,
                                Writer&                 w) noexcept
    {
        for (const auto& con : compo.input_connection_pack)
            write_connection_pack(files, ids, compo, con, true, w);

        for (const auto& con : compo.output_connection_pack)
            write_connection_pack(files, ids, compo, con, false, w);
    }

    template<typename Writer>
    void write_child(const file_access&              files,
                     const component_access&         ids,
                     const component&                compo,
                     const generic_component&        gen,
                     const generic_component::child& ch,
                     Writer&                         w) noexcept
    {
        const auto child_id  = gen.children.get_id(ch);
        const auto child_idx = get_index(child_id);

        w.StartObject();
        w.Key("id");
        w.Uint64(get_index(child_id));

        w.Key("x");
        w.Double(gen.children_positions[child_idx].x);
        w.Key("y");
        w.Double(gen.children_positions[child_idx].y);
        w.Key("name");
        w.String(gen.children_names[child_idx].c_str());

        w.Key("configurable");
        w.Bool(ch.flags[child_flags::configurable]);

        w.Key("observable");
        w.Bool(ch.flags[child_flags::observable]);

        if (ch.type == child_type::component) {
            const auto compo_id = ch.id.compo_id;
            if (ids.exists(compo_id)) {
                w.Key("type");
                w.String("component");

                write_child_component(files, ids, compo_id, w);
            }
        } else {
            const auto  type  = ch.id.mdl_type;
            const auto& param = gen.children_parameters[child_idx];

            w.Key("type");
            w.String(dynamics_type_names[ordinal(type)]);

            w.Key("dynamics");
            dispatch(
              ch.id.mdl_type,
              [&]<typename Tag>(const Tag tag, auto& files, auto& ids,
                                auto& compo, auto& param, auto& w) noexcept {
                  write(w, files, ids, tag, compo, param);
              },
              files, ids, compo, param, w);
        }

        w.EndObject();
    }

    template<typename Writer>
    void write_generic_component_children(const file_access&       files,
                                          const component_access&  ids,
                                          const component&         compo,
                                          const generic_component& simple_compo,
                                          Writer&                  w) noexcept
    {
        w.Key("children");
        w.StartArray();

        for (const auto& c : simple_compo.children)
            write_child(files, ids, compo, simple_compo, c, w);

        w.EndArray();
    }

    template<typename Writer>
    void write_component_ports(const component& compo, Writer& w) noexcept
    {
        if (not compo.x.empty()) {
            w.Key("x");
            w.StartArray();

            compo.x.for_each([&](auto /*id*/, const auto& type, const auto& str,
                                 auto& pos) noexcept {
                w.StartObject();
                w.Key("name");
                w.String(str.c_str());
                w.Key("type");
                w.String(port_option_names[ordinal(type)]);
                w.Key("x");
                w.Double(pos.x);
                w.Key("y");
                w.Double(pos.y);
                w.EndObject();
            });

            w.EndArray();
        }

        if (not compo.y.empty()) {
            w.Key("y");
            w.StartArray();

            compo.y.for_each([&](auto /*id*/, const auto& type, const auto& str,
                                 auto& pos) noexcept {
                w.StartObject();
                w.Key("name");
                w.String(str.c_str());
                w.Key("type");
                w.String(port_option_names[ordinal(type)]);
                w.Key("x");
                w.Double(pos.x);
                w.Key("y");
                w.Double(pos.y);
                w.EndObject();
            });

            w.EndArray();
        }
    }

    template<typename Writer>
    void write_input_connection(const component_access&         ids,
                                const component&                parent,
                                const generic_component&        gen,
                                const port_id                   x,
                                const generic_component::child& dst,
                                const connection::port          dst_x,
                                Writer&                         w) noexcept
    {
        w.StartObject();
        w.Key("type");
        w.String("input");
        w.Key("port");
        w.String(parent.x.get<port_str>(x).c_str());
        w.Key("destination");
        w.Uint64(get_index(gen.children.get_id(dst)));
        w.Key("port-destination");

        if (dst.type == child_type::model) {
            w.Int(dst_x.model);
        } else {
            if (ids.exists(dst.id.compo_id)) {
                const auto& compo_child = ids.components[dst.id.compo_id];
                if (compo_child.x.exists(dst_x.compo))
                    w.String(compo_child.x.get<port_str>(dst_x.compo).c_str());
            }
        }

        w.EndObject();
    }

    template<typename Writer>
    void write_output_connection(const component_access&         ids,
                                 const component&                parent,
                                 const generic_component&        gen,
                                 const port_id                   y,
                                 const generic_component::child& src,
                                 const connection::port          src_y,
                                 Writer&                         w) noexcept
    {
        w.StartObject();
        w.Key("type");
        w.String("output");
        w.Key("port");
        w.String(parent.y.get<port_str>(y).c_str());
        w.Key("source");
        w.Uint64(get_index(gen.children.get_id(src)));
        w.Key("port-source");

        if (src.type == child_type::model) {
            w.Int(src_y.model);
        } else {
            if (ids.exists(src.id.compo_id)) {
                const auto& compo_child = ids.components[src.id.compo_id];
                if (compo_child.y.exists(src_y.compo)) {
                    w.String(compo_child.y.get<port_str>(src_y.compo).c_str());
                }
            }
        }
        w.EndObject();
    }

    template<typename Writer>
    void write_internal_connection(const component_access&         ids,
                                   const generic_component&        gen,
                                   const generic_component::child& src,
                                   const connection::port          src_y,
                                   const generic_component::child& dst,
                                   const connection::port          dst_x,
                                   Writer&                         w) noexcept
    {
        const char* src_str = nullptr;
        const char* dst_str = nullptr;
        int         src_int = -1;
        int         dst_int = -1;

        if (src.type == child_type::component) {
            if (ids.exists(src.id.compo_id)) {
                auto& compo = ids.components[src.id.compo_id];
                if (compo.y.exists(src_y.compo))
                    src_str = compo.y.get<port_str>(src_y.compo).c_str();
            }
        } else
            src_int = src_y.model;

        if (dst.type == child_type::component) {
            if (ids.exists(dst.id.compo_id)) {
                auto& compo = ids.components[dst.id.compo_id];
                if (compo.x.exists(dst_x.compo))
                    dst_str = compo.x.get<port_str>(dst_x.compo).c_str();
            }
        } else
            dst_int = dst_x.model;

        if ((src_str or src_int >= 0) and (dst_str or dst_int >= 0)) {
            w.StartObject();
            w.Key("type");
            w.String("internal");
            w.Key("source");
            w.Uint64(get_index(gen.children.get_id(src)));
            w.Key("port-source");
            if (src_str)
                w.String(src_str);
            else
                w.Int(src_int);

            w.Key("destination");
            w.Uint64(get_index(gen.children.get_id(dst)));
            w.Key("port-destination");
            if (dst_str)
                w.String(dst_str);
            else
                w.Int(dst_int);
            w.EndObject();
        }
    }

    template<typename Writer>
    void write_generic_component_connections(const file_access&       files,
                                             const component_access&  ids,
                                             const component&         compo,
                                             const generic_component& gen,
                                             Writer& w) noexcept
    {
        w.Key("connections");
        w.StartArray();

        for (const auto& con : gen.connections)
            if (auto* c_src = gen.children.try_to_get(con.src); c_src)
                if (auto* c_dst = gen.children.try_to_get(con.dst); c_dst)
                    write_internal_connection(ids, gen, *c_src, con.index_src,
                                              *c_dst, con.index_dst, w);

        for (const auto& con : gen.input_connections)
            if (auto* c = gen.children.try_to_get(con.dst); c)
                if (compo.x.exists(con.x))
                    write_input_connection(ids, compo, gen, con.x, *c, con.port,
                                           w);

        for (const auto& con : gen.output_connections)
            if (auto* c = gen.children.try_to_get(con.src); c)
                if (compo.y.exists(con.y))
                    write_output_connection(ids, compo, gen, con.y, *c,
                                            con.port, w);

        write_connection_packs(files, ids, compo, w);

        w.EndArray();
    }

    template<typename Writer>
    void write_generic_component(const file_access&       files,
                                 const component_access&  ids,
                                 const component&         compo,
                                 const generic_component& s_compo,
                                 Writer&                  w) noexcept
    {
        write_generic_component_children(files, ids, compo, s_compo, w);
        write_generic_component_connections(files, ids, compo, s_compo, w);
    }

    template<typename Writer>
    void write_grid_component(const file_access&      files,
                              const component_access& ids,
                              const component&        compo,
                              const grid_component&   grid,
                              Writer&                 w) noexcept
    {
        w.Key("rows");
        w.Int(grid.row());
        w.Key("columns");
        w.Int(grid.column());
        w.Key("in-ports");
        w.String(grid_port_names[ordinal(grid.in_ports)].data());
        w.Key("out-ports");
        w.String(grid_port_names[ordinal(grid.out_ports)].data());
        w.Key("wrap");
        w.String(grid_wrap_names[ordinal(grid.wrapping)].data());
        w.Key("neighbors");
        w.String(grid_neighborhood_names[ordinal(grid.neighbors)].data());

        w.Key("children");
        w.StartArray();
        for (const auto elem : grid.children()) {
            w.StartObject();
            write_child_component(files, ids, elem, w);
            w.EndObject();
        }
        w.EndArray();

        w.Key("connections");
        w.StartArray();
        for (const auto& con : grid.input_connections) {
            const auto pos            = grid.pos(con.row, con.col);
            const auto child_compo_id = grid.children()[pos];

            if (ids.exists(child_compo_id)) {
                const auto& c = ids.components[child_compo_id];
                if (c.x.exists(con.id)) {
                    w.StartObject();
                    w.Key("type");
                    w.String("input");
                    w.Key("row");
                    w.Int(con.row);
                    w.Key("col");
                    w.Int(con.col);
                    w.Key("id");
                    w.String(c.x.get<port_str>(con.id).c_str());
                    w.Key("x");
                    w.String(compo.x.get<port_str>(con.x).c_str());
                    w.EndObject();
                }
            }
        }

        for (const auto& con : grid.output_connections) {
            const auto pos            = grid.pos(con.row, con.col);
            const auto child_compo_id = grid.children()[pos];

            if (ids.exists(child_compo_id)) {
                const auto& c = ids.components[child_compo_id];
                if (c.y.exists(con.id)) {
                    w.StartObject();
                    w.Key("type");
                    w.String("output");
                    w.Key("row");
                    w.Int(con.row);
                    w.Key("col");
                    w.Int(con.col);
                    w.Key("id");
                    w.String(c.y.get<port_str>(con.id).c_str());
                    w.Key("y");
                    w.String(compo.y.get<port_str>(con.y).c_str());
                    w.EndObject();
                }
            }
        }

        write_connection_packs(files, ids, compo, w);

        w.EndArray();
    }

    template<typename Writer>
    void write_graph_component(const file_access&      files,
                               const component_access& ids,
                               const component&        compo,
                               const graph_component&  g,
                               Writer&                 w) noexcept
    {
        w.Key("graph-type");
        w.String("dot-file");

        static const graph empty;
        const auto*        graph_ptr = ids.graph_of(g);
        const auto&        gr        = graph_ptr ? *graph_ptr : empty;

        const auto* file = files.file_paths.try_to_get(gr.file);
        const auto* dir  = file ? files.dir_paths.try_to_get(file->parent)
                                : nullptr;

        if (file) {
            if (dir) {
                write_registry(w, "path", files, dir->parent);
                w.Key("dir");
                w.String(dir->path.begin(),
                         static_cast<rapidjson::SizeType>(dir->path.size()));
            }
            w.Key("file");
            w.String(file->path.begin(),
                     static_cast<rapidjson::SizeType>(file->path.size()));
        }

        if (auto f = files.get_fs_path(gr.file); f.has_value()) {
            if (not write_dot_file(files, ids, gr, *f,
                                   files.registry_of(gr.file))) {
                log(
                  log_level::error,
                  [](auto& m, const auto* dir, const auto* file) noexcept {
                      format(m, "dot-writer: fail to write {} in {}",
                             dir ? dir->path.c_str() : "?",
                             file ? file->path.c_str() : "?");
                  },
                  dir, file);
            }
        } else {
            using namespace std::string_view_literals;

            log(log_level::error, "dot-writer: file path is undefined"sv);
        }

        w.Key("connections");
        w.StartArray();
        for (const auto& con : g.input_connections) {
            if (not gr.nodes.exists(con.v))
                continue;

            const auto child_compo_id = gr.node_components[con.v];
            if (not ids.exists(child_compo_id))
                continue;

            const auto& c = ids.components[child_compo_id];
            if (c.x.exists(con.id)) {
                w.StartObject();
                w.Key("type");
                w.String("input");
                w.Key("v");
                w.Int(get_index(con.v));
                w.Key("id");
                w.String(c.x.get<port_str>(con.id).c_str());
                w.Key("x");
                w.String(compo.x.get<port_str>(con.x).c_str());
                w.EndObject();
            }
        }

        for (const auto& con : g.output_connections) {
            if (not gr.nodes.exists(con.v))
                continue;

            const auto child_compo_id = gr.node_components[con.v];
            if (not ids.exists(child_compo_id))
                continue;

            const auto& c = ids.components[child_compo_id];
            if (c.y.exists(con.id)) {
                w.StartObject();
                w.Key("type");
                w.String("output");
                w.Key("v");
                w.Int(get_index(con.v));
                w.Key("id");
                w.String(c.y.get<port_str>(con.id).c_str());
                w.Key("y");
                w.String(compo.y.get<port_str>(con.y).c_str());
                w.EndObject();
            }
        }

        write_connection_packs(files, ids, compo, w);

        w.EndArray();
    }

    template<typename Writer>
    void write_hierarchical_state_machine_state(
      const hierarchical_state_machine::state& state,
      const std::string_view&                  name,
      const position&                          pos,
      const std::integral auto                 index,
      Writer&                                  w) noexcept
    {
        w.StartObject();
        w.Key("id");
        w.Uint(static_cast<u32>(index));

        if (not name.empty()) {
            w.Key("name");
            w.String(name.data(),
                     static_cast<rapidjson::SizeType>(name.size()));
        }

        write(w, "enter", state.enter_action);
        write(w, "exit", state.exit_action);
        write(w, "if", state.if_action);
        write(w, "else", state.else_action);
        write(w, "condition", state.condition);

        w.Key("if-transition");
        w.Int(state.if_transition);
        w.Key("else-transition");
        w.Int(state.else_transition);
        w.Key("super-id");
        w.Int(state.super_id);
        w.Key("sub-id");
        w.Int(state.sub_id);

        w.Key("x");
        w.Double(pos.x);
        w.Key("y");
        w.Double(pos.y);

        w.EndObject();
    }

    template<typename Writer>
    void write_hierarchical_state_machine(const hierarchical_state_machine& hsm,
                                          std::span<const name_str> names,
                                          std::span<const position> positions,
                                          Writer&                   w) noexcept
    {
        w.Key("states");
        w.StartArray();

        constexpr auto length = hierarchical_state_machine::max_number_of_state;
        constexpr auto invalid = hierarchical_state_machine::invalid_state_id;

        std::array<bool, length> states_to_write{};
        states_to_write.fill(false);

        if (hsm.top_state != invalid)
            states_to_write[hsm.top_state] = true;

        for (auto i = 0; i != length; ++i) {
            if (hsm.states[i].if_transition != invalid)
                states_to_write[hsm.states[i].if_transition] = true;
            if (hsm.states[i].else_transition != invalid)
                states_to_write[hsm.states[i].else_transition] = true;
            if (hsm.states[i].super_id != invalid)
                states_to_write[hsm.states[i].super_id] = true;
            if (hsm.states[i].sub_id != invalid)
                states_to_write[hsm.states[i].sub_id] = true;
        }

        if (not positions.empty()) {
            for (auto i = 0; i != length; ++i) {
                if (states_to_write[i]) {
                    write_hierarchical_state_machine_state(
                      hsm.states[i], names[i].sv(), positions[i], i, w);
                }
            }
        }
        w.EndArray();

        w.Key("top");
        w.Uint(hsm.top_state);
    }

    template<typename Writer>
    void write_hsm_component(const hsm_component& hsm, Writer& w) noexcept
    {
        write_hierarchical_state_machine(
          hsm.machine, std::span{ hsm.names.begin(), hsm.names.size() },
          std::span{ hsm.positions.begin(), hsm.positions.size() }, w);

        w.Key("i1");
        w.Int(hsm.i1);
        w.Key("i2");
        w.Int(hsm.i2);
        w.Key("r1");
        w.Double(hsm.r1);
        w.Key("r2");
        w.Double(hsm.r2);
        w.Key("timeout");
        w.Double(time_domain::to_real(hsm.timeout));
        if (is_defined(hsm.src)) {
            w.Key("source-id");
            w.Uint64(get_index(hsm.src));
        }
        w.Key("constants");
        w.StartArray();
        for (const auto& c : hsm.machine.constants)
            w.Double(c);
        w.EndArray();
    }

    template<typename Writer>
    void write_simulation_component(const file_access&          files,
                                    const simulation_component& sim,
                                    Writer&                     w) noexcept
    {
        if (auto* file = files.file_paths.try_to_get(sim.file_id)) {
            if (auto* dir = files.dir_paths.try_to_get(file->parent)) {
                write_registry(w, "path", files, dir->parent);

                {
                    const auto view = dir->path.sv();
                    w.Key("directory");
                    w.String(view.data(),
                             static_cast<rapidjson::SizeType>(view.size()));
                }

                {
                    const auto view = file->path.sv();
                    w.Key("file");
                    w.String(view.data(),
                             static_cast<rapidjson::SizeType>(view.size()));
                }
            }
        }

        // Written only when set: the files without replication stay the same.
        if (sim.replications > 1u) {
            w.Key("replications");
            w.Uint(sim.replications);
        }

        if (sim.seed != simulation_component::default_seed) {
            w.Key("seed");
            w.Uint64(sim.seed);
        }

        w.Key("factors");
        w.StartArray();
        for (const auto id : sim.factors) {
            const auto* name   = sim.factors.get<name_str>(id).c_str();
            const auto& access = sim.factors.get<unique_id_path>(id);
            const auto  type   = sim.factors.get<factor_type>(id);

            w.StartObject();
            w.Key("name");
            w.String(name);

            w.Key("type");
            w.String(factor_type_names[ordinal(type)].data(),
                     static_cast<rapidjson::SizeType>(
                       factor_type_names[ordinal(type)].size()));

            w.Key("access");
            write_project_unique_id_path(w, access);

            // Written only when set: the files without link stay the same.
            if (const auto group = sim.factors.get<factor_link>(id).group;
                group != 0u) {
                w.Key("link");
                w.Uint(group);
            }

            switch (type) {
            case factor_type::single:
            case factor_type::single_add:
            case factor_type::single_mult:
                w.Key("value");
                w.Double(sim.factors.get<single_factor>(id).value);
                break;

            case factor_type::fixed:
            case factor_type::fixed_add:
            case factor_type::fixed_mult:
                w.Key("values");
                w.StartArray();
                for (const auto v : sim.factors.get<fixed_factor>(id).values)
                    w.Double(v);
                w.EndArray();
                break;

            case factor_type::random:
            case factor_type::random_add:
            case factor_type::random_mult:
                const auto& rnd = sim.factors.get<random_factor>(id);
                w.Key("values");
                w.StartObject();
                write_random_source(rnd.reals, rnd.ints, rnd.dist, "type", w);
                w.EndObject();
                w.Key("count");
                w.Uint64(rnd.count);
                break;
            }

            w.EndObject();
        }
        w.EndArray();

        w.Key("selections");
        w.StartArray();
        for (const auto id : sim.selections) {
            const auto* name   = sim.selections.get<name_str>(id).c_str();
            const auto& access = sim.selections.get<unique_id_path>(id);
            const auto  crit   = sim.selections.get<criteria_type>(id);

            w.StartObject();
            w.Key("name");
            w.String(name);

            w.Key("access");
            write_project_unique_id_path(w, access);

            w.Key("criteria");
            w.String(criteria_type_names[ordinal(crit)].data(),
                     static_cast<rapidjson::SizeType>(
                       criteria_type_names[ordinal(crit)].size()));
            w.EndObject();
        }
        w.EndArray();

        w.Key("objective");
        w.StartObject();
        w.Key("method");
        w.String(
          optimization_method_names[ordinal(sim.objective.method)].data(),
          static_cast<rapidjson::SizeType>(
            optimization_method_names[ordinal(sim.objective.method)].size()));

        w.Key("type");
        w.String(
          optimization_type_names[ordinal(sim.objective.type)].data(),
          static_cast<rapidjson::SizeType>(
            optimization_type_names[ordinal(sim.objective.type)].size()));

        switch (sim.objective.method) {
        case optimization_method::weighted_sum:
            w.Key("weighted-sum-parameters");
            w.StartObject();
            w.Key("norm");
            w.String(
              norm_type_names[ordinal(sim.objective.weighted_sum_params.norm)]
                .data(),
              static_cast<rapidjson::SizeType>(
                norm_type_names[ordinal(sim.objective.weighted_sum_params.norm)]
                  .size()));

            w.Key("types");
            w.StartArray();
            for (auto i = 0,
                      e = length(sim.objective.weighted_sum_params.types);
                 i != e; ++i) {
                w.String(
                  optimization_type_names
                    [ordinal(sim.objective.weighted_sum_params.types[i])]
                      .data(),
                  static_cast<rapidjson::SizeType>(
                    optimization_type_names
                      [ordinal(sim.objective.weighted_sum_params.types[i])]
                        .size()));
            }
            w.EndArray();

            w.Key("weights");
            w.StartArray();
            for (auto i = 0,
                      e = length(sim.objective.weighted_sum_params.weights);
                 i != e; ++i) {
                w.Double(sim.objective.weighted_sum_params.weights[i]);
            }
            w.EndArray();

            w.EndObject();
            break;

        case optimization_method::epsilon_constrained:
            w.Key("epsilon-constrained-parameters");
            w.StartObject();

            w.Key("epsilons");
            w.StartArray();
            for (auto i = 0,
                      e = length(
                        sim.objective.epsilon_constrained_params.epsilons);
                 i != e; ++i) {
                w.Double(sim.objective.epsilon_constrained_params.epsilons[i]);
            }
            w.EndArray();
            w.Key("operations");

            w.StartArray();
            for (auto i = 0,
                      e = length(
                        sim.objective.epsilon_constrained_params.operations);
                 i != e; ++i) {
                const auto name = operation_type_names[ordinal(
                  sim.objective.epsilon_constrained_params.operations[i])];
                w.String(name.data(),
                         static_cast<rapidjson::SizeType>(name.size()));
            }
            w.EndArray();

            if (sim.selections.exists(
                  sim.objective.epsilon_constrained_params.primary)) {
                w.Key("primary");
                w.String(sim.selections
                           .get<name_str>(
                             sim.objective.epsilon_constrained_params.primary)
                           .c_str());
            }

            w.EndObject();
            break;

        case optimization_method::simple:
            w.Key("simple-parameters");
            w.StartObject();
            if (sim.selections.exists(sim.objective.simple_params.primary)) {
                w.Key("primary");
                w.String(sim.selections
                           .get<name_str>(sim.objective.simple_params.primary)
                           .c_str());
            }
            w.EndObject();
            break;
        }

        w.EndObject();
    }

    template<typename Writer>
    void do_component_save(Writer&                 w,
                           const file_access&      files,
                           const component_access& ids,
                           const component_id      compo_id,
                           const component&        compo) noexcept
    {
        m_reg = files.registry_of(ids.component_file_paths[compo_id].file);

        w.StartObject();

        w.Key("name");
        w.String(compo.name.c_str());

        if (not compo.srcs.data.empty()) {
            w.Key("sources");
            w.StartArray();

            const auto& names = compo.srcs.data.get<name_str>();

            for (const auto id : compo.srcs.data) {
                w.StartObject();
                w.Key("id");
                w.Uint64(get_index(id));
                w.Key("name");
                w.String(names[id].c_str());
                w.Key("type");

                const auto
                  type = compo.srcs.data
                           .get<external_source_definition::source_element>(id)
                           .type;
                w.String(external_source_type_string[ordinal(type)]);

                switch (type) {
                case source_type::constant:
                    write_constant_source(
                      compo.srcs.data
                        .get<external_source_definition::source_element>(id)
                        .cst,
                      w);
                    break;

                case source_type::binary_file:
                    write_binary_source(
                      files,
                      compo.srcs.data
                        .get<external_source_definition::source_element>(id)
                        .bin,
                      w);
                    break;

                case source_type::text_file:
                    write_text_source(
                      files,
                      compo.srcs.data
                        .get<external_source_definition::source_element>(id)
                        .txt,
                      w);
                    break;

                case source_type::random:
                    write_random_source(
                      compo.srcs.data
                        .get<external_source_definition::source_element>(id)
                        .rnd,
                      w);
                    break;

                default:
                    unreachable();
                }

                w.EndObject();
            }

            w.EndArray();
        }

        w.Key("colors");
        w.StartArray();
        const auto& color = ids.component_colors[compo_id];
        w.Double(color[0]);
        w.Double(color[1]);
        w.Double(color[2]);
        w.Double(color[3]);
        w.EndArray();

        write_component_ports(compo, w);

        w.Key("type");
        w.String(component_type_names[ordinal(compo.type)]);

        switch (compo.type) {
        case component_type::none:
            break;

        case component_type::generic: {
            auto* p = ids.generic_components.try_to_get(compo.id.generic_id);
            if (p)
                write_generic_component(files, ids, compo, *p, w);
        } break;

        case component_type::grid: {
            auto* p = ids.grid_components.try_to_get(compo.id.grid_id);
            if (p)
                write_grid_component(files, ids, compo, *p, w);
        } break;

        case component_type::graph: {
            auto* p = ids.graph_components.try_to_get(compo.id.graph_id);
            if (p)
                write_graph_component(files, ids, compo, *p, w);
        } break;

        case component_type::hsm: {
            auto* p = ids.hsm_components.try_to_get(compo.id.hsm_id);
            if (p)
                write_hsm_component(*p, w);
        } break;

        case component_type::simulation:
            auto* p = ids.sim_components.try_to_get(compo.id.sim_id);
            if (p)
                write_simulation_component(files, *p, w);
            break;
        }

        w.EndObject();
    }

    /*****************************************************************************
     *
     * project file write part
     *
     ****************************************************************************/

    template<typename Writer>
    void write_color(Writer& w, const color& c) noexcept
    {
        // The shortest decimal of the float, 0.9 and not 0.8999999761581421,
        // reads back as the same float. The readers want a double: 1.0 and
        // not 1.
        w.StartArray();
        for (int i = 0; i < 4; ++i) {
            char       buffer[32];
            const auto ret = fmt::format_to_n(buffer, sizeof(buffer) - 2, "{}",
                                              static_cast<float>(c[i]));
            auto       len = static_cast<std::size_t>(ret.out - buffer);
            if (std::string_view(buffer, len).find_first_of(".e") ==
                std::string_view::npos) {
                buffer[len++] = '.';
                buffer[len++] = '0';
            }
            w.RawValue(buffer, len, rapidjson::kNumberType);
        }
        w.EndArray();
    }

    template<typename Writer>
    void write_observer_timestep(Writer& w, const fraction& timestep) noexcept
    {
        w.Key("time-step");
        w.StartArray();
        w.Int(timestep.numerator());
        w.Int(timestep.denominator());
        w.EndArray();
    }

    template<typename Writer>
    void write_project_unique_id_path(Writer&               w,
                                      const unique_id_path& path) noexcept
    {
        w.StartArray();
        for (const auto& elem : path)
            w.String(elem.data(),
                     static_cast<rapidjson::SizeType>(elem.size()));
        w.EndArray();
    }

    constexpr static std::array<float, 4> color_white{ 1.f, 1.f, 1.f, 0.f };

    template<typename Writer>
    void do_project_save_parameters(Writer&                 w,
                                    const project&          pj,
                                    const file_access&      files,
                                    const component_access& ids) noexcept
    {
        w.Key("parameters");

        w.StartObject();
        do_project_save_global_parameters(w, pj, files, ids);
        w.EndObject();
    }

    template<typename Writer>
    void do_project_save_variable_observation(Writer&        w,
                                              const project& pj) noexcept
    {
        if (pj.variable_observers.empty())
            return;

        w.Key("global");
        w.StartArray();

        for (const auto& vobs : pj.variable_observers) {
            unique_id_path path;

            w.StartObject();
            w.Key("name");
            w.String(vobs.name.begin(),
                     static_cast<rapidjson::SizeType>(vobs.name.size()));
            write_observer_timestep(w, vobs.timestep);

            w.Key("models");
            w.StartArray();

            for (const auto id : vobs.subs) {
                w.StartObject();
                const auto tn  = vobs.subs.template get<tree_node_id>(id);
                const auto mdl = vobs.subs.template get<model_id>(id);
                const auto str = vobs.subs.template get<name_str>(id);
                const auto col = vobs.subs.template get<color>(id);
                const auto opt = vobs.subs.template get<plot_type_options>(id);

                if (not str.empty()) {
                    w.Key("name");
                    w.String(str.data(), static_cast<int>(str.size()));
                }

                w.Key("access");
                pj.build_unique_id_path(tn, mdl, path);
                write_project_unique_id_path(w, path);

                w.Key("color");
                write_color(w, col);

                if (opt != plot_type_options::line) {
                    w.Key("type");
                    w.String(plot_type_option_names[ordinal(opt)].data());
                }
                w.EndObject();
            }

            w.EndArray();
            w.EndObject();
        }

        w.EndArray();
    }

    template<typename Writer>
    void do_project_save_grid_observations(Writer&        w,
                                           const project& pj) noexcept
    {
        if (pj.grid_observers.empty())
            return;

        w.Key("grid");
        w.StartArray();

        for (const auto& grid : pj.grid_observers) {
            w.StartObject();
            w.Key("name");
            w.String(grid.name.begin(),
                     static_cast<rapidjson::SizeType>(grid.name.size()));

            unique_id_path path;

            w.Key("grid");
            pj.build_unique_id_path(grid.parent_id, path);
            write_project_unique_id_path(w, path);

            w.Key("access");
            pj.build_unique_id_path(grid.tn_id, grid.mdl_id, path);
            write_project_unique_id_path(w, path);

            w.Key("scale-min");
            w.Double(grid.scale_min);
            w.Key("scale-max");
            w.Double(grid.scale_max);
            w.Key("auto-scale");
            w.Bool(grid.auto_scale);
            w.Key("color-map");
            w.Int(grid.color_map);
            write_observer_timestep(w, grid.timestep);

            w.EndObject();
        }

        w.EndArray();
    }

    template<typename Writer>
    void do_project_save_memory_observations(Writer&        w,
                                             const project& pj) noexcept
    {
        if (pj.memory_observers.empty())
            return;

        w.Key("memory");
        w.StartArray();

        for (const auto& mem : pj.memory_observers) {
            w.StartObject();
            w.Key("name");
            w.String(mem.name.begin(),
                     static_cast<rapidjson::SizeType>(mem.name.size()));

            unique_id_path path;
            w.Key("access");
            pj.build_unique_id_path(mem.tn_id, mem.mdl_id, path);
            write_project_unique_id_path(w, path);

            w.Key("address");
            w.Uint(mem.address);
            w.Key("rows");
            w.Int(mem.rows);
            w.Key("columns");
            w.Int(mem.cols);
            w.Key("scale-min");
            w.Double(mem.scale_min);
            w.Key("scale-max");
            w.Double(mem.scale_max);
            w.Key("color-map");
            w.Int(mem.color_map);

            w.EndObject();
        }

        w.EndArray();
    }

    template<typename Writer>
    void do_project_save_graph_observations(Writer&        w,
                                            const project& pj) noexcept
    {
        if (pj.graph_observers.empty())
            return;

        w.Key("graph");
        w.StartArray();

        for (const auto& graph : pj.graph_observers) {
            w.StartObject();
            w.Key("name");
            w.String(graph.name.begin(),
                     static_cast<rapidjson::SizeType>(graph.name.size()));

            unique_id_path path;

            w.Key("graph");
            pj.build_unique_id_path(graph.parent_id, path);
            write_project_unique_id_path(w, path);

            w.Key("access");
            pj.build_unique_id_path(graph.tn_id, graph.mdl_id, path);
            write_project_unique_id_path(w, path);

            w.Key("scale-min");
            w.Double(graph.scale_min);
            w.Key("scale-max");
            w.Double(graph.scale_max);
            w.Key("auto-scale");
            w.Bool(graph.auto_scale);
            w.Key("hide-unobserved");
            w.Bool(graph.hide_unobserved);
            w.Key("color-map");
            w.Int(graph.color_map);
            write_observer_timestep(w, graph.timestep);

            w.EndObject();
        }

        w.EndArray();
    }

    template<typename Writer>
    void do_project_save_observations(Writer& w, const project& pj) noexcept
    {
        w.Key("observations");

        w.StartObject();
        do_project_save_variable_observation(w, pj);
        do_project_save_grid_observations(w, pj);
        do_project_save_graph_observations(w, pj);
        do_project_save_memory_observations(w, pj);
        w.EndObject();
    }

    template<typename Writer>
    void write_parameter(Writer& w, const parameter& param) noexcept
    {
        w.StartObject();
        w.Key("real");
        w.StartArray();
        for (auto elem : param.reals)
            w.Double(elem);
        w.EndArray();
        w.Key("integer");
        w.StartArray();
        for (auto elem : param.integers)
            w.Int64(elem);
        w.EndArray();
        w.EndObject();
    }

    template<typename Writer>
    void do_project_save_global_parameters(Writer&                 w,
                                           const project&          pj,
                                           const file_access&      files,
                                           const component_access& ids) noexcept
    {
        w.Key("global");
        w.StartArray();

        auto& names   = pj.parameters.get<name_str>();
        auto& tn_ids  = pj.parameters.get<tree_node_id>();
        auto& mdl_ids = pj.parameters.get<model_id>();
        auto& params  = pj.parameters.get<parameter>();

        for (const auto id : pj.parameters) {
            if (not pj.is_parameter_changed(id))
                continue;

            w.StartObject();
            w.Key("name");
            w.String(names[id].begin(), rapidjson::SizeType(names[id].size()));

            unique_id_path path;
            w.Key("access");
            pj.build_unique_id_path(tn_ids[id], mdl_ids[id], path);
            write_project_unique_id_path(w, path);

            const auto* mdl = pj.sim.models.try_to_get(mdl_ids[id]);
            const auto* tn  = pj.tree_nodes.try_to_get(tn_ids[id]);
            if (mdl and tn and ids.exists(tn->id) and
                is_parameter_written_by_name(mdl->type)) {
                w.Key("dynamics");
                dispatch(mdl->type, [&]<typename Tag>(const Tag tag) noexcept {
                    write(w, files, ids, tag, ids.components[tn->id],
                          params[id]);
                });
            } else {
                w.Key("parameter");
                write_parameter(w, params[id]);
            }

            w.EndObject();
        }

        w.EndArray();
    }

    template<typename Writer>
    void do_project_save_component(Writer&            w,
                                   const file_access& files,
                                   const component&   compo,
                                   const dir_path&    dir,
                                   const file_path&   file) noexcept
    {
        w.Key("component-type");
        w.String(component_type_names[ordinal(compo.type)]);

        if (compo.type == component_type::none)
            return;

        write_registry(w, "component-path", files, dir.parent);

        w.Key("component-directory");
        w.String(dir.path.c_str(),
                 static_cast<rapidjson::SizeType>(dir.path.size()));

        w.Key("component-file");
        w.String(file.path.c_str(),
                 static_cast<rapidjson::SizeType>(file.path.size()));
    }

    template<typename Writer>
    status do_project_save(Writer&                 w,
                           const project&          pj,
                           const file_access&      files,
                           const component_access& ids,
                           const component_id      compo_id) noexcept
    {
        debug::ensure(ids.exists(compo_id));

        const auto& compo = ids.components[compo_id];
        const auto& file  = ids.component_file_paths[compo_id];

        if (is_undefined(file.file))
            return make_error(modeling_errc::file_error);

        const auto* fil = files.file_paths.try_to_get(file.file);
        if (!fil)
            return make_error(modeling_errc::file_error);

        const auto* dir = files.dir_paths.try_to_get(fil->parent);
        if (!dir)
            return make_error(modeling_errc::directory_error);
        if (dir->path.empty())
            return make_error(modeling_errc::directory_error);

        const auto* reg = files.registred_paths.try_to_get(dir->parent);
        if (!reg)
            return make_error(modeling_errc::recorded_directory_error);
        if (reg->path.empty())
            return make_error(modeling_errc::directory_error);
        if (reg->name.empty())
            return make_error(modeling_errc::recorded_directory_error);

        w.StartObject();

        w.Key("begin");
        w.Double(time_domain::to_real(pj.sim.limits.begin()));
        w.Key("end");
        w.Double(time_domain::to_real(pj.sim.limits.end()));

        m_reg = files.registry_of(pj.project_file);
        do_project_save_component(w, files, compo, *dir, *fil);
        do_project_save_parameters(w, pj, files, ids);
        do_project_save_observations(w, pj);
        w.EndObject();

        return success();
    }
};

static status load_component(const file_access&     files,
                             component_access&      ids,
                             const component_id     compo_id,
                             std::span<const char>  json,
                             const std::string_view path,
                             component_id*          waited_for) noexcept
{
    debug::ensure(ids.exists(compo_id));

    rapidjson::Document doc;
    if (auto ret = parse_json_data(json, doc, path); ret.has_error()) {
        ids.components[compo_id]
          .file_status = component_file_status::unreadable;
        return ret.error();
    }

    json_reader reader(path);
    auto        ret = reader.parse_component(doc, files, ids, compo_id);
    if (waited_for)
        *waited_for = reader.waited_for;

    return ret;
}

static status load_project(project&                pj,
                           const file_access&      files,
                           const component_access& ids,
                           std::span<const char>   json,
                           const std::string_view  path) noexcept
{
    rapidjson::Document doc;
    if (auto ret = parse_json_data(json, doc, path); ret.has_error())
        return ret.error();

    return json_reader(pj, path).parse_project(doc, files, ids);
}

status load_component(const file_access&     files,
                      component_access&      ids,
                      const component_id     compo_id,
                      file&                  io,
                      const std::string_view path,
                      component_id*          waited_for) noexcept
{
    auto buffer = read_file(io);
    if (buffer.has_error())
        return buffer.error();

    return load_component(files, ids, compo_id,
                          std::span<const char>(buffer->data(), buffer->size()),
                          path, waited_for);
}

status load_component(const file_access&    files,
                      component_access&     ids,
                      const component_id    compo_id,
                      std::span<const char> json) noexcept
{
    return load_component(files, ids, compo_id, json, std::string_view{},
                          nullptr);
}

status load_project(project&                pj,
                    const file_access&      files,
                    const component_access& ids,
                    file&                   io,
                    const std::string_view  path) noexcept
{
    auto buffer = read_file(io);
    if (buffer.has_error())
        return buffer.error();

    return load_project(pj, files, ids,
                        std::span<const char>(buffer->data(), buffer->size()),
                        path);
}

status load_project(project&                pj,
                    const file_access&      files,
                    const component_access& ids,
                    std::span<const char>   json) noexcept
{
    return load_project(pj, files, ids, json, std::string_view{});
}

/** Calls @c fn with a rapidjson writer configured by @c print. */
template<typename Stream, typename Function>
static auto with_writer(Stream&                 os,
                        const json_pretty_print print,
                        Function&&              fn) noexcept
{
    if (print == json_pretty_print::off) {
        rapidjson::Writer<Stream, rapidjson::UTF8<>, rapidjson::UTF8<>,
                          rapidjson::CrtAllocator,
                          rapidjson::kWriteNanAndInfFlag>
          w(os);
        return fn(w);
    }

    rapidjson::PrettyWriter<Stream, rapidjson::UTF8<>, rapidjson::UTF8<>,
                            rapidjson::CrtAllocator,
                            rapidjson::kWriteNanAndInfFlag>
      w(os);
    w.SetIndent(' ', 2);
    if (print == json_pretty_print::indent_2_one_line_array)
        w.SetFormatOptions(rapidjson::kFormatSingleLineArray);

    return fn(w);
}

static bool is_writable(const file& io) noexcept
{
    return io.is_open() and (io.get_mode()[file_open_options::write] or
                             io.get_mode()[file_open_options::extended]);
}

static vector<char> to_vector(const rapidjson::StringBuffer& buffer) noexcept
{
    vector<char> out(static_cast<int>(buffer.GetSize()));
    std::copy_n(buffer.GetString(), buffer.GetSize(), out.data());

    return out;
}

template<typename Stream>
static status save_component(Stream&                 os,
                             const file_access&      files,
                             const component_access& ids,
                             const component_id      compo_id,
                             const json_pretty_print print) noexcept
{
    if (not ids.exists(compo_id))
        return make_error(modeling_errc::component_not_found);

    with_writer(os, print, [&](auto& w) noexcept {
        json_writer{}.do_component_save(w, files, ids, compo_id,
                                        ids.components[compo_id]);
    });

    return success();
}

template<typename Stream>
static status save_project(Stream&                 os,
                           const project&          pj,
                           const file_access&      files,
                           const component_access& ids,
                           const json_pretty_print print) noexcept
{
    const auto head_id = pj.head();

    if (not ids.exists(head_id))
        return make_error(project_errc::empty_project);

    const auto* parent = pj.tree_nodes.try_to_get(pj.tn_head());
    if (not parent)
        return make_error(project_errc::empty_project);

    debug::ensure(head_id == parent->id);

    return with_writer(os, print, [&](auto& w) noexcept {
        return json_writer{}.do_project_save(w, pj, files, ids, head_id);
    });
}

status save_component(const file_access&      files,
                      const component_access& ids,
                      const component_id      compo_id,
                      file&                   io,
                      const json_pretty_print print) noexcept
{
    if (not is_writable(io))
        return make_error(std::errc::invalid_argument);

    char                       buffer[4096];
    rapidjson::FileWriteStream os(io.to_file(), buffer, sizeof(buffer));

    return save_component(os, files, ids, compo_id, print);
}

expected<vector<char>> save_component(const file_access&      files,
                                      const component_access& ids,
                                      const component_id      compo_id,
                                      const json_pretty_print print) noexcept
{
    rapidjson::StringBuffer buffer;
    buffer.Reserve(4096u);

    if (auto ret = save_component(buffer, files, ids, compo_id, print);
        ret.has_error())
        return ret.error();

    return to_vector(buffer);
}

status save_project(const project&          pj,
                    const file_access&      files,
                    const component_access& ids,
                    file&                   io,
                    const json_pretty_print print) noexcept
{
    if (not is_writable(io))
        return make_error(std::errc::invalid_argument);

    char                       buffer[4096];
    rapidjson::FileWriteStream os(io.to_file(), buffer, sizeof(buffer));

    return save_project(os, pj, files, ids, print);
}

expected<vector<char>> save_project(const project&          pj,
                                    const file_access&      files,
                                    const component_access& ids,
                                    const json_pretty_print print) noexcept
{
    rapidjson::StringBuffer buffer;
    buffer.Reserve(4096u);

    if (auto ret = save_project(buffer, pj, files, ids, print); ret.has_error())
        return ret.error();

    return to_vector(buffer);
}

/*
 * Journal of commands
 */

static constexpr std::string_view command_type_names[] = {
    "none",         "new-model",      "free-model",
    "copy-model",   "new-connection", "free-connection",
    "new-observer", "free-observer",  "send-message"
};

static_assert(std::size(command_type_names) ==
              static_cast<std::size_t>(command_type::send_message) + 1u);

/// The unique identifiers of the tree nodes from the child of the root to
/// @c tn: the root has no identifier in its parent.
static unique_id_path journal_tn_path(const project&     pj,
                                      const tree_node_id tn_id) noexcept
{
    unique_id_path path;

    for (const auto* tn                   = pj.tree_nodes.try_to_get(tn_id);
         tn and tn->tree.get_parent(); tn = tn->tree.get_parent())
        path.emplace_back(tn->unique_id);

    std::reverse(path.begin(), path.end());
    return path;
}

static const tree_node* journal_tn(
  const project&                     pj,
  const rapidjson::Value::ConstArray path) noexcept
{
    const auto* tn = pj.tree_nodes.try_to_get(pj.tn_head());

    for (const auto& name : path) {
        if (not tn or not name.IsString())
            return nullptr;

        const auto sub = tn->get_tree_node_id(
          std::string_view(name.GetString(), name.GetStringLength()));
        tn = sub.has_value() ? pj.tree_nodes.try_to_get(*sub) : nullptr;
    }

    return tn;
}

template<typename Writer>
static void journal_write_tn(Writer&            w,
                             const project&     pj,
                             const tree_node_id tn_id) noexcept
{
    w.StartArray();
    for (const auto& name : journal_tn_path(pj, tn_id))
        w.String(name.c_str(), static_cast<rapidjson::SizeType>(name.size()));
    w.EndArray();
}

/// A model by its tree node and its unique identifier if it has one, by its
/// identifier in the simulation otherwise.
template<typename Writer>
static void journal_write_model(Writer&        w,
                                const project& pj,
                                const model_id mdl_id) noexcept
{
    w.StartObject();

    for (const auto& tn : pj.tree_nodes) {
        if (const auto uid = tn.get_unique_id(mdl_id); not uid.empty()) {
            w.Key("tree-node");
            journal_write_tn(w, pj, pj.tree_nodes.get_id(tn));
            w.Key("name");
            w.String(uid.data(), static_cast<rapidjson::SizeType>(uid.size()));
            w.EndObject();
            return;
        }
    }

    w.Key("id");
    w.Uint64(ordinal(mdl_id));
    w.EndObject();
}

template<typename Writer>
static void journal_write_entry(Writer&                       w,
                                const project&                pj,
                                const command_journal::entry& e) noexcept
{
    const auto& d = e.cmd.data;

    w.StartObject();
    w.Key("step");
    w.Uint64(e.step);
    w.Key("time");
    w.Double(time_domain::to_real(e.t));
    w.Key("type");
    w.String(command_type_names[ordinal(e.cmd.type)].data());

    const auto connection = [&](const auto& c) noexcept {
        w.Key("tree-node");
        journal_write_tn(w, pj, c.tn_id);
        w.Key("source");
        journal_write_model(w, pj, c.mdl_src_id);
        w.Key("port-source");
        w.Int(c.port_src);
        w.Key("destination");
        journal_write_model(w, pj, c.mdl_dst_id);
        w.Key("port-destination");
        w.Int(c.port_dst);
    };

    const auto in_tree_node = [&](const auto& c) noexcept {
        w.Key("tree-node");
        journal_write_tn(w, pj, c.tn_id);
        w.Key("model");
        journal_write_model(w, pj, c.mdl_id);
    };

    switch (e.cmd.type) {
    case command_type::none:
        break;
    case command_type::new_model:
        w.Key("tree-node");
        journal_write_tn(w, pj, d.new_model.tn_id);
        w.Key("dynamics");
        w.String(dynamics_type_names[ordinal(d.new_model.type)]);
        w.Key("x");
        w.Double(d.new_model.x);
        w.Key("y");
        w.Double(d.new_model.y);
        break;
    case command_type::free_model:
        in_tree_node(d.free_model);
        break;
    case command_type::copy_model:
        in_tree_node(d.copy_model);
        break;
    case command_type::new_connection:
        connection(d.new_connection);
        break;
    case command_type::free_connection:
        connection(d.free_connection);
        break;
    case command_type::new_observer:
        in_tree_node(d.new_observer);
        break;
    case command_type::free_observer:
        in_tree_node(d.free_observer);
        break;
    case command_type::send_message:
        w.Key("model");
        journal_write_model(w, pj, d.send_message.mdl_id);
        w.Key("value");
        w.Double(d.send_message.value);
        break;
    }

    w.EndObject();
}

template<typename Stream>
static status save_journal(Stream&                 os,
                           const project&          pj,
                           const command_journal&  journal,
                           const json_pretty_print print) noexcept
{
    with_writer(os, print, [&](auto& w) noexcept {
        w.StartObject();
        w.Key("project");
        w.String(pj.name.c_str(),
                 static_cast<rapidjson::SizeType>(pj.name.size()));
        w.Key("commands");
        w.StartArray();
        for (const auto& e : journal.entries())
            journal_write_entry(w, pj, e);
        w.EndArray();
        w.EndObject();
    });

    return success();
}

status save_journal(const project&          pj,
                    const command_journal&  journal,
                    file&                   io,
                    const json_pretty_print print) noexcept
{
    if (not is_writable(io))
        return make_error(std::errc::invalid_argument);

    char                       buffer[4096];
    rapidjson::FileWriteStream os(io.to_file(), buffer, sizeof(buffer));

    return save_journal(os, pj, journal, print);
}

expected<vector<char>> save_journal(const project&          pj,
                                    const command_journal&  journal,
                                    const json_pretty_print print) noexcept
{
    rapidjson::StringBuffer buffer;
    buffer.Reserve(4096u);

    if (auto ret = save_journal(buffer, pj, journal, print); ret.has_error())
        return ret.error();

    return to_vector(buffer);
}

/// Reads a journal with the plain rapidjson interface: the format is small
/// and flat, the errors are the two errors of the journal.
class journal_reader
{
public:
    explicit journal_reader(const project& pj) noexcept
      : m_pj(pj)
    {}

    status read(const rapidjson::Document& doc,
                command_journal&           journal) noexcept
    {
        if (not doc.IsObject() or not doc.HasMember("commands") or
            not doc["commands"].IsArray())
            return format_error();

        journal.clear();

        for (const auto& v : doc["commands"].GetArray()) {
            command_journal::entry e;
            irt_check(read_entry(v, e));

            if (not journal.push(e))
                return format_error();
        }

        return success();
    }

private:
    const project& m_pj;

    static status format_error() noexcept
    {
        return make_error(project_errc::journal_format_error);
    }

    static status model_error() noexcept
    {
        return make_error(project_errc::journal_model_error);
    }

    static bool get_u64(const rapidjson::Value& v,
                        const char*             key,
                        u64&                    out) noexcept
    {
        if (not v.HasMember(key) or not v[key].IsUint64())
            return false;

        out = v[key].GetUint64();
        return true;
    }

    static bool get_real(const rapidjson::Value& v,
                         const char*             key,
                         real&                   out) noexcept
    {
        if (not v.HasMember(key) or not v[key].IsNumber())
            return false;

        out = static_cast<real>(v[key].GetDouble());
        return true;
    }

    static bool get_time(const rapidjson::Value& v,
                         const char*             key,
                         time&                   out) noexcept
    {
        if (not v.HasMember(key) or not v[key].IsNumber())
            return false;

        out = time_domain::from_real(v[key].GetDouble());
        return true;
    }

    static bool get_port(const rapidjson::Value& v,
                         const char*             key,
                         i8&                     out) noexcept
    {
        if (not v.HasMember(key) or not v[key].IsInt())
            return false;

        const auto p = v[key].GetInt();
        if (p < 0 or p > std::numeric_limits<i8>::max())
            return false;

        out = static_cast<i8>(p);
        return true;
    }

    status get_tn(const rapidjson::Value& v, tree_node_id& out) const noexcept
    {
        if (not v.HasMember("tree-node") or not v["tree-node"].IsArray())
            return format_error();

        const auto* tn = journal_tn(m_pj, v["tree-node"].GetArray());
        if (not tn)
            return model_error();

        out = m_pj.tree_nodes.get_id(*tn);
        return success();
    }

    /// A model of the build of the project, or a model created by an earlier
    /// command (by its identifier, not checked).
    status get_model(const rapidjson::Value& v,
                     const char*             key,
                     model_id&               out) const noexcept
    {
        if (not v.HasMember(key) or not v[key].IsObject())
            return format_error();

        const auto& m = v[key];

        if (m.HasMember("id")) {
            u64 id = 0;
            if (not get_u64(m, "id", id))
                return format_error();

            out = static_cast<model_id>(id);
            return success();
        }

        if (not m.HasMember("name") or not m["name"].IsString())
            return format_error();

        tree_node_id tn_id;
        irt_check(get_tn(m, tn_id));

        const auto* tn  = m_pj.tree_nodes.try_to_get(tn_id);
        const auto  mdl = tn->get_model_id(
          std::string_view(m["name"].GetString(), m["name"].GetStringLength()));
        if (not mdl.has_value())
            return model_error();

        out = *mdl;
        return success();
    }

    template<typename T>
    status read_in_tree_node(const rapidjson::Value& v, T& c) const noexcept
    {
        irt_check(get_tn(v, c.tn_id));
        return get_model(v, "model", c.mdl_id);
    }

    template<typename T>
    status read_connection(const rapidjson::Value& v, T& c) const noexcept
    {
        irt_check(get_tn(v, c.tn_id));
        irt_check(get_model(v, "source", c.mdl_src_id));
        irt_check(get_model(v, "destination", c.mdl_dst_id));

        if (not get_port(v, "port-source", c.port_src) or
            not get_port(v, "port-destination", c.port_dst))
            return format_error();

        return success();
    }

    status read_entry(const rapidjson::Value& v,
                      command_journal::entry& e) const noexcept
    {
        if (not v.IsObject() or not get_u64(v, "step", e.step) or
            not get_time(v, "time", e.t) or not v.HasMember("type") or
            not v["type"].IsString())
            return format_error();

        const auto type = std::string_view(v["type"].GetString(),
                                           v["type"].GetStringLength());
        const auto it   = std::ranges::find(command_type_names, type);
        if (it == std::end(command_type_names))
            return format_error();

        e.cmd.type = static_cast<command_type>(
          std::distance(std::begin(command_type_names), it));

        auto& d = e.cmd.data;

        switch (e.cmd.type) {
        case command_type::none:
            return success();

        case command_type::new_model: {
            if (not v.HasMember("dynamics") or not v["dynamics"].IsString())
                return format_error();

            const auto dyn = get_dynamics_type(std::string_view(
              v["dynamics"].GetString(), v["dynamics"].GetStringLength()));
            real       x = 0, y = 0;
            if (not dyn.has_value() or not get_real(v, "x", x) or
                not get_real(v, "y", y))
                return format_error();

            d.new_model = command::new_model_t{ .tn_id = {},
                                                .type  = *dyn,
                                                .x     = static_cast<float>(x),
                                                .y = static_cast<float>(y) };
            return get_tn(v, d.new_model.tn_id);
        }

        case command_type::free_model:
            d.free_model = {};
            return read_in_tree_node(v, d.free_model);

        case command_type::copy_model:
            d.copy_model = {};
            return read_in_tree_node(v, d.copy_model);

        case command_type::new_connection:
            d.new_connection = {};
            return read_connection(v, d.new_connection);

        case command_type::free_connection:
            d.free_connection = {};
            return read_connection(v, d.free_connection);

        case command_type::new_observer:
            d.new_observer = {};
            return read_in_tree_node(v, d.new_observer);

        case command_type::free_observer:
            d.free_observer = {};
            return read_in_tree_node(v, d.free_observer);

        case command_type::send_message: {
            d.send_message = {};
            irt_check(get_model(v, "model", d.send_message.mdl_id));

            if (not get_real(v, "value", d.send_message.value))
                return format_error();

            // A named model is in the build: it must be a constant.
            if (const auto* mdl = m_pj.sim.models.try_to_get(
                  d.send_message.mdl_id);
                mdl and mdl->type != dynamics_type::constant)
                return model_error();

            return success();
        }
        }

        return format_error();
    }
};

status load_journal(const project&        pj,
                    command_journal&      journal,
                    std::span<const char> json) noexcept
{
    rapidjson::Document doc;
    if (auto ret = parse_json_data(json, doc, "journal"); ret.has_error())
        return make_error(project_errc::journal_format_error);

    return journal_reader(pj).read(doc, journal);
}

status load_journal(const project&   pj,
                    command_journal& journal,
                    file&            io) noexcept
{
    auto buffer = read_file(io);
    if (buffer.has_error())
        return buffer.error();

    return load_journal(pj, journal,
                        std::span<const char>(buffer->data(), buffer->size()));
}

} //  irt
