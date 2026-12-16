// Copyright (c) 2020 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#ifndef ORG_VLEPROJECT_IRRITATOR_2020
#define ORG_VLEPROJECT_IRRITATOR_2020

#include <irritator/container.hpp>
#include <irritator/error.hpp>
#include <irritator/macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>

#include <cmath>
#include <cstring>
#include <new>

namespace irt {

/* * * * * *
 *
 * log / journal API
 *
 * * * * * */

//! Enumeration class used everywhere in irritator to produce log data.
enum class log_level : u8 {
    emergency,
    alert,
    critical,
    error,
    warning,
    notice,
    info,
    debug
};

using log_record_message = small_string<512>;

struct log_record {
    u64 ts; /**< @c ts corresponds to the creation date of the message since
               epoch (see @c get_time_since_epoch()). */
    std::thread::id    tid;
    log_record_message msg;
    log_level          level;
};

using thread_journal = static_circular_buffer<log_record, 4096>;

inline thread_local thread_journal* current_journal = nullptr;

/** Compute the time since epoch in milliseconds */
u64 get_time_since_epoch() noexcept;

/**
 * @brief Add message into the @c log_history buffer.
 * @param lvl level of log.
 * @param msg the content of the log.
 */
inline void log(log_level lvl, std::string_view msg) noexcept
{
    if (current_journal) [[likely]]
        current_journal->push(log_record{
          get_time_since_epoch(), std::this_thread::get_id(), msg, lvl });
}

/**
 * @brief Add message into the @c log_history buffer using callback.
 * @param lvl level of log.
 * @param fn A function with title and message as argument
 *
 * @code
 * log(log_level::debug, [pos](auto& m) {
 *     format(m, "position is {},{}\n", pos.x, pos.y);
 * });
 * @endcode
 */
template<typename Fn, typename... Args>
inline void log(log_level level, Fn&& fn, Args&&... args) noexcept
{
    if (current_journal) [[likely]] {
        current_journal->push([&](log_record& l) noexcept {
            l.ts    = get_time_since_epoch();
            l.level = level;
            l.tid   = std::this_thread::get_id();

            std::invoke(std::forward<Fn>(fn), l.msg,
                        std::forward<Args>(args)...);
        });
    }
}

namespace debug {

/**
 * @brief Only in irt::debug mode, add message into the @c log_history buffer.
 * @param lvl level of log.
 * @param msg = the content of the log.
 */
irt_force_inline_attribute void log(
  [[maybe_unused]] log_level        lvl,
  [[maybe_unused]] std::string_view msg = std::string_view{}) noexcept
{
    if constexpr (::irt::debug::enable_ensure == true) {
        if (current_journal) [[likely]]
            current_journal->push(log_record{
              get_time_since_epoch(), std::this_thread::get_id(), msg, lvl });
    }
}

/**
 * @brief Only in irt::debug mode, add message into the @c log_history buffer
 * using callback.
 * @param lvl level of log.
 * @param fn A function with title and message as argument
 *
 * @code
 * log(log_level::debug, [pos](auto& m) {
 *     format(m, "position is {},{}\n", pos.x, pos.y);
 * });
 * @endcode
 */
template<typename Fn, typename... Args>
irt_force_inline_attribute void log(log_level level,
                                    Fn&&      fn,
                                    Args&&... args) noexcept
{
    if constexpr (::irt::debug::enable_ensure == true) {
        if (current_journal) [[likely]] {
            current_journal->push([&](log_record& l) noexcept {
                l.ts    = get_time_since_epoch();
                l.level = level;
                l.tid   = std::this_thread::get_id();

                std::invoke(std::forward<Fn>(fn), l.msg,
                            std::forward<Args>(args)...);
            });
        }
    }
}

} // debug mod

//! @brief An helper function to initialize floating point number and
//! disable warnings the IRRITATOR_REAL_TYPE_F64 is defined.
//!
//! @param v The floating point number to convert to float, double or long
//! double.
//! @return A real.
inline constexpr real to_real(long double v) noexcept
{
    return static_cast<real>(v);
}

namespace literals {

//! @brief An helper literal function to initialize floating point number
//! and disable warnings the IRRITATOR_REAL_TYPE_F64 is defined.
//!
//! @param v The floating point number to convert to float, double or long
//! double.
//! @return A real.
inline constexpr real operator""_r(long double v) noexcept
{
    return static_cast<real>(v);
}

} // namespace literals

/*****************************************************************************
 *
 * Some constants used in core and models
 *
 ****************************************************************************/

constexpr static inline real one   = to_real(1.L);
constexpr static inline real two   = to_real(2.L);
constexpr static inline real three = to_real(3.L);
constexpr static inline real four  = to_real(4.L);
constexpr static inline real zero  = to_real(0.L);

constexpr static inline real default_observation_time_step = 0.1;

template<std::signed_integral Integer>
constexpr typename std::make_unsigned_t<Integer> to_unsigned(
  Integer value) noexcept
{
    using dest_type = typename std::make_unsigned_t<Integer>;

    debug::ensure(value >= 0);
    return static_cast<dest_type>(value);
}

template<std::unsigned_integral Integer>
constexpr typename std::make_signed_t<Integer> to_signed(Integer value) noexcept
{
    using dest_type = typename std::make_signed_t<Integer>;

    debug::ensure(std::cmp_less(value, std::numeric_limits<dest_type>::max()));
    return static_cast<dest_type>(value);
}

template<class C>
constexpr int length(const C& c) noexcept
{
    return static_cast<int>(c.size());
}

template<class T, size_t N>
constexpr int length(const T (&array)[N]) noexcept
{
    (void)array;

    return static_cast<int>(N);
}

template<class T>
constexpr int length(const vector<T>& vec) noexcept
{
    return static_cast<int>(vec.size());
}

template<class T, std::size_t Size>
constexpr int length(const small_vector<T, Size>& vec) noexcept
{
    return static_cast<int>(vec.size());
}

//! @brief A simple enumeration to integral helper function.
//! @tparam Enum An enumeration
//! @tparam Integer The underlying_type deduce from @c Enum
//! @param e The element in enumeration to convert.
//! @return An integral.
template<class Enum, class Integer = typename std::underlying_type<Enum>::type>
constexpr Integer ordinal(Enum e) noexcept
{
    static_assert(std::is_enum<Enum>::value,
                  "Identifier must be a enumeration");
    return static_cast<Integer>(e);
}

//! @brief A simpole integral to enumeration helper function.
//! @tparam Enum An enumeration
//! @tparam Integer The underlying_type deduce from @c Enum
//! @param i The integral to convert.
//! @return A element un enumeration.
template<class Enum, class Integer = typename std::underlying_type<Enum>::type>
constexpr Enum enum_cast(Integer i) noexcept
{
    static_assert(std::is_enum<Enum>::value,
                  "Identifier must be a enumeration");
    return static_cast<Enum>(i);
}

template<typename Target, typename Source>
constexpr inline bool is_numeric_castable(Source arg) noexcept
{
    static_assert(std::is_integral<Source>::value, "Integer required.");
    static_assert(std::is_integral<Target>::value, "Integer required.");

    using arg_traits    = std::numeric_limits<Source>;
    using result_traits = std::numeric_limits<Target>;

    if constexpr (result_traits::digits == arg_traits::digits &&
                  result_traits::is_signed == arg_traits::is_signed)
        return true;

    if constexpr (result_traits::digits > arg_traits::digits)
        return result_traits::is_signed || arg >= 0;

    if (arg_traits::is_signed &&
        arg < static_cast<Source>(result_traits::min()))
        return false;

    return arg <= static_cast<Source>(result_traits::max());
}

template<typename Target, typename Source>
constexpr inline Target numeric_cast(Source arg) noexcept
{
    bool is_castable = is_numeric_castable<Target, Source>(arg);
    debug::ensure(is_castable);

    return static_cast<Target>(arg);
}

//! @brief returns an iterator to the result or end if not found
//!
//! Binary search function which returns an iterator to the result or end if
//! not found using the lower_bound standard function.
template<typename Iterator, typename T>
constexpr Iterator binary_find(Iterator begin, Iterator end, const T& value)
{
    begin = std::lower_bound(begin, end, value);
    return (!(begin == end) and !(value < *begin)) ? begin : end;
}

//! @brief returns an iterator to the result or end if not found
//!
//! Binary search function which returns an iterator to the result or end if
//! not found using the lower_bound standard function. Compare functor must
//! use interoperable *begin type as first argument and T as second
//! argument.
//! @code
//! struct my_int { int x };
//! vector<my_int> buffer;
//! binary_find(std::begin(buffer), std::end(buffer),
//!     5,
//!     [](auto left, auto right) noexcept -> bool
//!     {
//!         if constexpr(std::is_same_v<decltype(left), int)
//!             return left < right->x;
//!         else
//!             return left->x < right;
//!     });
//! @endcode
template<typename Iterator, typename T, typename Compare>
constexpr Iterator binary_find(Iterator begin,
                               Iterator end,
                               const T& value,
                               Compare  comp)
{
    begin = std::lower_bound(begin, end, value, comp);
    return (!(begin == end) and !comp(value, *begin)) ? begin : end;
}

/*****************************************************************************
 *
 * Return status of many function
 *
 ****************************************************************************/

template<typename T, typename... Args>
constexpr bool any_equal(const T& s, Args&&... args) noexcept
{
    return ((s == std::forward<Args>(args)) || ... || false);
}

/** Checks if the given two numbers are relatively equal according to a relative
 * epsilon. */
template<std::floating_point Real>
constexpr bool almost_equal(Real a, Real b, Real relative_epsilon) noexcept
{
    const auto diff    = std::abs(a - b);
    const auto abs_a   = std::abs(a);
    const auto abs_b   = std::abs(b);
    const auto largest = abs_b > abs_a ? abs_b : abs_a;

    return diff <= largest * relative_epsilon;
}

/*****************************************************************************
 * Bounded, allocation-free file path, stored as UTF-8. Built on top of
 * small_string<N> so operator/= can never throw bad_alloc.
 * Only the final conversion to std::filesystem::path (to_std_path) still can,
 * at a single, easily identifiable call site rather than scattered across
 * every place that manipulates a path.
 ****************************************************************************/

struct std_file_deleter {
    void operator()(FILE* file) const
    {
        if (file)
            std::fclose(file);
    }
};

using std_file = std::unique_ptr<std::FILE, std_file_deleter>;

constexpr inline bool all_char_valid(const std::string_view v) noexcept
{
    for (auto c : v)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
            return false;

    return true;
}

/**
 * @brief Test is the @c name is a valid file or directory name.
 *
 * This function is the intersection of linux, macos and windows constraints:
 * - linux: no '/' or '\0'
 * - macos: no ':' and @c name must be a valid utf-8 string
 * - windows:
 *   - no '/', '\', '|', '?', '*' and char from 0x01 to 0x1F.
 *   - not '.' or ' ' for the final character.
 *   - no reserved peripheric name (con.txt, COM1, ...)
 * - @c name length must be lower than 255 characters (ext4, APFS, NTFS, HFS).
 */
bool is_portable_filename(std::string_view name) noexcept;

enum class file_type : u16 {
    undefined_file = 0,
    component_file,    // .irt
    dot_file,          // .dot
    txt_file,          // .desc
    data_file,         // .csv
    project_file,      // .pirt
    irb_file,          // .irb
    irt_manifest_file, // .manifest.jsonl
    binary_file,       // .bin, the bytes of a binary file source
    real_file,         // .f64, the reals of a binary file source
};

constexpr static inline std::string_view file_type_names[] = {
    "",     ".irt", ".dot", ".desc", ".csv", ".pirt", ".irb", ".manifest.jsonl",
    ".bin", ".f64"
};

/// Capacity: 1024 is generous on Linux/macOS/Android (typical PATH_MAX).
/// Windows is historically capped at MAX_PATH=260 by the OS itself unless
/// long paths are explicitly enabled -- independent of this value; adjust
/// it to the actual depth of your component tree.
class path : public small_string<1024>
{
public:
    using small_string<1024>::small_string;

    /// Appends a name. An invalid name or a capacity
    /// overflow is reported via debug::ensure rather than silently
    /// building a corrupted path. Use @c can_append() or @c can_assign()
    /// function before.
    path& operator/=(std::string_view name) noexcept;

    /// @return file_type whose suffix matches the end of this path, or
    /// file_type::undefined_file if none does.
    file_type has_extension() const noexcept;

    /// Strips whatever extension is currently present (if any, as detected
    /// by has_extension()) and appends the one for `type`. `type` must not
    /// be undefined_file -- there is no string to append for it.
    void replace_extension(const file_type type) noexcept;

    /// Get the parent directory of the path.
    path parent_directory() const noexcept;

    /// Goes through char8_t/u8string (guaranteed UTF-8 in C++20, on every
    /// platform) rather than the std::string_view constructor, which on
    /// Windows interprets the narrow string according to the system code
    /// page, not necessarily as UTF-8.
    std::filesystem::path to_std_path() const noexcept;
    std_file              open_std_file(const char* mode) const noexcept;
};

/*****************************************************************************
 *
 * Definition of Time
 *
 ****************************************************************************/

/// The dates and the durations of the simulation. A time meets the values of
/// the models only through @c time_domain::to_real() and
/// @c time_domain::from_real().
#if defined(IRRITATOR_FIXED_TIME)
/// The number of ticks in a unit of time when @c time is fixed-point: the
/// resolution is 1 / time_ticks_per_unit and the range is
/// +/- 2^60 / time_ticks_per_unit units of time.
inline constexpr i64 time_ticks_per_unit = 1'000'000'000;

/// Built with the CMake option @c WITH_TIME=fixed: a time is a number of ticks.
/// The sums of dates are exact, so the events that must be simultaneous stay
/// simultaneous. The operations and the conversions saturate to the
/// infinities, NaN included. inf + (-inf) is an error, checked in debug.
class time
{
public:
    /// The largest finite time.
    static constexpr i64 max_ticks = (i64{ 1 } << 60) - 1;

    /// Twice the finite range: the sum of two times, infinities included,
    /// never overflows an i64, so the operations saturate only their result.
    static constexpr i64 infinite_ticks = i64{ 1 } << 61;

    constexpr time() noexcept = default;

    /// The nearest tick.
    explicit constexpr time(const real value) noexcept
      : m_ticks(from_ticks(nearest_ticks(value)).m_ticks)
    {}

    explicit constexpr operator real() const noexcept
    {
        if (m_ticks == infinite_ticks)
            return std::numeric_limits<real>::infinity();
        if (m_ticks == -infinite_ticks)
            return -std::numeric_limits<real>::infinity();

        return static_cast<real>(m_ticks) /
               static_cast<real>(time_ticks_per_unit);
    }

    static constexpr time from_ticks(const i64 ticks) noexcept
    {
        time t;
        t.m_ticks = ticks > max_ticks    ? infinite_ticks
                    : ticks < -max_ticks ? -infinite_ticks
                                         : ticks;
        return t;
    }

    /// The first tick greater than or equal to @c value.
    static constexpr time upward(const real value) noexcept
    {
        return from_ticks(upward_ticks(value));
    }

    constexpr i64 ticks() const noexcept { return m_ticks; }

    constexpr time operator-() const noexcept { return from_ticks(-m_ticks); }

    constexpr time& operator+=(const time other) noexcept
    {
        *this = *this + other;
        return *this;
    }

    constexpr time& operator-=(const time other) noexcept
    {
        *this = *this - other;
        return *this;
    }

    friend constexpr time operator+(const time a, const time b) noexcept
    {
        debug::ensure(not(is_infinite(a.m_ticks) and is_infinite(b.m_ticks) and
                          a.m_ticks != b.m_ticks));

        return from_ticks(a.m_ticks + b.m_ticks);
    }

    friend constexpr time operator-(const time a, const time b) noexcept
    {
        return a + (-b);
    }

    friend constexpr time operator*(const time a, const real b) noexcept
    {
        return time(static_cast<real>(a) * b);
    }

    friend constexpr time operator*(const real a, const time b) noexcept
    {
        return time(a * static_cast<real>(b));
    }

    friend constexpr time operator/(const time a, const real b) noexcept
    {
        return time(static_cast<real>(a) / b);
    }

    friend constexpr real operator/(const time a, const time b) noexcept
    {
        if (is_infinite(a.m_ticks) or is_infinite(b.m_ticks))
            return static_cast<real>(a) / static_cast<real>(b);

        return static_cast<real>(a.m_ticks) / static_cast<real>(b.m_ticks);
    }

    /// Formats a time with fmt as its value.
    friend constexpr real format_as(const time t) noexcept
    {
        return static_cast<real>(t);
    }

    friend constexpr bool operator==(time, time) noexcept  = default;
    friend constexpr auto operator<=>(time, time) noexcept = default;

private:
    static constexpr bool is_infinite(const i64 ticks) noexcept
    {
        return ticks == infinite_ticks or ticks == -infinite_ticks;
    }

    static constexpr real scaled(const real value) noexcept
    {
        return value * static_cast<real>(time_ticks_per_unit);
    }

    /// NaN and the limits are tested before the scaling: an ordered comparison
    /// with NaN, or an operation which gives NaN or overflows, is not a
    /// constant expression. NaN saturates to +infinity. Inside the limits, the
    /// scaled value fits in an i64 and from_ticks() saturates the rounding.
    static constexpr bool saturates(const real value, i64& ticks) noexcept
    {
        constexpr auto limit = static_cast<real>(infinite_ticks) /
                               static_cast<real>(time_ticks_per_unit);

        if (value != value or not(value < limit)) {
            ticks = infinite_ticks;
            return true;
        }

        if (not(value > -limit)) {
            ticks = -infinite_ticks;
            return true;
        }

        return false;
    }

    static constexpr i64 nearest_ticks(const real value) noexcept
    {
        if (i64 ticks = 0; saturates(value, ticks))
            return ticks;

        const auto s = scaled(value);
        return static_cast<i64>(s < 0 ? s - 0.5 : s + 0.5);
    }

    static constexpr i64 upward_ticks(const real value) noexcept
    {
        if (i64 ticks = 0; saturates(value, ticks))
            return ticks;

        const auto s     = scaled(value);
        const auto ticks = static_cast<i64>(s);
        return static_cast<real>(ticks) < s ? ticks + 1 : ticks;
    }

    i64 m_ticks = 0;
};
#elif defined(IRRITATOR_STRICT_TIME)
/// Built with the CMake option @c WITH_TIME=strict: a time without implicit
/// conversion, so the compiler finds where a time and a value are mixed.
class time
{
public:
    constexpr time() noexcept = default;
    explicit constexpr time(const real value) noexcept
      : m_value(value)
    {}

    explicit constexpr operator real() const noexcept { return m_value; }

    constexpr time operator-() const noexcept { return time(-m_value); }

    constexpr time& operator+=(const time other) noexcept
    {
        m_value += other.m_value;
        return *this;
    }

    constexpr time& operator-=(const time other) noexcept
    {
        m_value -= other.m_value;
        return *this;
    }

    friend constexpr time operator+(const time a, const time b) noexcept
    {
        return time(a.m_value + b.m_value);
    }

    friend constexpr time operator-(const time a, const time b) noexcept
    {
        return time(a.m_value - b.m_value);
    }

    friend constexpr time operator*(const time a, const real b) noexcept
    {
        return time(a.m_value * b);
    }

    friend constexpr time operator*(const real a, const time b) noexcept
    {
        return time(a * b.m_value);
    }

    friend constexpr time operator/(const time a, const real b) noexcept
    {
        return time(a.m_value / b);
    }

    friend constexpr real operator/(const time a, const time b) noexcept
    {
        return a.m_value / b.m_value;
    }

    /// Formats a time with fmt as its value.
    friend constexpr real format_as(const time t) noexcept { return t.m_value; }

    friend constexpr bool operator==(time, time) noexcept  = default;
    friend constexpr auto operator<=>(time, time) noexcept = default;

private:
    real m_value = 0;
};
#else
using time = real;
#endif

struct time_domain {
    using time_type = time;

#if defined(IRRITATOR_FIXED_TIME)
    static constexpr time infinity = time::from_ticks(time::infinite_ticks);
    static constexpr time negative_infinity = -infinity;
    static constexpr time zero{};

    static constexpr bool is_infinity(const time t) noexcept
    {
        return t == infinity or t == negative_infinity;
    }

    static constexpr bool is_nan(const time) noexcept { return false; }

    static constexpr bool is_zero(const time t) noexcept { return t == zero; }

    /// The smallest date after the finite date @c t.
    static constexpr time next_after(const time t) noexcept
    {
        return t + time::from_ticks(1);
    }

    /// True for a duration not finite or negative.
    static constexpr bool is_abnormal_duration(const time t) noexcept
    {
        return not is_finite(t) or t < zero;
    }

    static constexpr bool is_finite(const time t) noexcept
    {
        return not is_infinity(t);
    }

    static constexpr real to_real(const time t) noexcept
    {
        return static_cast<real>(t);
    }

    /// The nearest date: a value out of the range or NaN saturates to an
    /// infinity.
    static constexpr time from_real(const real r) noexcept { return time(r); }

    /// The duration @c r computed by a model, a root of a polynomial for
    /// instance, rounded toward +infinity: the event can not occur before the
    /// date it was computed for.
    static constexpr time from_real_upward(const real r) noexcept
    {
        return time::upward(r);
    }
#else
    static constexpr time infinity{ std::numeric_limits<real>::infinity() };
    static constexpr time negative_infinity = -infinity;
    static constexpr time zero{};

    // std::isinf, std::isnan and std::isfinite are not constexpr before C++23.
    static constexpr bool is_infinity(const time t) noexcept
    {
        return t == infinity or t == negative_infinity;
    }

    static constexpr bool is_nan(const time t) noexcept { return t != t; }

    /// True for +0 and -0.
    static constexpr bool is_zero(const time t) noexcept { return t == zero; }

    /// The smallest date after the finite date @c t.
    static time next_after(const time t) noexcept
    {
        return from_real(
          std::nextafter(to_real(t), std::numeric_limits<real>::infinity()));
    }

    /// True for a duration not finite or negative, -0 included.
    static bool is_abnormal_duration(const time t) noexcept
    {
        return not is_finite(t) or std::signbit(to_real(t));
    }

    static constexpr bool is_finite(const time t) noexcept
    {
        return not is_nan(t) and not is_infinity(t);
    }

    static constexpr real to_real(const time t) noexcept
    {
        return static_cast<real>(t);
    }

    static constexpr time from_real(const real r) noexcept
    {
        return static_cast<time>(r);
    }

    /// The duration @c r computed by a model, a root of a polynomial for
    /// instance, rounded toward +infinity: the event can not occur before the
    /// date it was computed for. The identity when time is a real.
    static constexpr time from_real_upward(const real r) noexcept
    {
        return static_cast<time>(r);
    }
#endif
};

/** True for +0 and -0, as std::fpclassify(x) == FP_ZERO but in one
 * comparison: it is called for each message of the logical models. */
constexpr bool is_zero(const std::floating_point auto x) noexcept
{
    return x == decltype(x){ 0 };
}

/*****************************************************************************
 *
 * Containers
 *
 ****************************************************************************/

/// @brief A message is a simple array of 3 real numbers.
/// A three real value to store in the worst case a piiecewise parabolic input
/// trajectory of the quantized integrator.
using message = std::array<real, 3>;

/// A message waiting in a queue until its date.
struct dated_message {
    time    date;
    message msg;
};

struct parameter;
struct model;
class simulation;
class model_store;
class hierarchical_state_machine;
struct source_data;
class source;

enum class registred_path_id : u32;
enum class dir_path_id : u32;
enum class file_path_id : u32;

enum class hsm_id : u32;
enum class graph_id : u32;
enum class model_id : u64;

/// The dense index of a model: the low 28 bits of its identifier. The 4 bits
/// above are the generation of its slot, see @c model_store.
constexpr u32 get_index(const model_id id) noexcept
{
    return static_cast<u32>(static_cast<u64>(id) & 0x0fffffffu);
}

constexpr u32 g_get_index(const model_id id) noexcept { return get_index(id); }
enum class dynamics_id : u64;
enum class observer_id : u64;
enum class block_node_id : u64;
enum class message_id : u64;
enum class dated_message_id : u64;
enum class constant_source_id : u32;
enum class binary_file_source_id : u32;
enum class text_file_source_id : u32;
enum class random_source_id : u32;

enum class factor_id : u32;
enum class selection_id : u32;
enum class embedded_simulation_id : u32;
enum class memory_id : u32;
enum class lookup_table_id : u32;

/*****************************************************************************
 *
 * @c source and @c source_id are data from files or random generators.
 *
 ****************************************************************************/

static constexpr int external_source_chunk_size = 512;
static constexpr int default_max_client_number  = 32;

using name_str = small_string<32>;

using chunk_type = std::array<double, external_source_chunk_size>;

enum class source_type : u8 {
    constant,    /**< Just an easy source to use mode. */
    binary_file, /**< Best solution to reproductible simulation. Each
                    client take a part of the stream (substream). */
    text_file,   /**< How to retreive old position in debug mode? */
    random,      /**< How to retrieve old position in debug mode? */
};

enum class source_operation_type : u8 {
    initialize, /**< Initialize the buffer at simulation init step. */
    update,     /**< Update the buffer when all values are read. */
    restore,    /**< Restore the buffer when debug mode activated. */
    finalize    /**< Clear the buffer at simulation finalize step. */
};

/** The identifier of the external source. */
union source_any_id {
    constexpr source_any_id() noexcept
      : constant_id(undefined<constant_source_id>())
    {}

    constexpr source_any_id(const constant_source_id id) noexcept
      : constant_id(id)
    {}

    constexpr source_any_id(const binary_file_source_id id) noexcept
      : binary_file_id(id)
    {}

    constexpr source_any_id(const text_file_source_id id) noexcept
      : text_file_id(id)
    {}

    constexpr source_any_id(const random_source_id id) noexcept
      : random_id(id)
    {}

    constexpr source_any_id& operator=(const constant_source_id id) noexcept
    {
        constant_id = id;
        return *this;
    }

    constexpr source_any_id& operator=(const binary_file_source_id id) noexcept
    {
        binary_file_id = id;
        return *this;
    }

    constexpr source_any_id& operator=(const text_file_source_id id) noexcept
    {
        text_file_id = id;
        return *this;
    }

    constexpr source_any_id& operator=(const random_source_id id) noexcept
    {
        random_id = id;
        return *this;
    }

    constant_source_id    constant_id;
    binary_file_source_id binary_file_id;
    text_file_source_id   text_file_id;
    random_source_id      random_id;
};

enum class distribution_type : u8 {
    bernouilli,
    binomial,
    cauchy,
    chi_squared,
    exponential,
    exterme_value,
    fisher_f,
    gamma,
    geometric,
    lognormal,
    negative_binomial,
    normal,
    poisson,
    student_t,
    uniform_int,
    uniform_real,
    weibull,
};

struct external_source_definition {
    enum class id : u32;

    struct constant_source {
        vector<real> data;
    };

    struct binary_source {
        file_path_id file = undefined<file_path_id>();
    };

    struct text_source {
        file_path_id file = undefined<file_path_id>();
    };

    struct random_source {
        std::array<real, 2> reals;
        std::array<i32, 2>  ints;
        distribution_type   type;
    };

    struct source_element {
        source_type type = source_type::constant;

        source_element() noexcept = default;

        constant_source cst;
        binary_source   bin;
        text_source     txt;
        random_source   rnd;
    };

    id_data_array<void,
                  id,
                  allocator<new_delete_memory_resource>,
                  source_element,
                  name_str>
      data;

    void emplace(const external_source_definition::id i,
                 const source_type                    type,
                 const std::string_view name = std::string_view()) noexcept
    {
        debug::ensure(data.exists(i));

        auto& dst = data.get<source_element>(i);

        dst.type = type;
        dst.cst  = constant_source{};
        dst.bin  = binary_source{};
        dst.txt  = text_source{};
        dst.rnd  = random_source{};

        data.get<name_str>(i) = name;
    }

    constant_source& alloc_constant_source(std::string_view name = "") noexcept;
    binary_source&   alloc_binary_source(std::string_view name = "") noexcept;
    text_source&     alloc_text_source(std::string_view name = "") noexcept;
    random_source&   alloc_random_source(std::string_view name = "") noexcept;
};

//! Use a buffer with a set of double real to produce external data. This
//! external source can be shared between @c undefined number of  @c source.
class constant_source
{
public:
    static constexpr u32 default_length = 8u; // default length of the buffer.

    name_str   name;
    chunk_type buffer{};
    u32        length = default_length;

    constant_source() noexcept = default;
    explicit constant_source(std::span<const real> src) noexcept;

    constant_source(const constant_source& src) noexcept;
    constant_source(constant_source&& src) noexcept = delete;
    constant_source& operator=(const constant_source& src) noexcept;
    constant_source& operator=(constant_source&& src) noexcept = delete;

    status init() noexcept;
    status init(source& src, source_data& data) noexcept;
    status update(source& src, source_data& data) noexcept;
    status restore(source& src, source_data& data) noexcept;
    status finalize(source& src, source_data& data) noexcept;
};

//! Use a file with a set of double real in binary mode (little endian) to
//! produce external data. This external source can be shared between @c
//! max_clients sources. The file is cut in chunks of @c
//! external_source_chunk_size reals: the client @c i reads the chunks @c i, @c
//! i + max_clients, @c i + 2 * max_clients etc.
//!
//! A @c .bin file holds one byte per value instead, as the output of an
//! assembler: its size is free and its last chunk can be incomplete.
//!
//! source::chunk_id[0] is used to store the client identifier.
//! source::chunk_id[1] is used to store the position (in real) of the chunk
//! currently in the buffer of the client.
class binary_file_source
{
public:
    name_str           name;
    vector<chunk_type> buffers; // buffer, size is defined by max_clients
    vector<u64>        offsets; // offset, size is defined by max_clients

    //! Number of clients. If zero, @c init() computes the number of clients
    //! from the size of the file (one client by chunk with a maximum of @c
    //! default_max_client_number).
    u32  max_clients = 1;
    u64  max_reals   = 0;     // number of real in the file.
    bool bytes       = false; // a .bin file: one byte per real.

    path          file_path;
    std::ifstream ifs;
    u32           next_client = 0;
    u64           next_offset = 0;

    binary_file_source() noexcept = default;
    explicit binary_file_source(const path& p) noexcept;

    binary_file_source(const binary_file_source& other) noexcept;
    binary_file_source(binary_file_source&& other) noexcept = delete;
    binary_file_source& operator=(const binary_file_source& other) noexcept;
    binary_file_source& operator=(binary_file_source&& other) noexcept = delete;

    void swap(binary_file_source& other) noexcept;

    status init() noexcept;
    status init(source& src, source_data& data) noexcept;
    status update(source& src, source_data& data) noexcept;
    status restore(source& src, source_data& data) noexcept;
    status finalize(source& src, source_data& data) noexcept;

    bool seekg(const long to_seek) noexcept;
    bool read(source& src, const int length) noexcept;
    int  tellg() noexcept;
};

//! Use a file with a set of double real in ascii text file to produce
//! external data. This external source can not be shared between @c source.
//!
//! source::chunk_id[0] is used to store the position in the file of the chunk
//! currently in the buffer to simplify restore operation. The last chunk of
//! the file can be incomplete.
class text_file_source
{
public:
    //! The @c offset value when no chunk is read.
    static constexpr u64 no_chunk = ~static_cast<u64>(0);

    name_str   name;
    chunk_type buffer{};
    u64        offset = no_chunk; // position in the file of the current chunk.
    u32        length = 0u;       // number of real in the current chunk.
    bool       in_use = false;    // a source already uses this text file.

    path          file_path;
    std::ifstream ifs;

    text_file_source() noexcept = default;
    explicit text_file_source(const path& p) noexcept;

    text_file_source(const text_file_source& other) noexcept;
    text_file_source(text_file_source&& other) noexcept = delete;
    text_file_source& operator=(const text_file_source& other) noexcept;
    text_file_source& operator=(text_file_source&& other) noexcept = delete;

    void swap(text_file_source& other) noexcept;

    status init() noexcept;
    status init(source& src, source_data& data) noexcept;
    status update(source& src, source_data& data) noexcept;
    status restore(source& src, source_data& data) noexcept;
    status finalize(source& src, source_data& data) noexcept;

    //! Read at most @c external_source_chunk_size reals at the current
    //! position of the stream.
    //! @return The number of reals read.
    u32 read_chunk() noexcept;
};

//! Use a prng to produce set of double real. This external source can be
//! shared between multiple sources. Each client read a @c
//! external_source_chunk_size real of the set.
//!
//! The source::chunk_id[0-5] array is used to store the prng state.
class random_source
{
public:
    name_str name;

    std::array<real, 2> reals; // reals parameters for distribution
    std::array<i32, 2>  ints;  // and integers part.

    distribution_type distribution = distribution_type::uniform_real;

    random_source() noexcept = default;
    explicit random_source(const distribution_type  type,
                           std::span<const real, 2> reals_,
                           std::span<const i32, 2>  ints_) noexcept;

    random_source(const random_source& other) noexcept;
    random_source(random_source&& other) noexcept = delete;
    random_source& operator=(const random_source& other) noexcept;
    random_source& operator=(random_source&& other) noexcept = delete;

    void swap(random_source& other) noexcept;

    status init() noexcept;
    void   finalize() noexcept;
    //! Initialize the PRNG state of @a data from the seed of the
    //! simulation, the identifier of the model and the @a stream number (to
    //! get independent sequences for the sources of the same model) and
    //! fill the buffer.
    status init(const u64      sim_seed,
                const model_id mdl_id,
                const u64      stream,
                source&        src,
                source_data&   data) noexcept;
    status update(source& src, source_data& data) noexcept;
    status restore(source& src, source_data& data) noexcept;
    status finalize(source& src, source_data& data) noexcept;

    /// Fill @c buffer according to @a philox_64 parameters @c data and
    /// distribution type and parameters @c src.
    void fill(std::span<real>    buffer,
              const source&      src,
              const source_data& data) noexcept;
};

/// @brief Stores random source generator state, text and binary files
/// positions.
struct source_data {
    /// Stores external data for text, binary and random external sources to
    /// enable restore operation in past (for instance position in the text or
    /// binary files and seed parameters for random source).
    std::array<u64, 6> chunk_id{};

    /// Stores random source to enable restore operationin past (for instance
    /// parameters of the random distribution).
    std::array<real, 2> chunk_real{};
};

/// Reference external source from a model.
///
/// A @c source references a external data (files, PRNG, etc.). Model uses the
/// source to get data external to the simulation. */
class source
{
public:
    /// A view on external-source buffers provided by binary or text files,
    /// random or constant vectors. */
    std::span<double> buffer;

    source_any_id id = undefined<constant_source_id>();

    /// Index of the next double to read the @a buffer or in the @c chunk_real
    u16 index = 0u;

    source_type type = source_type::constant;

    source() noexcept = default;

    explicit source(const constant_source_id id_) noexcept;
    explicit source(const binary_file_source_id id_) noexcept;
    explicit source(const text_file_source_id id_) noexcept;
    explicit source(const random_source_id id_) noexcept;

    source(const source_type type_, const source_any_id id_) noexcept;
    explicit source(const source& src) noexcept;
    explicit source(source&& src) noexcept;

    source& operator=(const source& src) noexcept;
    source& operator=(source&& src) noexcept;

    /// Reset the buffer and assign a new type/id.
    void reset(const source_type type, const source_any_id id) noexcept;

    /// Reset the buffer and assign a new type/id from the @a parameter.
    void reset(const i64 param) noexcept;

    /// Reset the position in the @a buffer.
    void reset() noexcept;

    /// Clear the source, buffer is released, id, type and index are zero
    /// initialized.
    void clear() noexcept;

    /// Check if the source is empty and required a filling.
    /// @return true if all data in the buffer are read, false otherwise.
    bool is_empty() const noexcept;

    /// @return true if the identifier of the source of @c type is defined.
    bool is_defined() const noexcept;

    /// Get the next double in the buffer. Use the @c is_empty() function first
    /// before calling @c next() otherwise, the index returns to the initial
    /// index.
    /// @return The current chunk value or zero if buffer is empty. */
    double next() noexcept;
};

struct external_source_reserve_definition {
    clamped_value<int, 0, INT_MAX> constant_nb{};
    clamped_value<int, 0, INT_MAX> text_file_nb{};
    clamped_value<int, 0, INT_MAX> binary_file_nb{};
    clamped_value<int, 0, INT_MAX> random_nb{};
    clamped_value<int, 8, INT_MAX> binary_file_max_client{};
    clamped_value<int, 8, INT_MAX> random_max_client{};
};

struct simulation_reserve_definition {
    clamped_value<int, 512, INT_MAX>  models{};
    clamped_value<int, 1024, INT_MAX> connections{};
    clamped_value<int, 16, INT_MAX>   hsms{};
    clamped_value<int, 4, INT_MAX>    memories{};
    clamped_value<int, 256, INT_MAX>  dated_messages{};
};

class external_source
{
public:
    data_array<constant_source, constant_source_id>       constant_sources;
    data_array<binary_file_source, binary_file_source_id> binary_file_sources;
    data_array<text_file_source, text_file_source_id>     text_file_sources;
    data_array<random_source, random_source_id>           random_sources;

    u64 seed = { 0xdeadbeef12345678U };

    int binary_file_max_client = 8;
    int random_max_client      = 8;

    /** Build empty data-array. Use the @c realloc function after this
     * constructor to allocate memory. */
    external_source(const external_source_reserve_definition& res =
                      external_source_reserve_definition()) noexcept;

    //! Call `clear()` and release memory.
    void destroy() noexcept;

    //! Call the @c init function for all sources (@c constant_source, @c
    //! binary_file_source etc.).
    status prepare() noexcept;

    //! To be used in model declaration to initialize a source instance
    //! according to the type of the external source. The @a stream number
    //! must be different for each source of a model: it gives independent
    //! random sequences.
    template<typename Dynamics>
    inline status initialize_source(Dynamics&    dyn,
                                    source&      src,
                                    source_data& data,
                                    u64          stream = 0) noexcept;

    //! To be used in model declaration to get a new real from a source instance
    //! according to the type of the external source.
    inline status update_source(source& src, source_data& data) noexcept;

    //! To be used in model declaration to get a new real from a source instance
    //! according to the type of the external source.
    inline status restore_source(source& src, source_data& data) noexcept;

    //! To be used in model declaration to finalize and clear a source instance
    //! according to the type of the external source.
    inline status finalize_source(source& src, source_data& data) noexcept;

    //! Call the @c data_array<T, Id>::clear() function for all sources.
    void clear() noexcept;
};

/*****************************************************************************
 *
 * DEVS Model / Simulation entities
 *
 ****************************************************************************/

enum class dynamics_type : u8 {
    qss1_integrator,
    qss1_multiplier,
    qss1_cross,
    qss1_max_hold,
    qss1_min_hold,
    qss1_flipflop,
    qss1_power,
    qss1_square,
    qss1_sum_2,
    qss1_sum_3,
    qss1_sum_4,
    qss1_wsum_2,
    qss1_wsum_3,
    qss1_wsum_4,
    qss1_inverse,
    qss1_compare,
    qss1_gain,
    qss1_sin,
    qss1_cos,
    qss1_log,
    qss1_exp,
    qss1_sample_hold,
    qss1_quantizer,
    qss1_integrate_and_fire,
    qss1_threshold_crossing,
    qss1_pwm,
    qss1_abs,
    qss1_atan,
    qss1_atan2,
    qss1_dead_zone,
    qss1_division,
    qss1_hysteresis,
    qss1_maximum,
    qss1_minimum,
    qss1_priority_2,
    qss1_priority_3,
    qss1_priority_4,
    qss1_saturation,
    qss1_sigmoid,
    qss1_sign,
    qss1_sqrt,
    qss1_tan,
    qss1_tanh,
    qss1_wrap,
    qss1_bounded_integrator,
    qss1_table,

    qss2_integrator,
    qss2_multiplier,
    qss2_cross,
    qss2_max_hold,
    qss2_min_hold,
    qss2_flipflop,
    qss2_power,
    qss2_square,
    qss2_sum_2,
    qss2_sum_3,
    qss2_sum_4,
    qss2_wsum_2,
    qss2_wsum_3,
    qss2_wsum_4,
    qss2_inverse,
    qss2_compare,
    qss2_gain,
    qss2_sin,
    qss2_cos,
    qss2_log,
    qss2_exp,
    qss2_sample_hold,
    qss2_quantizer,
    qss2_integrate_and_fire,
    qss2_threshold_crossing,
    qss2_pwm,
    qss2_abs,
    qss2_atan,
    qss2_atan2,
    qss2_dead_zone,
    qss2_division,
    qss2_hysteresis,
    qss2_maximum,
    qss2_minimum,
    qss2_priority_2,
    qss2_priority_3,
    qss2_priority_4,
    qss2_saturation,
    qss2_sigmoid,
    qss2_sign,
    qss2_sqrt,
    qss2_tan,
    qss2_tanh,
    qss2_wrap,
    qss2_bounded_integrator,
    qss2_table,

    qss3_integrator,
    qss3_multiplier,
    qss3_cross,
    qss3_max_hold,
    qss3_min_hold,
    qss3_flipflop,
    qss3_power,
    qss3_square,
    qss3_sum_2,
    qss3_sum_3,
    qss3_sum_4,
    qss3_wsum_2,
    qss3_wsum_3,
    qss3_wsum_4,
    qss3_inverse,
    qss3_compare,
    qss3_gain,
    qss3_sin,
    qss3_cos,
    qss3_log,
    qss3_exp,
    qss3_sample_hold,
    qss3_quantizer,
    qss3_integrate_and_fire,
    qss3_threshold_crossing,
    qss3_pwm,
    qss3_abs,
    qss3_atan,
    qss3_atan2,
    qss3_dead_zone,
    qss3_division,
    qss3_hysteresis,
    qss3_maximum,
    qss3_minimum,
    qss3_priority_2,
    qss3_priority_3,
    qss3_priority_4,
    qss3_saturation,
    qss3_sigmoid,
    qss3_sign,
    qss3_sqrt,
    qss3_tan,
    qss3_tanh,
    qss3_wrap,
    qss3_bounded_integrator,
    qss3_table,

    counter,
    queue,
    dynamic_queue,
    priority_queue,
    generator,
    constant,
    time_func,
    accumulator_2,
    logical_and_2,
    logical_and_3,
    logical_or_2,
    logical_or_3,
    logical_invert,
    hsm_wrapper,
    simulation_wrapper,
    zero_order_hold,
    logical_xor_2,
    logical_d_flipflop,
    logical_clock,
    logical_memory,
    single_server_queue,
};

constexpr int dynamics_type_last() noexcept
{
    return static_cast<int>(dynamics_type::single_server_queue);
}

constexpr int dynamics_type_size() noexcept { return dynamics_type_last() + 1; }

/** The kind of data a port reads or sends. A dynamics declares the type of its
 * ports in @c x_types and @c y_types; the ports without declaration are @c qss.
 */
enum class port_type : u8 {
    qss,     //!< A value and its derivatives.
    scalar,  //!< A single value.
    boolean, //!< A single value, false if null.
    ping,    //!< Only the arrival of the message counts.
};

/** @return true if an output port of type @c out can feed an input port of
 * type @c in. */
constexpr bool is_convertible(const port_type out, const port_type in) noexcept
{
    // A qss value is not a logical value: only a single value (a constant, a
    // compare or a cross output) can feed a boolean port, and a boolean only
    // feeds a boolean port or a port where the arrival alone counts.
    constexpr bool table[4][4] = {
        //   qss   scalar boolean ping
        { true, true, false, true },   // qss
        { true, true, true, true },    // scalar
        { false, false, true, true },  // boolean
        { false, false, false, true }, // ping
    };

    return table[static_cast<u8>(out)][static_cast<u8>(in)];
}

template<std::size_t N>
constexpr auto repeat_port_type(const port_type type) noexcept
  -> std::array<port_type, N>
{
    std::array<port_type, N> ret;
    ret.fill(type);
    return ret;
}

template<std::size_t N, std::size_t M>
constexpr auto concat_port_types(const std::array<port_type, N>& lhs,
                                 const std::array<port_type, M>& rhs) noexcept
  -> std::array<port_type, N + M>
{
    std::array<port_type, N + M> ret;
    std::copy_n(lhs.begin(), N, ret.begin());
    std::copy_n(rhs.begin(), M, ret.begin() + N);
    return ret;
}

/*****************************************************************************
 *
 * data-array
 *
 ****************************************************************************/

/** What a queue does with a new message when its fifo is full. */
enum class fifo_overflow : u8 {
    grow,          /**< Doubles the capacity of the fifo. */
    error,         /**< Fails with @c simulation_errc::queue_full. */
    replace_first, /**< Removes the message which leaves first. */
    replace_last,  /**< Removes the message which leaves last. */
    forget         /**< Forgets the new message. */
};

inline constexpr std::string_view fifo_overflow_names[] = {
    "grow", "error", "replace-first", "replace-last", "forget"
};

/** The number of messages of a fifo: its initial size with @c
 * fifo_overflow::grow, its maximal size otherwise. */
inline constexpr i32 default_fifo_capacity = 32;

/**
   Stores dynamics model parameters for each @c irt::dynamics.

   Two vertors of real and integer are available to initialize each type of
   @c irt::dynamics.
 */
/** The output of a table when its input is before the first point or after the
 * last one. */
enum class table_outside : u8 {
    hold,  //!< Keeps the value of the first or of the last point.
    extend //!< Extends the first or the last segment.
};

struct parameter {
    parameter() noexcept = default;

    //! Import values from the model @c mdl according to the underlying @c
    //! irt::dynamics_type.
    explicit parameter(const model& mdl) noexcept;

    //! Initialize values from the default dynamics type.
    explicit parameter(const dynamics_type type) noexcept;

    //! Copy data from the vectors to the simulation model.
    void copy_to(model& mdl) const noexcept;

    //! Copy data from model to the vectors of this parameter.
    void copy_from(const model& mdl) noexcept;

    //! Initialize data from dynamics type default values.
    void init_from(const dynamics_type type) noexcept;

    //! Assign @c 0 to reals and integers arrays.
    parameter& clear() noexcept;

    parameter& set_constant(real value, real offset = zero) noexcept;
    parameter& set_cross(real threshold,
                         real up_value   = one,
                         real down_value = one) noexcept;
    parameter& set_compare(real equal, real not_equal) noexcept;
    parameter& set_gain(real k) noexcept;

    parameter& set_power(real expoonent) noexcept;
    parameter& set_integrator(real X, real dQ) noexcept;

    /** An infinite @a lower or @a upper removes this bound. */
    parameter& set_bounded_integrator(real X,
                                      real dQ,
                                      real lower,
                                      real upper) noexcept;
    parameter& set_time_func(real offset, real timestep, int type) noexcept;
    parameter& set_logical_clock(real period, real offset = zero) noexcept;

    /** The first @a size bytes of a @c logical_memory are read from the
     * source, each value must be an integer in [0, 255]. */
    parameter& set_logical_memory(const source_type   type,
                                  const source_any_id id,
                                  i32                 size) noexcept;
    parameter& set_logical_memory(const external_source_definition::id id,
                                  i32 size) noexcept;

    /** The first 2 * @a points values of the source are the points x0, y0, x1,
     * y1... of the table, with increasing x. */
    parameter& set_table(const source_type   type,
                         const source_any_id id,
                         i32                 points,
                         table_outside       outside) noexcept;
    parameter& set_table(const external_source_definition::id id,
                         i32                                  points,
                         table_outside                        outside) noexcept;
    parameter& set_wsum2(real coeff1, real coeff2) noexcept;
    parameter& set_wsum3(real coeff1, real coeff2, real coeff3) noexcept;
    parameter& set_wsum4(real coeff1,
                         real coeff2,
                         real coeff3,
                         real coeff4) noexcept;
    parameter& set_hsm_wrapper(const u32 id) noexcept;
    parameter& set_hsm_wrapper(i64  i1,
                               i64  i2,
                               real r1,
                               real r2,
                               time timer) noexcept;

    parameter& set_queue(real sigma) noexcept;

    /** The fifo of a queue, a dynamic, priority or single server queue. A @a
     * capacity lower than 1 is replaced by @c default_fifo_capacity. */
    parameter& set_queue_fifo(fifo_overflow overflow, i32 capacity) noexcept;

    parameter& set_generator_ta(real sigma) noexcept;

    /** With a source of time advance, multiplies its values by @a ta. */
    parameter& set_generator_ta_scale(real ta) noexcept;
    parameter& set_generator_ta(const source_type   type,
                                const source_any_id id) noexcept;
    parameter& set_generator_value(const source_type   type,
                                   const source_any_id id) noexcept;
    parameter& set_dynamic_queue_ta(const source_type   type,
                                    const source_any_id id) noexcept;
    parameter& set_priority_queue_ta(const source_type   type,
                                     const source_any_id id) noexcept;
    parameter& set_single_server_queue_ta(const source_type   type,
                                          const source_any_id id) noexcept;

    /** The service time of a single server queue is the value of its source
     * divided by @a rate. */
    parameter& set_single_server_queue_rate(real rate) noexcept;
    parameter& set_hsm_wrapper_value(const source_type   type,
                                     const source_any_id id) noexcept;
    parameter& set_generator_ta(
      const external_source_definition::id id) noexcept;
    parameter& set_generator_value(
      const external_source_definition::id id) noexcept;
    parameter& set_dynamic_queue_ta(
      const external_source_definition::id id) noexcept;
    parameter& set_priority_queue_ta(
      const external_source_definition::id id) noexcept;
    parameter& set_single_server_queue_ta(
      const external_source_definition::id id) noexcept;

    std::array<real, 4> reals{};
    std::array<i64, 4>  integers{};
};

struct observation {
    observation() noexcept = default;
    observation(const real x_, const real y_) noexcept
      : x{ x_ }
      , y{ y_ }
    {}

    real x{};
    real y{};
};

/// Used to convert @c raw_sample in @c resampled_sample
enum class interpolate_type : u8 {
    none,
    qss1,
    qss2,
    qss3,
};

/// Occupancy state of the raw buffer, returned by observe() so the
/// simulation side has a lightweight per-call signal available (e.g. for
/// logging/telemetry, or adaptively tuning the copy task's tick rate) --
/// it is no longer required to maintain a per-model bookkeeping list, since
/// the copy task now sweeps every model unconditionally each tick (see
/// resampler below). Values ordered by increasing severity -- std::max()
/// is sufficient to aggregate multiple statuses if ever needed.
enum class buffer_status : u8 {
    ok        = 0, //!< all is well
    near_full = 1, //!< occupancy threshold exceeded - come empty soon
    overflow  = 2, //!< at least one point already lost
};

struct raw_sample {
    constexpr raw_sample() noexcept = default;

    constexpr raw_sample(const time t_, const real value_) noexcept
      : t(t_)
      , value(value_)
    {}

    constexpr raw_sample(const time t_,
                         const real value_,
                         const real slope_) noexcept
      : t(t_)
      , value(value_)
      , slope(slope_)
    {}

    constexpr raw_sample(const time t_,
                         const real value_,
                         const real slope_,
                         const real curvature_) noexcept
      : t(t_)
      , value(value_)
      , slope(slope_)
      , curvature(curvature_)
    {}

    time t         = time_domain::zero;
    real value     = zero;
    real slope     = zero; // 1st derivative (QSS2+)
    real curvature = zero; // 2nd derivative (QSS3)
};

struct resampled_sample {
    resampled_sample() noexcept = default;

    resampled_sample(const time t_, const real value_) noexcept
      : t(t_)
      , value(value_)
    {}

    time t     = time_domain::zero;
    real value = zero;
};

class qss_interpolator
{
public:
    explicit qss_interpolator(interpolate_type order) noexcept
      : m_order(order)
    {}

    real evaluate(const raw_sample& a,
                  const raw_sample& b,
                  const time        t) const noexcept
    {
        switch (m_order) {
        case interpolate_type::none:
            return b.value;

        case interpolate_type::qss1:
            return linear(a, b, t);

        case interpolate_type::qss2:
            return hermite_cubic(a, b, t);

        case interpolate_type::qss3:
            return taylor_quadratic(a, t);
        }

        return b.value;
    }

    real extrapolate(const raw_sample& a, const time t) const noexcept
    {
        switch (m_order) {
        case interpolate_type::none:
            return a.value;

        case interpolate_type::qss1:
            return a.value;

        case interpolate_type::qss2: {
            const auto dt = time_domain::to_real(t - a.t);

            return a.value + a.slope * dt;
        }

        case interpolate_type::qss3:
            return taylor_quadratic(a, t);
        }
        return a.value;
    }

    interpolate_type order() const noexcept { return m_order; }

private:
    interpolate_type m_order;

    static real linear(const raw_sample& a,
                       const raw_sample& b,
                       const time        t) noexcept
    {
        const auto h = b.t - a.t;
        if (h <= time_domain::zero)
            return a.value;

        if (t <= a.t)
            return a.value;

        if (t >= b.t)
            return b.value;

        const auto u = (t - a.t) / h;
        return a.value + u * (b.value - a.value);
    }

    static real hermite_cubic(const raw_sample& a,
                              const raw_sample& b,
                              const time        t) noexcept
    {
        if (b.t <= a.t)
            return a.value;

        const auto h  = time_domain::to_real(b.t - a.t);
        const auto u  = time_domain::to_real(t - a.t) / h;
        const auto u2 = u * u;
        const auto u3 = u2 * u;

        const auto h00 = 2 * u3 - 3 * u2 + 1;
        const auto h10 = u3 - 2 * u2 + u;
        const auto h01 = -2 * u3 + 3 * u2;
        const auto h11 = u3 - u2;

        return h00 * a.value + h10 * h * a.slope + h01 * b.value +
               h11 * h * b.slope;
    }

    static real taylor_quadratic(const raw_sample& a, const time t) noexcept
    {
        const auto dt = time_domain::to_real(t - a.t);

        return a.value + a.slope * dt + 0.5 * a.curvature * dt * dt;
    }
};

/// Observer -- Pure SPSC (Single Producer, Single Consumer), simulation
/// thread side. Reduced to a thin raw-sample relay: all resampling logic
/// (pending/commit, interpolation, dedup) now lives in @c resampler, owned
/// exclusively by the copy task. observe() does no coalescing of
/// simultaneous events anymore -- every call is pushed as-is; the
/// resampler on the reading side handles simultaneity (same t) using the
/// global simulation clock to know when a point is truly final.
///
/// This split matters for interactive/UI-driven simulations where a given
/// model can stay quiet for long stretches while the simulation clock
/// keeps advancing elsewhere: since confirmation now depends on the global
/// clock (read by the copy task), not on this model's own next event,
/// data becomes visible promptly regardless of how sparse this specific
/// model's events are.
class observer
{
private:
    friend struct binary_access;

public:
    static inline constexpr auto raw_buffer_size = 256;

    using raw_buffer_type = circular_buffer<raw_sample, raw_buffer_size>;

    observer(const model_id mdl) noexcept;
    observer(const observer& other) noexcept;
    observer& operator=(const observer&) = delete;

    /// Push a raw sample. Called from the simulation task for each state
    /// change. O(1), no resampling logic here anymore.
    ///
    /// @return buffer_status::overflow if the sample was lost (raw_buffer
    /// full and not drained in time by the copy task), near_full if the
    /// occupancy threshold was crossed, ok otherwise.
    buffer_status observe(const raw_sample& s) noexcept;

    /// Reset the circular_buffer and the last value.
    void reset() noexcept;

    /// Retrieves the underlying model identifier.
    model_id model() const noexcept { return m_model; }

    /// The value of the last observation, readable from any thread: the views
    /// that only show the current state (grids, graphs) need no series.
    real last_value() const noexcept
    {
        return m_last_value.load(std::memory_order_relaxed);
    }

    /// Designated single reader: the copy task's resampler for this
    /// model. Justified now (unlike before) because a real, dedicated
    /// consumer exists on the other side of the SPSC contract.
    raw_buffer_type& raw_buffer() noexcept { return m_raw; }

private:
    // Alert threshold expressed as a fraction (Num/Denum) of raw_buffer
    // capacity. Default 3/4 (75%).
    template<std::size_t Num = 3, std::size_t Denum = 4>
    bool raw_over_threshold() const noexcept
    {
        return m_raw.size() * Denum >= m_raw.capacity() * Num;
    }

    buffer_status raw_fill_status() const noexcept
    {
        return raw_over_threshold() ? buffer_status::near_full
                                    : buffer_status::ok;
    }

    model_id          m_model  = undefined<model_id>();
    time              m_last_t = time_domain::negative_infinity;
    std::atomic<real> m_last_value{ zero };

    circular_buffer<raw_sample, raw_buffer_size> m_raw;
};

/// Resampler -- owned exclusively by the copy task, ONE instance per
/// model (model::obs_id and observers::m_model). Holds all the
/// state that used to live in observer::observe()/commit_pending(): the
/// pending point, the interpolation anchor, the resampling grid position,
/// and the dedup state. Never touched by the simulation thread.
///
/// The samples read and the points produced stay in the resampler until a
/// consumer takes them (@c simulation::drain_observations()): the simulation
/// keeps no series, each consumer stores what it needs.
class resampler
{
public:
    friend struct binary_access;

    resampler() noexcept;
    resampler(const time dt, const interpolate_type order) noexcept;

    /// Call periodically (e.g. once per UI refresh, or once per completed
    /// global simulation step) for this model. Drains everything currently
    /// available in raw_buffer, confirms the pending point once `now` has
    /// passed it, and -- if `now` is +infinity -- finalizes the series
    /// (equivalent of the former flush(+infinity)).
    void tick(observer& obs, const time now) noexcept;

    /// Same as the other @c tick() with samples read elsewhere (an @c .irb
    /// file).
    void tick(std::span<const raw_sample> samples, const time now) noexcept;

    /// Forgets the pending point, the anchor and the outputs (the series is
    /// restarted); keeps the parameters (dt, interpolation). Use it when the
    /// simulation is initialized again.
    void reset() noexcept;

    time             time_step() const noexcept { return m_dt; }
    interpolate_type interpolation() const noexcept { return m_interp.order(); }

    /// The raw samples read since the last @c clear_outputs().
    std::span<const raw_sample> raw_output() const noexcept
    {
        return std::span(m_raw_batch.data(), m_raw_batch.size());
    }

    /// The resampled points produced since the last @c clear_outputs().
    std::span<const resampled_sample> output() const noexcept
    {
        return std::span(m_batch.data(), m_batch.size());
    }

    /// Position of the first sample of @c raw_output() in the whole series of
    /// raw samples. A rewind restores an earlier position: the consumer
    /// replaces what it has from this position.
    u64 raw_output_index() const noexcept
    {
        return m_raw_count - static_cast<u64>(m_raw_batch.size());
    }

    /// Position of the first point of @c output() in the whole resampled
    /// series, see @c raw_output_index().
    u64 output_index() const noexcept
    {
        return m_point_count - static_cast<u64>(m_batch.size());
    }

    /// Number of points of the whole resampled series produced so far.
    u64 point_count() const noexcept { return m_point_count; }

    void clear_outputs() noexcept;

private:
    void ingest(const raw_sample& s) noexcept;
    void commit_pending() noexcept;
    void finalize() noexcept;
    void advance(const time now) noexcept;

    void push_resampled(const time t, const real value) noexcept;

    vector<resampled_sample> m_batch;
    vector<raw_sample>       m_raw_batch;
    u64                      m_point_count = 0;
    u64                      m_raw_count   = 0;
    time                     m_dt;
    time                     m_next_sample_time  = time_domain::zero;
    real                     m_last_pushed_value = zero;
    raw_sample               m_pending{};
    raw_sample               m_prev{};

    qss_interpolator m_interp;
    bool             m_has_pending     = false;
    bool             m_has_prev        = false;
    bool             m_has_last_pushed = false;
};

static inline constexpr u32 invalid_heap_handle = 0xffffffff;

/**
   An indexed 4-ary implicit heap of the @c time-next dates of the models.

   A handle is stable from @c alloc() to @c destroy() and leaves the heap with
   @c pop() or @c remove() (detached) until @c reintegrate(). The four
   children of an entry share a cache line and the top levels stay in the
   cache: the scheduler moves one entry per date change.
 */
template<typename A = allocator<new_delete_memory_resource>>
class heap
{
public:
    using this_container = heap<A>;
    using allocator_type = A;
    using index_type     = u32;
    using handle         = u32;

    /// The date of a handle in the heap (infinity for a detached handle) and
    /// its model.
    struct node {
        time     tn;
        model_id id;
    };

private:
    friend struct binary_access;

    // The index of the model breaks the ties of dates: the order of the
    // simultaneous models does not depend on the history of the heap. It uses
    // the padding of the entry.
    struct entry {
        time tn;
        u32  handle;
        u32  key;
    };

    static constexpr bool less(const entry& a, const entry& b) noexcept
    {
        return a.tn < b.tn or (a.tn == b.tn and a.key < b.key);
    }

    static constexpr u32 arity = 4;

    /// A free handle stores @c free_tag with the next free handle in @c m_pos,
    /// @c free_end ends the list: free_tag | free_end differs from
    /// invalid_heap_handle, the position of a detached handle.
    static constexpr u32 free_tag = 0x80000000u;
    static constexpr u32 free_end = 0x7ffffffeu;

    entry*    m_entries{ nullptr }; // the implicit heap, m_size entries.
    model_id* m_ids{ nullptr };     // the model of each handle.
    u32*      m_pos{ nullptr };     // the entry of each handle.
    u32       m_size{ 0 };
    u32       max_size{ 0 };
    u32       capacity{ 0 };
    u32       free_list{ invalid_heap_handle };

    [[no_unique_address]] allocator_type m_alloc;

public:
    heap() noexcept = default;

    explicit constexpr heap(
      clamped_value<int, 512, INT_MAX> pcapacity) noexcept;

    constexpr heap(const heap& other) noexcept;
    constexpr heap(heap&& other) noexcept;
    constexpr heap& operator=(const heap& other) noexcept;
    constexpr heap& operator=(heap&& other) noexcept;

    constexpr ~heap() noexcept;

    /** Clear and free the allocated buffer. */
    constexpr void destroy() noexcept;

    /** Clear the buffer: no handle remains. */
    constexpr void clear() noexcept;

    /**
       Try to allocate a new buffer, copy the old buffer into the new one
       assign the new buffer.

       This function returns false and to nothing on the buffer if the @c
       new_capacity can hold the current capacity and if a new buffer can be
       allocate.
     */
    constexpr bool reserve(std::integral auto new_capacity) noexcept;

    /** Allocate a new handle for the model @c id and insert it at @c tn. */
    constexpr handle alloc(time tn, model_id id) noexcept;

    /** Free a detached handle. */
    constexpr void   destroy(handle elem) noexcept;
    constexpr void   reintegrate(time tn, handle elem) noexcept;
    constexpr void   remove(handle elem) noexcept;
    constexpr handle pop() noexcept;
    constexpr void   decrease(time tn, handle elem) noexcept;
    constexpr void   increase(time tn, handle elem) noexcept;

    constexpr unsigned size() const noexcept;

    constexpr bool full() const noexcept;
    constexpr bool empty() const noexcept;
    constexpr bool is_in_tree(handle h) const noexcept;

    constexpr handle top() const noexcept;

    /// The smallest date of the heap, which must not be empty.
    constexpr time top_tn() const noexcept;

    constexpr node operator[](handle h) const noexcept;

private:
    static constexpr std::size_t buffer_bytes(u32 cap) noexcept;

    constexpr void place(u32 pos, const entry e) noexcept;
    constexpr void sift_up(u32 pos, const entry e) noexcept;
    constexpr void sift_down(u32 pos, const entry e) noexcept;
    constexpr void erase_at(u32 pos) noexcept;
};

/*****************************************************************************
 *
 * scheduler
 *
 ****************************************************************************/

/**
   The heap nodes are only allocated and freed using the @c heap::alloc()
   and @c heap::destroy() functions. These functions make a link between @c
   model and
   @c heap::node via the @c heap::node::id and the @c model::handle
   attributes. Make sure you check model and node at the same time. If a
   model is allocate, you must allocate a node before using the scheduler.
   If a model is delete, you must free the node to free memory.

   A node is detached from the heap (`heap::is_in_tree()` is false) after
   `heap::pop()` or `heap::remove()` and until `heap::reintegrate()`.
 */
template<typename A = allocator<new_delete_memory_resource>>
class scheduller
{
public:
    using this_container = heap<A>;
    using allocator_type = A;

private:
    friend struct binary_access;

    heap<A> m_heap;

public:
    using internal_value_type = heap<A>;
    using handle              = u32;

    scheduller() noexcept = default;
    explicit scheduller(clamped_value<int, 512, INT_MAX> capacity) noexcept;

    bool reserve(std::integral auto new_capacity) noexcept;
    void clear() noexcept;
    void destroy() noexcept;

    /**
       Allocate a new @c heap::node and makes a link between @c heap::node
       and
       @c model (@c heap::node::id equal @c id and @c mdl.handle equal to
       the newly @c handle.

       This function @c abort if the scheduller fail to allocate more nodes.
       Use the @c can_alloc() before use.
     */
    void alloc(model& mdl, model_id id, time tn) noexcept;

    /**
       Unlink the @c model and the @c heap::node if it exists and free
       memory used by the @c heap::node.
     */
    void free(model& mdl) noexcept;

    /**
       Insert or reinsert the node into the @c heap. Use this function only
       and only if the node is detached via the @c remove() or the @c pop()
       functions.
     */
    void reintegrate(model& mdl, time tn) noexcept;

    /**
       Remove the @c node from the tree of the heap. The @c node can be
       reuse with the @c reintegrate() function.
     */
    void remove(model& mdl) noexcept;

    /**
       According to the @c tn parameter, @c update function call the @c
       increase or @c decrease function. You can you this function only if
       the node is in the tree.
     */
    void update(model& mdl, time tn) noexcept;

    /**
       Move the node of @c mdl, in the tree, to the date @c tn earlier or
       later than its current date in the heap. Unlike @c update, @c mdl.tn
       can already hold the new date.
     */
    void reschedule(model& mdl, time tn) noexcept;

    void increase(model& mdl, time tn) noexcept;
    void decrease(model& mdl, time tn) noexcept;

    /**
       Remove all @c node with the same @c tn from the tree of the heap and
       append their models to @c out. The @c node can be reuse with the @c
       reintegrate() function.
     */
    void pop(vector<model_id>& out) noexcept;

    /** Returns the top event @c time-next in the heap. */
    time tn() const noexcept;

    /** Returns the @c time-next event for handle. */
    time tn(handle h) const noexcept;

    /**
       Return true if the node @c h is a valid heap handle and if `h` is
       equal to `root` or if the node prev, next or child handle are not
       null.
     */
    bool is_in_tree(handle h) const noexcept;

    bool empty() const noexcept;
};

/// Stores two simulation time values, the begin `]-oo, +oo[` and the end
/// value
/// `]begin, +oo]`. This function take care to keep @c begin less than @c
/// end value.
class time_limit
{
private:
    time m_begin = time_domain::zero;
    time m_end{ 100 };

public:
    /// Assigns the bounds if @c begin_ is finite and lower than @c end_,
    /// otherwise nothing changes. @c end_ can be infinite.
    constexpr bool set_bound(const time begin_, const time end_) noexcept;

    /// Assigns the bounds if @c begin_ is finite and @c duration_ positive,
    /// otherwise nothing changes. @c duration_ can be infinite.
    constexpr bool set_duration(const time begin_,
                                const time duration_) noexcept;

    /// @return true if @c value reaches the end.
    constexpr bool expired(const time value) const noexcept;

    constexpr time duration() const noexcept;
    constexpr time begin() const noexcept;
    constexpr time end() const noexcept;
};

enum class output_port_id : u64;

struct node {
    static constexpr u32 no_sum = UINT32_MAX;

    constexpr node() noexcept = default;
    constexpr node(const model_id id, const i8 port) noexcept;
    constexpr node(const model_id id, const i8 port, const u32 sum_) noexcept;

    model_id model      = undefined<model_id>();
    i8       port_index = 0;

    /// The input of a sum port (@c simulation::sum_inputs) fed by this
    /// connection, or @c no_sum: the message goes to the port.
    u32 sum = no_sum;
};

static_assert(sizeof(node) == 16, "the sum index lives in the padding");

/// The last message of one source of a sum port, at the date @c t.
struct sum_input {
    message value = {};
    time    t     = time_domain::zero;
    u32     port  = 0; ///< The index of its @c sum_port.
};

/// An input port that receives the sum of a @c sum_port.
struct sum_destination {
    model_id mdl  = undefined<model_id>();
    i8       port = 0;
};

/// The sum of the last messages of its sources (@c sum_inputs from @c first to
/// @c first + @c count), sent in one message by step to its destinations
/// (@c sum_destinations from @c first_destination) in place of these messages.
/// It replaces a chain of sum models: a coupled model "sums then models" is a
/// model whose state keeps the sums.
///
/// Above @c incremental_threshold sources, a message updates @c total by its
/// difference with the last message of its source, and @c total is recomputed
/// from the sources every @c count updates: the cost of a message does not
/// depend on the number of sources and the rounding errors do not accumulate.
struct sum_port {
    static constexpr u32 incremental_threshold = 64;

    u32 first             = 0;
    u32 count             = 0;
    u32 first_destination = 0;
    u32 destinations      = 0;

    message total   = {}; ///< The sum at @c total_t, incremental mode only.
    time    total_t = time_domain::zero;
    u32     updates = 0; ///< The updates of @c total since its computation.

    bool active = false; ///< A source sent a message in the current step.

    constexpr bool is_incremental() const noexcept
    {
        return count > incremental_threshold;
    }
};

/** Stores a list of @c node to make connection between models. Each output port
 * of atomic models stores a static list of @c node and a linked list of @c
 * block_node.
 */
struct block_node {
    small_vector<node, 4> nodes;

    block_node_id next = undefined<block_node_id>();
};

struct input_port {
    u32 position = 0; /**< The current read position in the
                                message buffer. */
    u16 size = 0;     /**< The current size of the message
                                buffer. */
    u16 capacity = 0; /**< The capacity of the message list. */

    /** Assign zero to @c position @c size and @c capacity variables. */
    constexpr void reset() noexcept;
};

struct output_port {
    small_vector<node, 4> connections; /**< A list of connected nodes. */

    block_node_id next = undefined<block_node_id>(); /**< The next block
                                                node in the linked
                                                list of output port
                                                connections. */

    /** Call the @c Function for each node from the @c output_port::connection
     * and/or from the @c output_port::next linked list. All nodes without valid
     * model are remove, all @c block_node empty are remove and if @c
     * output_port::connection have free space, we merge nodes from @c
     * output_port::next linked list. The @c Function is called with
     * `(model*, const node&, args...)`: the model is @c nullptr for a node of
     * a sum port, which does not depend on a destination model. */
    template<typename Function, typename... Args>
    void for_each(model_store&                           models,
                  data_array<block_node, block_node_id>& nodes,
                  Function&&                             fn,
                  Args&&... args) noexcept;
};

using observer_name  = small_string<32>;
using observers_type = id_data_array<observer,
                                     observer_id,
                                     allocator<new_delete_memory_resource>,
                                     observer_name,
                                     resampler>;

/// The outputs of the resampler of an observer, see
/// @c simulation::drain_observations().
struct observation_batch {
    observer_id                       id;
    const observer&                   obs;
    const resampler&                  sampler;
    std::span<const raw_sample>       raws;
    std::span<const resampled_sample> points;
};

/// Receives the outputs of the resamplers, on the thread of the resamplers.
/// Each consumer (file, curves...) keeps the part of the series it needs.
class observation_sink
{
public:
    virtual ~observation_sink() noexcept = default;

    virtual status consume(const observation_batch& batch) noexcept = 0;

    /// The resamplers of @c sim went back to an earlier state (a rewind, a
    /// new start): the next outputs restart from their
    /// @c resampler::output_index().
    virtual void rewind(const simulation& sim) noexcept = 0;
};

/// The editions of a simulation that its player does again when it replays
/// the steps (a rewind, a jump forward, a replay after a start): see @c
/// simulation_player::set_edition_replay(). The owner of the editions (a
/// journal of commands) keeps them with the step after which they were done.
class edition_replay
{
public:
    virtual ~edition_replay() noexcept = default;

    /// The date of the first edition done after the step @c step, infinity if
    /// there is none.
    virtual time edition_time(u64 step) const noexcept = 0;

    /// Applies again, in order, the editions done after the step @c step, the
    /// clock of the simulation at the date of each one.
    virtual status replay(u64 step) noexcept = 0;

    /// Forgets the editions done after the steps greater than @c step: a new
    /// edition replaces the future.
    virtual void forget_after(u64 step) noexcept = 0;
};

/// The result of a selection computed from its observation trajectory. The
/// direction of the optimization belongs to the objective: @c min_last and
/// @c max_last both take the last observation value.
enum class criteria_type {
    min_last,  //!< Last observation value (one real).
    max_last,  //!< Last observation value (one real).
    min,       //!< Observation value with the lowest value (one real).
    max,       //!< Observation value with the highest value (one real).
    time_mean, //!< Mean of the observation over the duration of the
               //!< sub-simulation, constant between two raw samples.
};

enum class factor_type : u8 {
    single, //!< Only one value (input port parame ter do nothing)
    fixed,  //!< A vector of real (input port parame ter do nothing)
    random, //!< A distribution and a counter (input port parame ter do nothing)

    single_add, //!< Only one value and add input port value.
    fixed_add,  //!< A vector of real and add input port value.
    random_add, //!< A distribution and a counter and add input port value.

    single_mult, //!< Only one value and multiply with input port value.
    fixed_mult,  //!< A vector of real and multiply with input port value.
    random_mult  //!< A distribution and a counter and multiply with input port
                 //!< value.
};

static constexpr const std::string_view criteria_type_names[] = {
    "min-last", "max-last", "min", "max", "time-mean"
};

static constexpr const std::string_view factor_type_names[] = {
    "single",     "fixed",       "random",     "single-add", "fixed-add",
    "random-add", "single-mult", "fixed-mult", "random-mult"

};

struct single_factor {
    real value;
};

struct fixed_factor {
    vector<real> values;
};

/// The factors of the same non null group are read together: the scenario i
/// takes the i-th value of each of them, they need the same number of values.
/// The groups and the factors without group are combined in a cartesian
/// product.
struct factor_link {
    u32 group = 0u; //!< 0: no group.
};

enum class optimization_method : u8 {
    epsilon_constrained,
    simple,
    weighted_sum
};

enum class optimization_type : u8 { maximize, minimize };

/// The scale of the values of a weighted sum: @c none keeps the observed
/// values, with two scenarios @c min_max gives 0 and 1 whatever the gap.
enum class norm_type : u8 { min_max, z_score, none };

enum class operation_type : u8 { equal, not_equal, greater_equal, less_equal };

struct weighted_sum_parameters {
    vector<real>              weights;
    vector<optimization_type> types;
    norm_type                 norm = norm_type::min_max;
};

struct epsilon_constrained_parameters {
    vector<real>           epsilons;
    vector<operation_type> operations;

    selection_id primary = undefined<selection_id>();

    bool valid(const std::integral auto i, const real v) const noexcept
    {
        switch (operations[i]) {
        case operation_type::equal:
            return epsilons[i] == v;

        case operation_type::not_equal:
            return epsilons[i] != v;

        case operation_type::greater_equal:
            return v >= epsilons[i];

        case operation_type::less_equal:
            return v <= epsilons[i];
        }

        unreachable();
    }
};

struct simple_parameters {
    selection_id primary = undefined<selection_id>();
};

struct objective_function {
    optimization_method method = optimization_method::simple;
    optimization_type   type   = optimization_type::maximize;

    weighted_sum_parameters        weighted_sum_params;
    epsilon_constrained_parameters epsilon_constrained_params;
    simple_parameters              simple_params;

    void clear() noexcept
    {
        method = optimization_method::simple;
        type   = optimization_type::maximize;

        weighted_sum_params.norm = norm_type::min_max;
        weighted_sum_params.types.clear();
        weighted_sum_params.weights.clear();

        epsilon_constrained_params.epsilons.clear();
        epsilon_constrained_params.operations.clear();
        epsilon_constrained_params.primary = undefined<selection_id>();

        simple_params.primary = undefined<selection_id>();
    }
};

struct random_factor {
    std::array<real, 2> reals = { 0, 1 };
    std::array<i32, 2>  ints  = { 0, 0 };
    u32                 count = 10u;
    distribution_type   dist  = distribution_type::uniform_real;

    /** Allocate and fill a new vector with random values according to the
     * random distribution and parameters. */
    vector<real> gen(std::span<u64, 6> key) const noexcept;
};

using simulation_factor = id_data_array<void,
                                        factor_id,
                                        allocator<new_delete_memory_resource>,
                                        model_id, //!< model to parametrize
                                        name_str,
                                        factor_type,
                                        single_factor,
                                        fixed_factor,
                                        random_factor,
                                        factor_link>;

using simulation_selection = id_data_array<
  void,
  selection_id,
  allocator<new_delete_memory_resource>,
  model_id, //!< model to parametrize
  name_str,
  criteria_type //!< observation trajectory selection function
  >;

struct embedded_simulation;

/// An output of a watched model (see @c simulation::watch()) or, for a model
/// without output port, a change of its watched value.
struct watched_event {
    time     t;
    model_id mdl;
    i32      port;  ///< The output port, -1 for a model without output port.
    real     value; ///< The first real of the message, or the new value.
};

/** The bytes of a @c logical_memory, stored in the simulation outside of the
 * model: a model stays as small as the largest dynamics. */
struct memory_bank {
    static constexpr int size = 1 << 16;

    vector<u8> bytes;
};

/** The points of the tables, shared by the models which read the same source:
 * see @c simulation::load_table(). */
struct lookup_table {
    static constexpr int max_points = 1 << 20;

    i64          content = 0; ///< The source, as in the @c parameter.
    bool         loaded  = false;
    vector<real> xs;
    vector<real> ys;
};

/// The models of a simulation step grouped by dynamics type, in insertion
/// order inside a type. Running the transitions of a type one after the other
/// makes the indirect call of the dispatch predictable.
class model_buckets
{
public:
    /// @return false if the bucket of @c type cannot grow.
    bool push(dynamics_type type, model_id id) noexcept
    {
        auto& bucket = m_buckets[ordinal(type)];
        if (bucket.empty() and not m_used.emplace_back(type))
            return false;

        return bucket.emplace_back(id) != nullptr;
    }

    /// Empties the used buckets only and keeps their capacity.
    void clear() noexcept
    {
        for (const auto type : m_used)
            m_buckets[ordinal(type)].clear();
        m_used.clear();
    }

    /// Releases the memory of all the buckets.
    void destroy() noexcept
    {
        for (auto& bucket : m_buckets)
            bucket.destroy();
        m_used.destroy();
    }

    /// The types of the non-empty buckets, in the order of their first use.
    std::span<const dynamics_type> types() const noexcept
    {
        return std::span(m_used.data(), m_used.size());
    }

    /// The models of @c type, in insertion order.
    std::span<const model_id> models(dynamics_type type) const noexcept
    {
        const auto& bucket = m_buckets[ordinal(type)];
        return std::span(bucket.data(), bucket.size());
    }

    std::size_t size() const noexcept
    {
        std::size_t n = 0;
        for (const auto type : m_used)
            n += m_buckets[ordinal(type)].size();
        return n;
    }

private:
    std::array<vector<model_id>, dynamics_type_size()> m_buckets;
    vector<dynamics_type>                              m_used;
};

/// The models stored by dynamics type: each type has its slots, of the exact
/// size of its dynamics, in blocks of fixed size that never move, so a model
/// keeps its address. A slot is the model identifier followed by the model,
/// cut after its dynamics.
///
/// A @c model_id is, from the high bits: the type (8 bits), the place plus one
/// among the slots of the type (24 bits), the generation of the slot (4 bits)
/// and a dense index (28 bits). The address of a model is read in the small
/// table of the blocks of its type. The dense index, returned by
/// @c get_index, indexes the arrays by model (parameters, observers,
/// interface). The generation changes at each free of the slot: an identifier
/// kept after the free of its model is not valid for the next model of the
/// slot, until the generation wraps.
class model_store
{
public:
    using identifier_type = model_id;
    using value_type      = model;

    static constexpr u32 slot_head = 16;
    /// The slot head: the identifier of the model, then the generation of
    /// the slot, kept when the slot is free.
    static constexpr u32 generation_offset = 8;
    static constexpr u32 type_bits         = 8;
    static constexpr u32 place_bits        = 24;
    static constexpr u32 generation_bits   = 4;
    static constexpr u32 dense_bits        = 28;
    static constexpr u32 max_places        = (1u << place_bits) - 2u;
    static constexpr u32 max_dense         = (1u << dense_bits) - 1u;
    static constexpr u32 type_count        = 1u << type_bits;

    model_store() noexcept = default;
    explicit model_store(std::integral auto capacity) noexcept
    {
        (void)reserve(capacity);
    }
    model_store(const model_store& other) noexcept;
    model_store(model_store&& other) noexcept;
    model_store& operator=(const model_store& other) noexcept;
    model_store& operator=(model_store&& other) noexcept;
    ~model_store() noexcept { destroy(); }

    bool reserve(std::integral auto capacity) noexcept
    {
        if (std::cmp_less_equal(capacity, m_capacity))
            return true;
        if (std::cmp_greater(capacity, max_dense) or
            not m_dense.resize(static_cast<sz>(capacity)))
            return false;
        m_capacity = static_cast<u32>(capacity);
        return true;
    }

    bool can_alloc(std::integral auto nb) const noexcept
    {
        return std::cmp_less_equal(m_size + static_cast<u64>(nb), m_capacity);
    }
    bool can_alloc() const noexcept { return m_size < m_capacity; }

    model& alloc(dynamics_type type) noexcept;
    void   free(model& mdl) noexcept;
    void   free(model_id id) noexcept;

    model&       get(model_id id) noexcept { return *address(id); }
    const model& get(model_id id) const noexcept { return *address(id); }
    model*       try_to_get(model_id id) const noexcept;
    model*       try_to_get_from_pos(std::integral auto index) const noexcept
    {
        return std::cmp_less(index, m_max_used)
                 ? try_to_get(m_dense[static_cast<sz>(index)])
                 : nullptr;
    }
    bool exists(model_id id) const noexcept { return try_to_get(id); }

    model_id get_id(const model& mdl) const noexcept;
    model_id get_id(const model* mdl) const noexcept { return get_id(*mdl); }

    bool next(model*& mdl) noexcept;
    bool next(const model*& mdl) const noexcept;

    bool     empty() const noexcept { return m_size == 0; }
    unsigned size() const noexcept { return m_size; }
    int      ssize() const noexcept { return static_cast<int>(m_size); }
    int      capacity() const noexcept { return static_cast<int>(m_capacity); }
    int      max_used() const noexcept { return static_cast<int>(m_max_used); }

    void clear() noexcept;
    void destroy() noexcept;

    template<bool is_const>
    struct iterator_base {
        using iterator_concept = std::forward_iterator_tag;
        using difference_type  = std::ptrdiff_t;
        using value_type = std::conditional_t<is_const, const model, model>;
        using store_type = std::
          conditional_t<is_const, const model_store, model_store>;

        store_type* self = nullptr;
        value_type* cur  = nullptr;

        value_type&    operator*() const noexcept { return *cur; }
        value_type*    operator->() const noexcept { return cur; }
        iterator_base& operator++() noexcept
        {
            if (not self->next(cur))
                cur = nullptr;
            return *this;
        }
        iterator_base operator++(int) noexcept
        {
            auto ret = *this;
            ++*this;
            return ret;
        }
        bool operator==(const iterator_base& o) const noexcept
        {
            return cur == o.cur;
        }
    };

    using iterator       = iterator_base<false>;
    using const_iterator = iterator_base<true>;

    iterator begin() noexcept
    {
        model* first = nullptr;
        return iterator{ this, next(first) ? first : nullptr };
    }
    iterator       end() noexcept { return iterator{ this, nullptr }; }
    const_iterator begin() const noexcept
    {
        const model* first = nullptr;
        return const_iterator{ this, next(first) ? first : nullptr };
    }
    const_iterator end() const noexcept
    {
        return const_iterator{ this, nullptr };
    }

    static constexpr u32 type_of(model_id id) noexcept
    {
        return static_cast<u32>(static_cast<u64>(id) >> (64u - type_bits));
    }
    static constexpr u32 generation_of(model_id id) noexcept
    {
        return static_cast<u32>(static_cast<u64>(id) >> dense_bits) &
               ((1u << generation_bits) - 1u);
    }
    static constexpr dynamics_type dynamics_of(model_id id) noexcept
    {
        return static_cast<dynamics_type>(type_of(id));
    }
    static constexpr u32 place_of(model_id id) noexcept
    {
        return static_cast<u32>((static_cast<u64>(id) >> 32) &
                                ((1u << place_bits) - 1u)) -
               1u;
    }
    static constexpr model_id make_id(u32 type,
                                      u32 generation,
                                      u32 place,
                                      u32 dense) noexcept
    {
        return static_cast<model_id>(
          (static_cast<u64>(type) << (64u - type_bits)) |
          (static_cast<u64>(place + 1u) << 32) |
          (static_cast<u64>(generation) << dense_bits) | dense);
    }

    /// Writes and reads the store: the dense array, the free lists and the
    /// slots in use.
    template<typename Ar>
    void serialize(Ar& ar) noexcept;

private:
    model*     address(model_id id) const noexcept;
    std::byte* slot(u32 type, u32 place) const noexcept;
    bool       add_block(u32 type) noexcept;
    bool       ensure_places(u32 type, u32 places) noexcept;
    model&     construct(model_id id) noexcept;

    std::array<vector<std::byte*>, type_count> m_blocks;
    std::array<u32, type_count>                m_used{}; // places ever used
    std::array<vector<u32>, type_count>        m_free_places;

    vector<model_id> m_dense; // by dense index, undefined when free
    vector<u32>      m_free_dense;
    u32              m_capacity = 0;
    u32              m_size     = 0;
    u32              m_max_used = 0;
};

class simulation
{
public:
    vector<model_id> immediate_models;

    /// The imminent and the receiving models of the step, grouped by type
    /// for the transitions.
    model_buckets transitions;

    /** The models with a null time advance: they run at the next step
     * without going through the scheduler. */
    vector<model_id>       zero_ta_models;
    vector<output_port_id> active_output_ports;
    vector<message>        active_output_messages;
    vector<message>        message_buffer;

    /** The input port and the message of each connection of the active output
     * ports, recorded by the first pass of run(): the second pass fills the
     * message buffer without looking for the models again. */
    struct delivery {
        input_port* port;
        u32         message;
    };
    vector<delivery> deliveries;

    vector<parameter>      parameters;
    vector<observer_id>    immediate_observers;

    vector<sum_input>       sum_inputs;
    vector<sum_port>        sum_ports;
    vector<sum_destination> sum_destinations;

    /// The sum ports that received a message in the current step.
    vector<u32> active_sum_ports;

    model_store                                             models;
    data_array<hierarchical_state_machine, hsm_id>          hsms;
    data_array<embedded_simulation, embedded_simulation_id> sims;
    data_array<memory_bank, memory_id>                      memories;
    data_array<lookup_table, lookup_table_id>               tables;

    observers_type observers;

    data_array<block_node, block_node_id>                    nodes;
    data_array<output_port, output_port_id>                  output_ports;
    data_array<ring_buffer<dated_message>, dated_message_id> dated_messages;

    scheduller<allocator<new_delete_memory_resource>> sched;

    external_source srcs;

    time_limit limits;

private:
    friend struct binary_access;

    std::atomic<time> t = time_domain::infinity;

    /**
     * The latest not infinity simulation time. At begin of the simulation,
     * @c last_valid_t equals the begin date. During simulation @c
     * last_valid_t stores the latest valid simulation time (neither
     * infinity.
     */
    time last_valid_t = time_domain::zero;

public:
    time last_time() const noexcept { return last_valid_t; }
    time current_time() const noexcept { return t; }
    void current_time(const time new_t) noexcept
    {
        if (limits.begin() <= new_t and new_t < limits.end())
            t = new_t;
    }

    model_id get_id(const model& mdl) const;

    template<typename Dynamics>
    model_id get_id(const Dynamics& dyn) const;

public:
    //! Use the default malloc memory resource to allocate all memory need
    //! by sub-containers.
    simulation(const simulation_reserve_definition& res =
                 simulation_reserve_definition(),
               const external_source_reserve_definition& psrcs =
                 external_source_reserve_definition()) noexcept;

    simulation(const simulation& other) noexcept;
    simulation(simulation&& other) noexcept;
    simulation& operator=(const simulation& other) noexcept;
    simulation& operator=(simulation&& other) noexcept;

    /** Call the @C destroy function to free allocated memory */
    ~simulation() noexcept;

    /** Grow models dependant data-array and vectors according to the factor
     * Num Denum.
     * @return true if success.
     */
    template<int Num, int Denum>
    bool grow_models() noexcept;

    /** Grow models dependant data-array and vectors according to @a
     * capacity.
     * @return true if success.
     */
    bool grow_models_to(std::integral auto capacity) noexcept;

    /** Grow connections dependant data-array and vectors according to the
     * factor Num Denum.
     * @return true if success.
     */
    template<int Num, int Denum>
    bool grow_connections() noexcept;

    /** Grow connections dependant data-array and vectors according to the
     * capacity.
     * @return true if success.
     */
    bool grow_connections_to(std::integral auto capacity) noexcept;

    /** Clear, delete or destroy any buffer allocated in constructor
     * or in @c realloc() function. Use the @c realloc() function to
     * allocate new buffer and use simulation again. */
    void destroy() noexcept;

    bool can_alloc(std::integral auto place) const noexcept;

    //! @brief cleanup simulation object
    //!
    //! Clean scheduler and input/output port from message.
    void clean() noexcept;

    //! @brief cleanup simulation and destroy all models and
    //! connections
    void clear() noexcept;

    //! @brief This function allocates dynamics and models.
    template<typename Dynamics>
    Dynamics& alloc() noexcept;

    //! @brief This function allocates dynamics and models.
    model& clone(const model& mdl) noexcept;

    //! @brief This function allocates dynamics and models.
    model& alloc(dynamics_type type) noexcept;

    /// Allocate a new observer for the model @c mdl. The resample raw-sample
    /// use the @c simulation::observation_time_step as dt an automatically
    /// detect the interpolate type.
    status observe(model& mdl) noexcept;

    /// Allocate a new observer for the model @c mdl and resample raw-sample
    /// with @c dt time-step. The interpolate type is automatically detected.
    status observe(model& mdl, const time) noexcept;

    void unobserve(model& mdl) noexcept;

    /**
     * The constant model @c id takes @c value and sends it in the next step,
     * at the current date. Its next emission, if any, is replaced.
     *
     * @return @c simulation_errc::command_model_error if @c id is not a
     * constant model, @c simulation_errc::constant_value_error if @c value is
     * not finite.
     */
    status send_value(model_id id, real value) noexcept;

    /**
     * The outputs of the model @c id, or the changes of the watched value of
     * a model without output port (a @c counter), are added to @c
     * watched_events() during the steps. The unwatched models cost one test
     * of an integer.
     *
     * The watch is a subscription of the consumer, not a state of the
     * simulation: the snapshots do not save it and a rewind keeps it. A model
     * freed is unwatched; a simulation built again must be watched again
     * (@c unwatch_all()).
     *
     * @return @c simulation_errc::watch_model_error if the model does not
     * exist or can not tell its changes.
     */
    status watch(model_id id) noexcept;
    void   unwatch(model_id id) noexcept;
    void   unwatch_all() noexcept;
    bool   is_watched(model_id id) const noexcept;

    /// The events of the watched models since the last @c
    /// clear_watched_events(), in the order of the steps. Read and clear them
    /// between two steps, from the thread of the simulation.
    std::span<const watched_event> watched_events() const noexcept
    {
        return std::span(m_watched_events.data(), m_watched_events.size());
    }

    void clear_watched_events() noexcept { m_watched_events.clear(); }

    void deallocate(model_id id) noexcept;

    template<typename Dynamics>
    void do_deallocate(Dynamics& dyn) noexcept;

    bool can_connect(int number) const noexcept;

    status connect(model&       src,
                   int          port_src,
                   const model& dst,
                   int          port_dst) noexcept;

    bool can_connect(const model& src,
                     int          port_src,
                     const model& dst,
                     int          port_dst) const noexcept;
    /// Removes a connection from @a src to @a dst. For a destination of a sum
    /// port, the source leaves the sum for all its destinations: its last
    /// message no longer counts from the next sum.
    void disconnect(model& src,
                    int    port_src,
                    model& dst,
                    int    port_dst) noexcept;

    status connect(output_port& port, model_id dst, int port_dst) noexcept;
    status connect(output_port_id& port, model_id dst, int port_dst) noexcept;
    status connect(output_port_id& port, const node& n) noexcept;
    status connect_node(output_port& port, const node& n) noexcept;

    /// Allocates a sum port of @a sources sources, connected by
    /// @c connect_sum(), and without destination. Its destinations receive one
    /// message by step: the sum of the last messages of the sources, as a
    /// third order QSS polynomial (value, slope, derivative).
    ///
    /// @return The identifier of the sum port.
    expected<u32> alloc_sum_port(u32 sources) noexcept;

    /// Adds the input port @a port_dst of @a dst to the destinations of the
    /// sum port @a sum. The destinations of a sum port are added before the
    /// allocation of the next sum port.
    status add_sum_destination(u32          sum,
                               const model& dst,
                               int          port_dst) noexcept;

    /// A sum port of @a sources sources with the destination @a port_dst of
    /// @a dst.
    expected<u32> alloc_sum_port(const model& dst,
                                 int          port_dst,
                                 u32          sources) noexcept;

    /// Connects the output port @a port_src of @a src as the source number
    /// @a source of the sum port @a sum, after its first destination.
    status connect_sum(model& src, int port_src, u32 sum, u32 source) noexcept;

    /// Adds a source to the sum port @a sum, the last allocated one, and
    /// connects the output port @a port_src of @a src to it. The new source
    /// counts for zero until its first message.
    status add_sum_source(model& src, int port_src, u32 sum) noexcept;

    /// Calls @a fn with `(model&, port, args...)` for each destination of the
    /// output port @a port: every destination of a sum port for its nodes.
    template<typename Function, typename... Args>
    void for_each(const output_port_id& port,
                  Function&&            fn,
                  Args&&... args) const noexcept
    {
        for_each_node(port, [&](const node& elem) noexcept {
            if (elem.sum == node::no_sum) {
                if (auto* mdl = models.try_to_get(elem.model))
                    std::invoke(fn, *mdl, elem.port_index, args...);
                return;
            }

            const auto& sp = sum_ports[sum_inputs[elem.sum].port];
            for (const auto& d :
                 std::span(sum_destinations.data() + sp.first_destination,
                           sp.destinations))
                if (auto* mdl = models.try_to_get(d.mdl))
                    std::invoke(fn, *mdl, static_cast<int>(d.port), args...);
        });
    }

    /// Calls @a fn with each @c node of the output port @a port, the nodes of
    /// the sum ports included.
    template<typename Function>
    void for_each_node(const output_port_id& port, Function&& fn) const noexcept
    {
        if (auto* y = output_ports.try_to_get(port)) {
            for (const auto& elem : y->connections)
                fn(elem);

            for (const auto* block = nodes.try_to_get(y->next); block;
                 block             = nodes.try_to_get(block->next))
                for (const auto& elem : block->nodes)
                    fn(elem);
        }
    }

    template<typename DynamicsSrc, typename DynamicsDst>
    status connect_dynamics(DynamicsSrc& src,
                            int          port_src,
                            DynamicsDst& dst,
                            int          port_dst) noexcept;

    /// Resamples the raw samples of each observer: the outputs wait for
    /// @c drain_observations().
    void tick_resamplers() noexcept
    {
        tick_resamplers(t.load(std::memory_order_acquire));
    }

    /// With @c now equal to infinity, the resamplers finalize their series.
    void tick_resamplers(const time now) noexcept
    {
        auto& resamplers = observers.get<resampler>();

        for (auto& obs : observers) {
            const auto obs_id  = observers.get_id(obs);
            const auto obs_idx = get_index(obs_id);

            resamplers[obs_idx].tick(obs, now);
        }
    }

    /// For each observer in the vector transfert data
    void tick_resamplers(std::span<const observer_id> v) noexcept
    {
        tick_resamplers(v, t.load(std::memory_order_acquire));
    }

    void tick_resamplers(std::span<const observer_id> v,
                         const time                   now) noexcept
    {
        auto& resamplers = observers.get<resampler>();

        for (const auto obs_id : v) {
            if (auto* obs = observers.try_to_get(obs_id)) {
                const auto obs_idx = get_index(obs_id);

                resamplers[obs_idx].tick(*obs, now);
            }
        }
    }

    /// Gives the outputs of the resamplers to @c fn(const observation_batch&)
    /// (returns a status), then forgets them. The outputs are forgotten even
    /// if @c fn fails, so that the memory does not grow: the first error is
    /// returned.
    template<typename Fn>
    status drain_observations(Fn&& fn) noexcept
    {
        status ret = success();

        for (auto& obs : observers)
            drain_observation(observers.get_id(obs), obs, fn, ret);

        return ret;
    }

    template<typename Fn>
    status drain_observations(std::span<const observer_id> v, Fn&& fn) noexcept
    {
        status ret = success();

        for (const auto obs_id : v)
            if (auto* obs = observers.try_to_get(obs_id))
                drain_observation(obs_id, *obs, fn, ret);

        return ret;
    }

    /** The date of the next step: the current date for the models with a
     * null time advance, infinity when nothing is scheduled. */
    time next_time() const noexcept;

private:
    void wake_up(model& mdl, time t) noexcept;

    bool   is_watched_index(u32 index) const noexcept;
    status push_watched_event(model_id id, i32 port, real value) noexcept;
    status make_watched_lambda(model& mdl) noexcept;

    // One bit by index of model. The count makes the test free when no model
    // is watched.
    vector<u64>           m_watched;
    u32                   m_watched_count = 0;
    vector<watched_event> m_watched_events;

    template<typename Fn>
    void drain_observation(const observer_id obs_id,
                           const observer&   obs,
                           Fn&               fn,
                           status&           ret) noexcept
    {
        auto& r = observers.get<resampler>(obs_id);

        if (r.raw_output().empty() and r.output().empty())
            return;

        auto st = fn(observation_batch{ .id      = obs_id,
                                        .obs     = obs,
                                        .sampler = r,
                                        .raws    = r.raw_output(),
                                        .points  = r.output() });

        if (st.has_error() and ret.has_value())
            ret = st;

        r.clear_outputs();
    }

public:
    /** Call the initialize member function for each model of the
     * simulation an prepare the simulation class to call the `run`
     * function. */
    status initialize() noexcept;

    status run() noexcept;

    template<typename Dynamics>
    status make_initialize(model& mdl, Dynamics& dyn, time t) noexcept;

    status make_initialize(model& mdl, time t) noexcept;

    /** Reads the points of a table in the source @a content, only once by
     * initialization for all the models with the same source and the same
     * number of @a points.
     * Errors: @c simulation_errc::table_content_error without two points,
     * with a value not finite, abscissas not strictly increasing or a random
     * source. */
    expected<lookup_table_id> load_table(i64 content, i32 points) noexcept;

    /// The lambda of the model @a id: its type is read from @a id, not from
    /// @a mdl.
    status make_lambda(model& mdl, model_id id) noexcept;

    template<typename Dynamics>
    status make_transition(model& mdl, Dynamics& dyn, time t) noexcept;

    status make_transition(model& mdl, time t) noexcept;
    status make_transition(model& mdl, dynamics_type type, time t) noexcept;

    template<typename Dynamics>
    status make_finalize(Dynamics& dyn, observer* obs, time t) noexcept;

    bool current_time_expired() const noexcept { return limits.expired(t); }

    /** Finalize and cleanup simulation objects.
     *
     * Clean:
     * - the scheduller nodes
     * - all input/output remaining messages
     * - call the observers' callback to finalize observation
     *
     * This function must be call at the end of the simulation.
     */
    status finalize() noexcept;
};

/// The maximum number of levels of embedded simulations: a simulation of depth
/// @c embedded_simulation_max_depth can not contain embedded simulations (the
/// root simulation has the depth 0). The binary dump refuses deeper
/// simulations.
inline constexpr int embedded_simulation_max_depth = 4;

/** The @c embedded_simulation class stores a @c simulation (models,
 * connections, observers, etc.) that serves as its initial project. It also
 * stores a set of @c simulation instances with different parameters to carry
 * out an experimental design. */
struct embedded_simulation {
    simulation sim; /** original project file */

    enum class sub_id : u32;

    struct embedded_model_observation {
        vector<resampled_sample> values; /*<! Raw output simulation. */

        /// The integral of the raw samples from @c start to @c last_t: the
        /// observation is called before the transition, a sample is the value
        /// since the previous one. The resampled @c values start at the first
        /// sample and lose the beginning.
        real integral = zero;
        time start    = time_domain::zero;
        time last_t   = time_domain::zero;

        /// False when all the criteria of the model are @c time_mean: the
        /// resampled @c values are not kept, the integral is enough.
        bool keep_values = true;

        /// Forgets the observations of a sub-simulation which starts at @a t.
        void reset(const time t) noexcept;

        void integrate(std::span<const raw_sample> raws) noexcept;

        /// @return NaN without observation.
        real compute_result(const criteria_type type) const noexcept;
    };

    using simulation_parameters  = vector<real>;
    using simulation_observation = table<model_id, embedded_model_observation>;

    using embedded_simulation_type = id_data_array<
      void,
      sub_id,
      allocator<new_delete_memory_resource>,
      simulation,
      simulation_observation>;

    /** Used to store a values receives from the @c x input port
     * vectors. */
    struct input_parameter {
        model_id            mdl_id;
        vector<real>        values;
        std::optional<real> value; //!< if receives from delta_ext.
    };

    /** The @c run_type parameter defines the number of embedded
     * simulation objects. If @c run_type equals  complete  then sims
     * size can be equals to 1. */
    embedded_simulation_type embedded_sims;

    /** Number of @c input_parameters correspond to the number of
     * factors in the simulation-component. */
    vector<input_parameter> input_parameters;

    /// The sub-simulations of a scenario: the sub-simulation k is the
    /// replication k % replications of the scenario k / replications. The
    /// replication r of all the scenarios uses the same seed, derived from
    /// @c seed[0] and r: the scenarios are compared on common random numbers.
    u32 replications = 1u;

    /// The results of a scenario in the last decision, the mean and the
    /// empirical standard deviation over its replications of each selection
    /// (in the order of the selections) and of the objective. The objective
    /// of a weighted sum is the score to maximize (a criteria to minimize
    /// counts negatively), otherwise it is the primary selection.
    struct scenario_result {
        sub_id       first; //!< The first replication of the scenario.
        vector<real> means;
        vector<real> stddevs;
        real         objective_mean   = zero;
        real         objective_stddev = zero;
    };

    /// Derived data of the last decision, not saved in the snapshots.
    vector<scenario_result> results;
    sz                      best_scenario = 0u;

    /// The values of the factors sent to each scenario in the last decision,
    /// one row by scenario in the order of the @c factors. Not saved in the
    /// snapshots.
    vector<real> scenario_factors;

    /// Measures of the work of the wrapper, wall clock in nanoseconds, not
    /// saved in the snapshots. A transition is an imminent model of a step
    /// of a sub-simulation.
    struct statistics {
        u64 decisions   = 0u; //!< Evaluations of the objective.
        u64 steps       = 0u; //!< Steps of the sub-simulations.
        u64 transitions = 0u; //!< Internal transitions.
        u64 alloc_ns    = 0u; //!< Copies of the sub-simulations.
        u64 reset_ns    = 0u; //!< Parameters copy and initialization.
        u64 run_ns      = 0u; //!< Runs of the sub-simulations.
        u64 eval_ns     = 0u; //!< Criteria, objective and outputs.

        /// A decision: the resets and the runs since the previous one, then
        /// its evaluation.
        u64    decision_max_ns = 0u;
        double decision_sq_ns  = 0.0; //!< Sum of the squared durations.
        u64    decision_mark   = 0u;  //!< reset + run + eval at the last one.
    } stats;

    std::array<u64, 6> seed = {
        0x1357209348203948u, ///! user defined value
        0u,                  ///! ID: from root simulator
        0u,                  ///! Counter in steam: 0 a startup
        0u,                  ///! position in buffer: 0 at startup
        0u,                  ///! buffer[0]
        0u                   ///! buffer[1]
    };

    simulation_factor    factors;
    simulation_selection selections;
    objective_function   objective;
};

/////////////////////////////////////////////////////////////////////////////
//
// Some template type-trait to detect function and attribute in
// DEVS model.
//
/////////////////////////////////////////////////////////////////////////////

/// A dynamics without output port that tells the changes of its state to the
/// watchers (see @c simulation::watch()).
template<typename T>
concept has_watched_value_function = requires(const T t) {
    { t.watched_value() } -> std::same_as<real>;
};

template<typename T>
concept has_lambda_function = requires(T t, simulation& sim) {
    { t.lambda(sim) } -> std::same_as<status>;
};

template<typename T>
concept has_transition_function = requires(T           t,
                                           simulation& sim,
                                           time        s,
                                           time        e,
                                           time        r) {
    { t.transition(sim, s, e, r) } -> std::same_as<status>;
};

template<typename T>
concept has_observation_function = requires(T t, time s, time e) {
    { t.observation(s, e) } -> std::same_as<raw_sample>;
};

template<typename T>
concept has_initialize_function = requires(T t, simulation& sim) {
    { t.initialize(sim) } -> std::same_as<status>;
};

template<typename T>
concept has_finalize_function = requires(T t, simulation& sim) {
    { t.finalize(sim) } -> std::same_as<status>;
};

template<typename T>
concept has_input_port = requires(T t) {
    { t.x };
};

template<typename T>
concept has_output_port = requires(T t) {
    { t.y };
};

constexpr raw_sample qss_observation(real X, real u, time t, time e) noexcept
{
    const auto er = time_domain::to_real(e);

    return { t, X + u * er };
}

constexpr raw_sample qss_observation(real X,
                                     real u,
                                     real mu,
                                     time t,
                                     time e) noexcept
{
    const auto er = time_domain::to_real(e);

    return { t, X + u * er + mu * er * er / two, u + mu * er, mu };
}

constexpr raw_sample qss_observation(real X,
                                     real u,
                                     real mu,
                                     real pu,
                                     time t,
                                     time e) noexcept
{
    const auto er = time_domain::to_real(e);

    return { t, X + u * er + (mu * er * er) / two + (pu * er * er * er) / three,
             u + mu * er + pu * er * er, mu + two * pu * er };
}

template<std::size_t QssLevel>
constexpr void update([[maybe_unused]] std::span<real, QssLevel> values,
                      [[maybe_unused]] time                      e) noexcept
{
    if constexpr (QssLevel == 2) {
        values[0] += values[1] * time_domain::to_real(e);
    }

    if constexpr (QssLevel == 3) {
        const auto er = time_domain::to_real(e);

        values[0] += values[1] * er + values[2] * er * er;
        values[1] += two * values[2] * er;
    }
}

template<std::size_t QssLevel>
constexpr void update(std::span<real, QssLevel> values,
                      std::span<const real, 3>  msg) noexcept
{
    values[0] = msg[0];

    if constexpr (QssLevel >= 2) {
        values[1] = msg[1];
    }

    if constexpr (QssLevel == 3) {
        values[2] = msg[2];
    }
}

/// @return The first strictly positive date where @c value_0 + @c value_1 * t
/// reaches @a threshold or infinity.
inline time compute_wake_up(real threshold, real value_0, real value_1) noexcept
{
    if (value_1 == zero)
        return time_domain::infinity;

    const auto d = (threshold - value_0) / value_1;

    return d > zero ? time_domain::from_real_upward(d) : time_domain::infinity;
}

/// @return The first strictly positive date where @c value_0 + @c value_1 * t
/// + @c value_2 * t * t reaches @a threshold or infinity.
inline time compute_wake_up(real threshold,
                            real value_0,
                            real value_1,
                            real value_2) noexcept
{
    if (value_2 == zero)
        return compute_wake_up(threshold, value_0, value_1);

    const auto a = value_2;
    const auto b = value_1;
    const auto c = value_0 - threshold;
    const auto d = b * b - four * a * c;

    if (d < zero)
        return time_domain::infinity;

    const auto sqrt_d = std::sqrt(d);
    const auto x1     = (-b + sqrt_d) / (two * a);
    const auto x2     = (-b - sqrt_d) / (two * a);

    auto ret = std::numeric_limits<real>::infinity();
    if (x1 > zero)
        ret = x1;
    if (x2 > zero and x2 < ret)
        ret = x2;

    return time_domain::from_real_upward(ret);
}

/// @return The smallest strictly positive root of @c c0 + @c c1 * t + @c c2 *
/// t * t or infinity. A null constant term is divided out: the root 0 is never
/// found again with a rounding error.
inline real first_positive_root(real c0, real c1, real c2) noexcept
{
    constexpr auto inf = std::numeric_limits<real>::infinity();

    const auto linear = [](const real a, const real b) noexcept -> real {
        const auto root = -a / b;
        return b != zero and root > zero ? root : inf;
    };

    if (c0 == zero)
        return linear(c1, c2);

    if (c2 == zero)
        return linear(c0, c1);

    const auto delta = c1 * c1 - four * c2 * c0;
    if (delta < zero)
        return inf;

    // The two terms of the sum have the same sign: no cancellation.
    const auto sum = -(c1 + std::copysign(std::sqrt(delta), c1)) / two;
    const auto r0  = sum / c2;
    const auto r1  = c0 / sum;

    return std::min(r0 > zero ? r0 : inf, r1 > zero ? r1 : inf);
}

/// @return The smallest strictly positive root of @c c0 + @c c1 * t + @c c2 *
/// t * t + @c c3 * t * t * t or infinity.
inline real first_positive_root(real c0, real c1, real c2, real c3) noexcept
{
    constexpr auto inf = std::numeric_limits<real>::infinity();

    if (c3 == zero)
        return first_positive_root(c0, c1, c2);

    if (c0 == zero)
        return first_positive_root(c1, c2, c3);

    const auto value = [&](const real t) noexcept -> real {
        return c0 + t * (c1 + t * (c2 + t * c3));
    };

    // The cubic is monotone between two extrema: an interval where its sign
    // changes holds exactly one root, that the bisection never leaves.
    const auto refine = [&](real low, real high) noexcept -> real {
        auto t = (low + high) / two;

        for (int i = 0; i != 200 and low < t and t < high; ++i) {
            const auto v = value(t);
            if (v == zero)
                return t;

            ((v > zero) == (c0 > zero) ? low : high) = t;

            const auto newton = t - v / (c1 + t * (two * c2 + t * three * c3));
            const auto next   = low < newton and newton < high
                                  ? newton
                                  : (low + high) / two;

            if (next == t)
                return t;
            t = next;
        }

        return high;
    };

    const auto first = first_positive_root(c1, two * c2, three * c3);
    auto       low   = zero;

    for (auto high = first; high < inf;) {
        const auto v = value(high);
        if (v == zero)
            return high;
        if ((v > zero) != (c0 > zero))
            return refine(low, high);

        // The second extremum, if any, is the other root of the derivative:
        // the sum of the roots is -2 c2 / (3 c3).
        low               = high;
        const auto second = -two * c2 / (three * c3) - first;
        high              = high == first and second > first ? second : inf;
    }

    // After the last extremum, only the sign of c3 decides.
    if ((c3 > zero) == (c0 > zero))
        return inf;

    auto high = low > zero ? two * low : one;
    while ((value(high) > zero) == (c0 > zero)) {
        low = high;
        high *= two;
        if (not std::isfinite(high))
            return inf;
    }

    return refine(low, high);
}

/// The bag of the port in this step. The messages are sorted by their values
/// (the total order of IEEE 754 on @c message[0], then @c message[1] and @c
/// message[2]): a transition never depends on the order of the emitters or of
/// the connections.
inline constexpr auto get_message(simulation&       sim,
                                  const input_port& port) noexcept
  -> std::span<message>;

/// Get a message from the list of messages according to the QSS level.
/// If the lists is @c empty(), this function returns a message with
/// zero values, if the list contains one value, is returns it finally,
/// if the list contains more messages, the message with the maximum
/// value, slope and derivative is returned.
template<size_t QssLevel>
inline auto get_qss_message(std::span<const message> msgs) noexcept
  -> const message&;

/// Get the minimum value (@c message[0]) from the list of messages. If
/// the list is empty, this function returns zero.
constexpr inline auto get_min_message(std::span<const message> msgs) noexcept
  -> real;

/// True if one message of the list is not null (@c message[0]): a logical
/// value which does not depend on the order of the messages in the bag.
inline bool have_true_message(std::span<const message> msgs) noexcept
{
    return std::ranges::any_of(
      msgs, [](const message& msg) noexcept { return not is_zero(msg[0]); });
}

inline status send_message(simulation&    sim,
                           output_port_id output_port,
                           real           r1,
                           real           r2 = 0.0,
                           real           r3 = 0.0) noexcept;

/*****************************************************************************
 *
 * Qss1 part
 *
 ****************************************************************************/

template<std::size_t QssLevel>
struct abstract_integrator;

template<>
struct abstract_integrator<1> {
    input_port     x[2] = {};
    output_port_id y[1] = {};
    static constexpr port_type x_types[] = { port_type::qss,
                                             port_type::scalar };

    real dQ;
    real X;
    real q;
    real u;
    time sigma;

    enum port_name : u8 { port_x_dot, port_reset };

    abstract_integrator() = default;

    abstract_integrator(const abstract_integrator& other) noexcept
      : dQ(other.dQ)
      , X(other.X)
      , q(other.q)
      , u(other.u)
      , sigma(other.sigma)
    {}

    /** @c X and @c dQ are initialized from @c parameters. */
    status initialize(simulation& /*sim*/) noexcept
    {
        if (!std::isfinite(X))
            return make_error(simulation_errc::abstract_integrator_x_error);

        if (!(std::isfinite(dQ) && dQ > zero))
            return make_error(simulation_errc::abstract_integrator_dq_error);

        q = X;
        u = zero;

        sigma = time_domain::zero;

        return success();
    }

    status external(const time e, const message& msg) noexcept
    {
        X += time_domain::to_real(e) * u;
        u = msg[0];

        if (not time_domain::is_zero(sigma)) {
            if (is_zero(u))
                sigma = time_domain::infinity;
            else if (u > zero)
                sigma = time_domain::from_real_upward((q + dQ - X) / u);
            else
                sigma = time_domain::from_real_upward((q - dQ - X) / u);
        }

        return success();
    }

    status reset(const time /*e*/, const message& msg) noexcept
    {
        X     = msg[0];
        q     = X;
        sigma = time_domain::zero;

        return success();
    }

    status internal() noexcept
    {
        X += time_domain::to_real(sigma) * u;
        q     = X;
        sigma = is_zero(u) ? time_domain::infinity
                           : time_domain::from_real_upward(dQ / std::abs(u));

        return success();
    }

    status transition(simulation& sim, time /*t*/, time e, time r) noexcept
    {
        const auto lst_x_dot      = get_message(sim, x[port_x_dot]);
        const auto lst_reset      = get_message(sim, x[port_reset]);
        const auto have_x_dot_msg = not lst_x_dot.empty();
        const auto have_reset_msg = not lst_reset.empty();
        const auto have_msg       = have_x_dot_msg or have_reset_msg;

        if (not have_msg)
            return internal();

        // The reset forces the state but the derivatives go on: they are only
        // sent again when the upstream models change.
        if (have_reset_msg) {
            irt_check(reset(e, get_qss_message<1>(lst_reset)));
            return have_x_dot_msg ? external(time_domain::zero,
                                             get_qss_message<1>(lst_x_dot))
                                  : success();
        }

        // A message at the date of the internal event: the internal transition
        // goes first, as the confluent transition of Parallel DEVS.
        if (time_domain::is_zero(r)) {
            irt_check(internal());
            e = time_domain::zero;
        }

        if (have_x_dot_msg)
            return external(e, get_qss_message<1>(lst_x_dot));

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        return send_message(sim, y[0], X + u * time_domain::to_real(sigma));
    }

    raw_sample observation(time t, time e) const noexcept
    {
        return qss_observation(X, u, t, e);
    }
};

/*****************************************************************************
 *
 * Qss2 part
 *
 ****************************************************************************/

template<>
struct abstract_integrator<2> {
    input_port     x[2] = {};
    output_port_id y[1] = {};
    static constexpr port_type x_types[] = { port_type::qss,
                                             port_type::scalar };

    real dQ;
    real X;
    real u;
    real mu;
    real q;
    real mq;
    time sigma;

    enum port_name : u8 { port_x_dot, port_reset };

    abstract_integrator() = default;

    abstract_integrator(const abstract_integrator& other) noexcept
      : dQ(other.dQ)
      , X(other.X)
      , u(other.u)
      , mu(other.mu)
      , q(other.q)
      , mq(other.mq)
      , sigma(other.sigma)
    {}

    /** @c X and @c dQ are initialized from @c parameters. */
    status initialize(simulation& /*sim*/) noexcept
    {
        if (!std::isfinite(X))
            return make_error(simulation_errc::abstract_integrator_x_error);

        if (!(std::isfinite(dQ) && dQ > zero))
            return make_error(simulation_errc::abstract_integrator_dq_error);

        u  = zero;
        mu = zero;
        q  = X;
        mq = zero;

        sigma = time_domain::zero;

        return success();
    }

    status external(const time e, const message& msg) noexcept
    {
        const auto er = time_domain::to_real(e);

        X += (u * er) + (mu / two) * (er * er);
        u  = msg[0];
        mu = msg[1];

        if (not time_domain::is_zero(sigma)) {
            q            = q + mq * er;
            const real a = mu / two;
            const real b = u - mq;
            auto       c = X - q + dQ;

            auto sig = std::numeric_limits<real>::infinity();

            if (is_zero(a)) {
                if (not is_zero(b)) {
                    auto s = -c / b;
                    if (s > zero)
                        sig = s;

                    c = X - q - dQ;
                    s = -c / b;
                    if ((s > zero) && (s < sig))
                        sig = s;
                }
            } else {
                auto sq = std::sqrt(b * b - four * a * c);

                auto s = (-b + sq) / two / a;
                if (s > zero)
                    sig = s;

                s = (-b - sq) / two / a;
                if ((s > zero) && (s < sig))
                    sig = s;

                c  = X - q - dQ;
                sq = std::sqrt(b * b - four * a * c);

                s = (-b + sq) / two / a;
                if ((s > zero) && (s < sig))
                    sig = s;

                s = (-b - sq) / two / a;
                if ((s > zero) && (s < sig))
                    sig = s;
            }

            sigma = time_domain::from_real_upward(sig);

            if (((X - q) > dQ) || ((q - X) > dQ))
                sigma = time_domain::zero;
        }

        return success();
    }

    status internal() noexcept
    {
        const auto sr = time_domain::to_real(sigma);

        X += u * sr + mu / two * sr * sr;
        q = X;
        u += mu * sr;
        mq = u;

        sigma = is_zero(mu) ? time_domain::infinity
                            : time_domain::from_real_upward(
                                std::sqrt(two * dQ / std::abs(mu)));

        return success();
    }

    status reset(const time e, const message& msg) noexcept
    {
        u += mu * time_domain::to_real(e);

        X     = msg[0];
        q     = X;
        mq    = u;
        sigma = time_domain::zero;

        return success();
    }

    status transition(simulation& sim, time /*t*/, time e, time r) noexcept
    {
        const auto lst_x_dot      = get_message(sim, x[port_x_dot]);
        const auto lst_reset      = get_message(sim, x[port_reset]);
        const auto have_x_dot_msg = not lst_x_dot.empty();
        const auto have_reset_msg = not lst_reset.empty();
        const auto have_msg       = have_x_dot_msg or have_reset_msg;

        if (not have_msg)
            return internal();

        // The reset forces the state but the derivatives go on: they are only
        // sent again when the upstream models change.
        if (have_reset_msg) {
            irt_check(reset(e, get_qss_message<2>(lst_reset)));
            return have_x_dot_msg ? external(time_domain::zero,
                                             get_qss_message<2>(lst_x_dot))
                                  : success();
        }

        // A message at the date of the internal event: the internal transition
        // goes first, as the confluent transition of Parallel DEVS.
        if (time_domain::is_zero(r)) {
            irt_check(internal());
            e = time_domain::zero;
        }

        if (have_x_dot_msg)
            return external(e, get_qss_message<2>(lst_x_dot));

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        const auto sr = time_domain::to_real(sigma);

        return send_message(sim, y[0], X + u * sr + mu * sr * sr / two,
                            u + mu * sr);
    }

    raw_sample observation(time t, time e) const noexcept
    {
        return qss_observation(X, u, mu, t, e);
    }
};

template<>
struct abstract_integrator<3> {
    input_port     x[2] = {};
    output_port_id y[1] = {};
    static constexpr port_type x_types[] = { port_type::qss,
                                             port_type::scalar };

    real dQ;
    real X;
    real u;
    real mu;
    real pu;
    real q;
    real mq;
    real pq;
    time sigma;

    enum port_name : u8 { port_x_dot, port_reset };

    abstract_integrator() = default;

    abstract_integrator(const abstract_integrator& other) noexcept
      : dQ(other.dQ)
      , X(other.X)
      , u(other.u)
      , mu(other.mu)
      , pu(other.pu)
      , q(other.q)
      , mq(other.mq)
      , pq(other.pq)
      , sigma(other.sigma)
    {}

    /** @c X and @c dQ are initialized from @c parameters. */
    status initialize(simulation& /*sim*/) noexcept
    {
        if (!std::isfinite(X))
            return make_error(simulation_errc::abstract_integrator_x_error);

        if (!(std::isfinite(dQ) && dQ > zero))
            return make_error(simulation_errc::abstract_integrator_dq_error);

        u     = zero;
        mu    = zero;
        pu    = zero;
        q     = X;
        mq    = zero;
        pq    = zero;
        sigma = time_domain::zero;

        return success();
    }

    status external(const time e, const message& msg) noexcept
    {
        constexpr real pi_div_3 = 1.0471975511965976;
        constexpr real inf      = std::numeric_limits<real>::infinity();
        const auto     er       = time_domain::to_real(e);
        const auto     e_2      = er * er;
        const auto     e_3      = e_2 * er;

        X += u * er + (mu * e_2) / two + (pu * e_3) / three;
        u  = msg[0];
        mu = msg[1];
        pu = msg[2];

        if (not time_domain::is_zero(sigma)) {
            q += mq * er + pq * e_2;
            mq += two * pq * er;
            auto a = mu / two - pq;
            auto b = u - mq;
            auto c = X - q - dQ;
            auto sig = inf;

            if (not is_zero(pu)) {
                a       = three * a / pu;
                b       = three * b / pu;
                c       = three * c / pu;
                auto s  = zero;
                auto v  = b - a * a / three;
                auto w  = c - b * a / three + two * a * a * a / real(27);
                auto i1 = -w / two;
                auto i2 = i1 * i1 + v * v * v / real(27);

                if (i2 > zero) {
                    i2     = std::sqrt(i2);
                    const auto A = std::cbrt(i1 + i2);
                    const auto B = std::cbrt(i1 - i2);


                    s = A + B - a / three;
                    if (s < zero)
                        s = inf;
                } else if (is_zero(i2)) {
                    const auto A = std::cbrt(i1);
                    auto x1 = two * A - a / three;
                    auto x2 = -(A + a / three);
                    if (x1 < zero) {
                        if (x2 < zero) {
                            s = inf;
                        } else {
                            s = x2;
                        }
                    } else if (x2 < zero)
                        s = x1;
                    else if (x1 < x2)
                        s = x1;
                    else
                        s = x2;
                } else {
                    auto arg = w * std::sqrt(real(27) / (-v)) / (two * v);
                    arg      = std::acos(arg) / three;
                    auto y1  = two * std::sqrt(-v / three);
                    auto y2  = -y1 * std::cos(pi_div_3 - arg) - a / three;
                    auto y3  = -y1 * std::cos(pi_div_3 + arg) - a / three;
                    y1       = y1 * std::cos(arg) - a / three;
                    if (y1 < zero)
                        s = inf;
                    else if (y3 < zero)
                        s = y1;
                    else if (y2 < zero)
                        s = y3;
                    else
                        s = y2;
                }
                c += real(6) * dQ / pu;
                w  = c - b * a / three + two * a * a * a / real(27);
                i1 = -w / two;
                i2 = i1 * i1 + v * v * v / real(27);
                if (i2 > zero) {
                    i2     = std::sqrt(i2);
                    const auto A = std::cbrt(i1 + i2);
                    const auto B = std::cbrt(i1 - i2);
                    sig          = A + B - a / three;

                    if (s < sig || sig < zero)
                        sig = s;
                } else if (is_zero(i2)) {
                    const auto A = std::cbrt(i1);
                    auto x1 = two * A - a / three;
                    auto x2 = -(A + a / three);
                    if (x1 < zero) {
                        if (x2 < zero)
                            sig = inf;
                        else
                            sig = x2;
                    } else if (x2 < zero)
                        sig = x1;
                    else if (x1 < x2)
                        sig = x1;
                    else
                        sig = x2;

                    if (s < sig)
                        sig = s;
                } else {
                    auto arg = w * std::sqrt(real(27) / (-v)) / (two * v);
                    arg      = std::acos(arg) / three;
                    auto y1  = two * std::sqrt(-v / three);
                    auto y2  = -y1 * std::cos(pi_div_3 - arg) - a / three;
                    auto y3  = -y1 * std::cos(pi_div_3 + arg) - a / three;
                    y1       = y1 * std::cos(arg) - a / three;
                    if (y1 < zero)
                        sig = inf;
                    else if (y3 < zero)
                        sig = y1;
                    else if (y2 < zero)
                        sig = y3;
                    else
                        sig = y2;

                    if (s < sig)
                        sig = s;
                }
            } else {
                auto s = zero;

                if (not is_zero(a)) {
                    auto x1 = b * b - four * a * c;
                    if (x1 < zero) {
                        s = inf;
                    } else {
                        x1      = std::sqrt(x1);
                        auto x2 = (-b - x1) / two / a;
                        x1      = (-b + x1) / two / a;
                        if (x1 < zero) {
                            if (x2 < zero)
                                s = inf;
                            else
                                s = x2;
                        } else if (x2 < zero)
                            s = x1;
                        else if (x1 < x2)
                            s = x1;
                        else
                            s = x2;
                    }

                    c  = c + two * dQ;
                    x1 = b * b - four * a * c;
                    if (x1 < zero) {
                        sig = inf;
                    } else {
                        x1      = std::sqrt(x1);
                        auto x2 = (-b - x1) / two / a;
                        x1      = (-b + x1) / two / a;
                        if (x1 < zero) {
                            if (x2 < zero)
                                sig = inf;
                            else
                                sig = x2;
                        } else if (x2 < zero)
                            sig = x1;
                        else if (x1 < x2)
                            sig = x1;
                        else
                            sig = x2;
                    }

                    if (s < sig)
                        sig = s;
                } else {
                    if (not is_zero(b)) {
                        auto x1 = -c / b;
                        auto x2 = x1 - two * dQ / b;
                        if (x1 < zero)
                            x1 = inf;
                        if (x2 < zero)
                            x2 = inf;
                        if (x1 < x2)
                            sig = x1;
                        else
                            sig = x2;
                    }
                }
            }

            sigma = time_domain::from_real_upward(sig);

            if ((std::abs(X - q)) > dQ)
                sigma = time_domain::zero;
        }

        return success();
    }

    status internal() noexcept
    {
        const auto sr      = time_domain::to_real(sigma);
        const auto sigma_2 = sr * sr;
        const auto sigma_3 = sigma_2 * sr;

        X += u * sr + (mu * sigma_2) / two + (pu * sigma_3) / three;
        q = X;
        u += mu * sr + pu * sigma_2;
        mq = u;
        mu += two * pu * sr;
        pq = mu / two;

        sigma = is_zero(pu) ? time_domain::infinity
                            : time_domain::from_real_upward(
                                std::cbrt(std::abs(three * dQ / pu)));

        return success();
    }

    status reset(const time e, const message& msg) noexcept
    {
        const auto er = time_domain::to_real(e);

        u += mu * er + pu * er * er;
        mu += two * pu * er;

        X     = msg[0];
        q     = X;
        mq    = u;
        pq    = mu / two;
        sigma = time_domain::zero;

        return success();
    }

    status transition(simulation& sim, time /*t*/, time e, time r) noexcept
    {
        const auto lst_x_dot      = get_message(sim, x[port_x_dot]);
        const auto lst_reset      = get_message(sim, x[port_reset]);
        const auto have_x_dot_msg = not lst_x_dot.empty();
        const auto have_reset_msg = not lst_reset.empty();
        const auto have_msg       = have_x_dot_msg or have_reset_msg;

        if (not have_msg)
            return internal();

        // The reset forces the state but the derivatives go on: they are only
        // sent again when the upstream models change.
        if (have_reset_msg) {
            irt_check(reset(e, get_qss_message<3>(lst_reset)));
            return have_x_dot_msg ? external(time_domain::zero,
                                             get_qss_message<3>(lst_x_dot))
                                  : success();
        }

        // A message at the date of the internal event: the internal transition
        // goes first, as the confluent transition of Parallel DEVS.
        if (time_domain::is_zero(r)) {
            irt_check(internal());
            e = time_domain::zero;
        }

        if (have_x_dot_msg)
            return external(e, get_qss_message<3>(lst_x_dot));
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        const auto sr      = time_domain::to_real(sigma);
        const auto sigma_2 = sr * sr;
        const auto sigma_3 = sigma_2 * sr;

        return send_message(
          sim, y[0], X + u * sr + (mu * sigma_2) / two + (pu * sigma_3) / three,
          u + mu * sr + pu * sigma_2, mu / two + pu * sr);
    }

    raw_sample observation(time t, time e) const noexcept
    {
        return qss_observation(X, u, mu, pu, t, e);
    }
};

using qss1_integrator = abstract_integrator<1>;
using qss2_integrator = abstract_integrator<2>;
using qss3_integrator = abstract_integrator<3>;

/** An integrator whose state stays in [lower, upper]. The state stops at the
 * exact date of the bound and leaves it as soon as the derivative points
 * inside: unlike an integrator followed by a saturation, nothing accumulates
 * outside of the bounds. A bound can be infinite.
 *
 * At a bound, the output is constant. Between the bounds, it is the one of the
 * @c abstract_integrator: with QSS2 and QSS3 its trajectory is at most at @c
 * dQ from the state and can pass the bound by this distance. */
template<std::size_t QssLevel>
struct abstract_bounded_integrator : abstract_integrator<QssLevel> {
    using base = abstract_integrator<QssLevel>;

    using base::dQ;
    using base::q;
    using base::sigma;
    using base::u;
    using base::X;

    enum class zone : u8 { inside, lower, upper };

    /// What happens after @c sigma.
    enum class event : u8 {
        output, ///< Sends the state: a new quantum, a reset or a message.
        bound,  ///< Sends the bound @c target, reached by the state.
        leave   ///< The derivative changes its sign at the bound.
    };

    real  lower  = -std::numeric_limits<real>::infinity(); // parameter
    real  upper  = std::numeric_limits<real>::infinity();  // parameter
    zone  at     = zone::inside;
    zone  target = zone::inside;
    event next   = event::output;

    abstract_bounded_integrator() = default;

    status initialize(simulation& sim) noexcept
    {
        if (not(lower < upper))
            return make_error(simulation_errc::integrator_bounds_error);

        irt_check(base::initialize(sim));

        if (not(lower <= X and X <= upper))
            return make_error(simulation_errc::integrator_bounds_error);

        at     = zone::inside;
        target = zone::inside;
        next   = event::output;

        return success();
    }

    real bound(const zone z) const noexcept
    {
        return z == zone::lower ? lower : upper;
    }

    /// The bound that the state touches with a derivative which points outside.
    zone blocked() const noexcept
    {
        auto slope = u;
        if constexpr (QssLevel >= 2)
            if (slope == zero)
                slope = this->mu;
        if constexpr (QssLevel == 3)
            if (slope == zero)
                slope = this->pu;

        return X <= lower and slope < zero   ? zone::lower
               : X >= upper and slope > zero ? zone::upper
                                             : zone::inside;
    }

    void advance_derivatives(const time e) noexcept
    {
        const auto er = time_domain::to_real(e);

        if constexpr (QssLevel == 2)
            u += this->mu * er;

        if constexpr (QssLevel == 3) {
            u += this->mu * er + this->pu * er * er;
            this->mu += two * this->pu * er;
        }
    }

    time date_of_bound(const real value) const noexcept
    {
        if (not std::isfinite(value))
            return time_domain::infinity;

        const auto c0 = X - value;

        if constexpr (QssLevel == 1)
            return time_domain::from_real_upward(
              first_positive_root(c0, u, zero));
        if constexpr (QssLevel == 2)
            return time_domain::from_real_upward(
              first_positive_root(c0, u, this->mu / two));
        if constexpr (QssLevel == 3)
            return time_domain::from_real_upward(
              first_positive_root(c0, u, this->mu / two, this->pu / three));
    }

    time date_of_departure() const noexcept
    {
        if constexpr (QssLevel == 1)
            return time_domain::infinity;
        if constexpr (QssLevel == 2)
            return time_domain::from_real_upward(
              first_positive_root(u, this->mu, zero));
        if constexpr (QssLevel == 3)
            return time_domain::from_real_upward(
              first_positive_root(u, this->mu, this->pu));
    }

    void wait_departure() noexcept
    {
        next  = event::leave;
        sigma = date_of_departure();
    }

    void stop(const zone z) noexcept
    {
        at = z;
        X  = bound(z);
        q  = X;

        if constexpr (QssLevel >= 2)
            this->mq = zero;
        if constexpr (QssLevel == 3)
            this->pq = zero;
    }

    void send_state() noexcept
    {
        at    = zone::inside;
        next  = event::output;
        sigma = time_domain::zero;
    }

    void send_bound(const zone z) noexcept
    {
        stop(z);
        target = z;
        next   = event::bound;
        sigma  = time_domain::zero;
    }

    /// The date of the next quantum is in @c sigma: the bound can be first.
    void schedule() noexcept
    {
        next = event::output;

        for (const auto z : { zone::lower, zone::upper }) {
            if (const auto date = date_of_bound(bound(z));
                date <= sigma and not time_domain::is_infinity(date)) {
                sigma  = date;
                next   = event::bound;
                target = z;
            }
        }
    }

    /// After a change of the state or of its derivatives by a message.
    void update_zone() noexcept
    {
        const auto z = blocked();

        if (z != zone::inside) {
            if (z == at and next == event::leave)
                wait_departure();
            else
                send_bound(z);
        } else if (at != zone::inside) {
            send_state();
        } else if (time_domain::is_zero(sigma)) {
            next = event::output;
        } else {
            schedule();
        }
    }

    /// The state leaves a quantum, a pending output or a bound: the output is
    /// already sent.
    status continue_inside() noexcept
    {
        at = zone::inside;
        irt_check(base::internal());
        X = std::clamp(X, lower, upper);
        q = X;

        if (const auto z = blocked(); z != zone::inside)
            send_bound(z);
        else
            schedule();

        return success();
    }

    status internal() noexcept
    {
        switch (next) {
        case event::output:
            return continue_inside();

        case event::bound:
            if (at == zone::inside) {
                advance_derivatives(sigma);
                stop(target);

                // The trajectory only touches the bound.
                if (blocked() != target) {
                    send_state();
                    return success();
                }
            }

            wait_departure();
            return success();

        case event::leave:
            advance_derivatives(sigma);

            // The exact value: a rounding error would look like a derivative
            // which still points outside.
            u     = zero;
            sigma = time_domain::zero;

            if constexpr (QssLevel >= 2)
                this->mq = zero;

            return continue_inside();
        }

        unreachable();
    }

    void external(const time e, const message& msg) noexcept
    {
        if (at == zone::inside) {
            (void)base::external(e, msg);
            X = std::clamp(X, lower, upper);
        } else {
            u = msg[0];
            if constexpr (QssLevel >= 2)
                this->mu = msg[1];
            if constexpr (QssLevel == 3)
                this->pu = msg[2];
        }

        update_zone();
    }

    status transition(simulation& sim, time /*t*/, time e, time r) noexcept
    {
        const auto lst_x_dot = get_message(sim, this->x[base::port_x_dot]);
        const auto lst_reset = get_message(sim, this->x[base::port_reset]);

        if (lst_x_dot.empty() and lst_reset.empty())
            return internal();

        if (not lst_reset.empty()) {
            auto msg = get_qss_message<QssLevel>(lst_reset);
            msg[0]   = std::clamp(msg[0], lower, upper);
            irt_check(base::reset(e, msg));
            at   = zone::inside;
            next = event::output;

            if (lst_x_dot.empty())
                update_zone();
            else
                external(time_domain::zero,
                         get_qss_message<QssLevel>(lst_x_dot));

            return success();
        }

        // As in the integrator, the internal transition goes first.
        if (time_domain::is_zero(r)) {
            irt_check(internal());
            e = time_domain::zero;
        }

        external(e, get_qss_message<QssLevel>(lst_x_dot));

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        switch (next) {
        case event::output:
            return base::lambda(sim);

        case event::bound:
            return send_message(sim, this->y[0], bound(target));

        case event::leave: {
            auto copy = *this;
            copy.advance_derivatives(sigma);

            if constexpr (QssLevel == 1)
                return send_message(sim, this->y[0], X);
            if constexpr (QssLevel == 2)
                return send_message(sim, this->y[0], X, zero);
            if constexpr (QssLevel == 3)
                return send_message(sim, this->y[0], X, zero, copy.mu / two);
        }
        }

        unreachable();
    }

    raw_sample observation(time t, time e) const noexcept
    {
        return at == zone::inside ? base::observation(t, e)
                                  : raw_sample{ t, X };
    }
};

using qss1_bounded_integrator = abstract_bounded_integrator<1>;
using qss2_bounded_integrator = abstract_bounded_integrator<2>;
using qss3_bounded_integrator = abstract_bounded_integrator<3>;

template<std::size_t QssLevel>
struct abstract_power {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel> value;
    real                       n;
    time                       sigma;

    abstract_power() noexcept = default;

    abstract_power(const abstract_power& other) noexcept
      : value(other.value)
      , n(other.n)
      , sigma(other.sigma)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        if (not std::isfinite(n))
            return make_error(simulation_errc::abstract_power_n_error);

        value.fill(zero);

        sigma = time_domain::infinity;

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], std::pow(value[0], n));

        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], std::pow(value[0], n),
                                n * std::pow(value[0], n - 1) * value[1]);

        if constexpr (QssLevel == 3)
            return send_message(sim, y[0], std::pow(value[0], n),
                                n * std::pow(value[0], n - 1) * value[1],
                                n * (n - 1) * std::pow(value[0], n - 2) *
                                    (value[1] * value[1]) / two +
                                  n * std::pow(value[0], n - 1) * value[2]);

        return success();
    }

    status transition(simulation& sim,
                      time /*t*/,
                      time /*e*/,
                      time /*r*/) noexcept
    {
        const auto lst = get_message(sim, x[0]);

        if (not lst.empty()) {
            update<QssLevel>(value, get_qss_message<QssLevel>(lst));
            sigma = time_domain::zero;
        } else {
            sigma = time_domain::infinity;
        }

        return success();
    }

    raw_sample observation(time t, time e) const noexcept
    {
        if constexpr (QssLevel == 1) {
            auto X = std::pow(value[0], n);
            return { t, X };
        }

        if constexpr (QssLevel == 2) {
            auto X = std::pow(value[0], n);
            auto u = n * std::pow(value[0], n - 1) * value[1];

            return qss_observation(X, u, t, e);
        }

        if constexpr (QssLevel == 3) {
            auto X  = std::pow(value[0], n);
            auto u  = n * std::pow(value[0], n - 1) * value[1];
            auto mu = n * (n - 1) * std::pow(value[0], n - 2) *
                        (value[1] * value[1]) +
                      two * n * std::pow(value[0], n - 1) * value[2];
            auto pu = three * n * (n - 1) * std::pow(value[0], n - 2) *
                        value[1] * value[2] +
                      n * (n - 1) * (n - 2) * std::pow(value[0], n - 3) *
                        value[1] * value[1] * value[1] / two;

            return qss_observation(X, u, mu, pu, t, e);
        }
    }
};

using qss1_power = abstract_power<1>;
using qss2_power = abstract_power<2>;
using qss3_power = abstract_power<3>;

template<std::size_t QssLevel>
struct abstract_square {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel> value;
    time                       sigma;

    abstract_square() noexcept = default;

    abstract_square(const abstract_square& other) noexcept
      : value(other.value)
      , sigma(other.sigma)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);

        sigma = time_domain::infinity;

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], value[0] * value[0]);

        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], value[0] * value[0],
                                two * value[0] * value[1]);

        if constexpr (QssLevel == 3)
            return send_message(
              sim, y[0], value[0] * value[0], two * value[0] * value[1],
              (two * value[0] * value[2]) + (value[1] * value[1]));

        return success();
    }

    status transition(simulation& sim,
                      time /*t*/,
                      time /*e*/,
                      time /*r*/) noexcept
    {
        const auto lst = get_message(sim, x[0]);

        if (not lst.empty()) {
            update<QssLevel>(value, get_qss_message<QssLevel>(lst));
            sigma = time_domain::zero;
        } else {
            sigma = time_domain::infinity;
        }

        return success();
    }

    raw_sample observation(time t, time e) const noexcept
    {
        if constexpr (QssLevel == 1)
            return { t, value[0] * value[0] };

        if constexpr (QssLevel == 2)
            return qss_observation(value[0] * value[0],
                                   two * value[0] * value[1], t, e);

        if constexpr (QssLevel == 3)
            return qss_observation(
              value[0] * value[0], two * value[0] * value[1],
              (two * value[0] * value[2]) + (value[1] * value[1]), t, e);
    }
};

using qss1_square = abstract_square<1>;
using qss2_square = abstract_square<2>;
using qss3_square = abstract_square<3>;

template<std::size_t QssLevel, std::size_t PortNumber>
struct abstract_sum {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");
    static_assert(PortNumber > 1, "sum model need at least two input port");

    input_port     x[PortNumber] = {};
    output_port_id y[1]          = {};

    std::array<real, QssLevel * PortNumber> values;
    time                                    sigma;

    abstract_sum() noexcept = default;

    abstract_sum(const abstract_sum& other) noexcept
      : values(other.values)
      , sigma(other.sigma)
    {}

    /// Initialize all values to zero except the first @c PortNumber
    /// ones which are inialized in with parameters.
    status initialize(simulation& /*sim*/) noexcept
    {
        values.fill(zero);

        sigma = time_domain::infinity;

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if constexpr (QssLevel == 1) {
            real value = 0.;
            for (size_t i = 0; i != PortNumber; ++i)
                value += values[i];

            return send_message(sim, y[0], value);
        }

        if constexpr (QssLevel == 2) {
            real value = 0.;
            real slope = 0.;

            for (size_t i = 0; i != PortNumber; ++i) {
                value += values[i];
                slope += values[i + PortNumber];
            }

            return send_message(sim, y[0], value, slope);
        }

        if constexpr (QssLevel == 3) {
            real value      = 0.;
            real slope      = 0.;
            real derivative = 0.;

            for (size_t i = 0; i != PortNumber; ++i) {
                value += values[i];
                slope += values[i + PortNumber];
                derivative += values[i + PortNumber + PortNumber];
            }

            return send_message(sim, y[0], value, slope, derivative);
        }

        return success();
    }

    status transition(simulation& sim,
                      time /*t*/,
                      [[maybe_unused]] time e,
                      time /*r*/) noexcept
    {
        const auto er = time_domain::to_real(e);

        bool message = false;

        if constexpr (QssLevel == 1) {
            for (size_t i = 0; i != PortNumber; ++i) {
                if (const auto lst = get_message(sim, x[i]); not lst.empty()) {
                    const auto& msg = get_qss_message<QssLevel>(lst);
                    values[i]       = msg[0];
                    message         = true;
                }
            }
        }

        if constexpr (QssLevel == 2) {
            for (size_t i = 0; i != PortNumber; ++i) {
                const auto lst = get_message(sim, x[i]);

                if (lst.empty()) {
                    values[i] += values[i + PortNumber] * er;
                } else {
                    const auto& msg        = get_qss_message<QssLevel>(lst);
                    values[i]              = msg[0];
                    values[i + PortNumber] = msg[1];
                    message                = true;
                }
            }
        }

        if constexpr (QssLevel == 3) {
            for (size_t i = 0; i != PortNumber; ++i) {
                const auto lst = get_message(sim, x[i]);

                if (lst.empty()) {
                    values[i] += values[i + PortNumber] * er +
                                 values[i + PortNumber + PortNumber] * er * er;
                    values[i + PortNumber] += 2 *
                                              values[i + PortNumber +
                                                     PortNumber] *
                                              er;
                } else {
                    const auto& msg        = get_qss_message<QssLevel>(lst);
                    values[i]              = msg[0];
                    values[i + PortNumber] = msg[1];
                    values[i + PortNumber + PortNumber] = msg[2];
                    message                             = true;
                }
            }
        }

        sigma = message ? time_domain::zero : time_domain::infinity;

        return success();
    }

    raw_sample observation(time t, time e) const noexcept
    {
        if constexpr (QssLevel == 1) {
            real value = zero;

            for (size_t i = 0; i != PortNumber; ++i)
                value += values[i];

            return { t, value };
        }

        if constexpr (QssLevel >= 2) {
            real value_0 = zero, value_1 = zero;

            for (size_t i = 0; i != PortNumber; ++i) {
                value_0 += values[i];
                value_1 += values[i + PortNumber];
            }

            return qss_observation(value_0, value_1, t, e);
        }

        if constexpr (QssLevel >= 3) {
            real value_0 = zero, value_1 = zero, value_2 = zero;

            for (size_t i = 0; i != PortNumber; ++i) {
                value_0 += values[i];
                value_1 += values[i + PortNumber];
                value_2 += values[i + PortNumber + PortNumber];
            }

            return qss_observation(value_0, value_1, value_2, t, e);
        }
    }
};

using qss1_sum_2 = abstract_sum<1, 2>;
using qss1_sum_3 = abstract_sum<1, 3>;
using qss1_sum_4 = abstract_sum<1, 4>;
using qss2_sum_2 = abstract_sum<2, 2>;
using qss2_sum_3 = abstract_sum<2, 3>;
using qss2_sum_4 = abstract_sum<2, 4>;
using qss3_sum_2 = abstract_sum<3, 2>;
using qss3_sum_3 = abstract_sum<3, 3>;
using qss3_sum_4 = abstract_sum<3, 4>;

template<std::size_t QssLevel, std::size_t PortNumber>
struct abstract_wsum {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");
    static_assert(PortNumber > 1, "sum model need at least two input port");

    input_port     x[PortNumber] = {};
    output_port_id y[1]          = {};

    std::array<real, PortNumber>            input_coeffs;
    std::array<real, QssLevel * PortNumber> values;
    time                                    sigma;

    abstract_wsum() noexcept = default;

    abstract_wsum(const abstract_wsum& other) noexcept
      : input_coeffs(other.input_coeffs)
      , values(other.values)
      , sigma(other.sigma)
    {}

    /// Initialize all values to zero except the first @c PortNumber
    /// ones which are inialized with parameters.
    status initialize(simulation& /*sim*/) noexcept
    {
        for (const auto elem : input_coeffs)
            if (not std::isfinite(elem))
                return make_error(simulation_errc::abstract_wsum_coeff_error);

        values.fill(zero);

        sigma = time_domain::infinity;

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if constexpr (QssLevel == 1) {
            real value = zero;

            for (size_t i = 0; i != PortNumber; ++i)
                value += input_coeffs[i] * values[i];

            return send_message(sim, y[0], value);
        }

        if constexpr (QssLevel == 2) {
            real value = zero;
            real slope = zero;

            for (size_t i = 0; i != PortNumber; ++i) {
                value += input_coeffs[i] * values[i];
                slope += input_coeffs[i] * values[i + PortNumber];
            }

            return send_message(sim, y[0], value, slope);
        }

        if constexpr (QssLevel == 3) {
            real value      = zero;
            real slope      = zero;
            real derivative = zero;

            for (size_t i = 0; i != PortNumber; ++i) {
                value += input_coeffs[i] * values[i];
                slope += input_coeffs[i] * values[i + PortNumber];
                derivative += input_coeffs[i] *
                              values[i + PortNumber + PortNumber];
            }

            return send_message(sim, y[0], value, slope, derivative);
        }

        return success();
    }

    status transition(simulation& sim,
                      time /*t*/,
                      [[maybe_unused]] time e,
                      time /*r*/) noexcept
    {
        const auto er = time_domain::to_real(e);

        bool message = false;

        if constexpr (QssLevel == 1) {
            for (size_t i = 0; i != PortNumber; ++i) {
                const auto lst = get_message(sim, x[i]);
                if (not lst.empty()) {
                    const auto& msg = get_qss_message<QssLevel>(lst);
                    values[i]       = msg[0];
                    message         = true;
                }
            }
        }

        if constexpr (QssLevel == 2) {
            for (size_t i = 0; i != PortNumber; ++i) {
                const auto lst = get_message(sim, x[i]);
                if (lst.empty()) {
                    values[i] += values[i + PortNumber] * er;
                } else {
                    const auto& msg        = get_qss_message<QssLevel>(lst);
                    values[i]              = msg[0];
                    values[i + PortNumber] = msg[1];
                    message                = true;
                }
            }
        }

        if constexpr (QssLevel == 3) {
            for (size_t i = 0; i != PortNumber; ++i) {
                const auto lst = get_message(sim, x[i]);
                if (lst.empty()) {
                    values[i] += values[i + PortNumber] * er +
                                 values[i + PortNumber + PortNumber] * er * er;
                    values[i + PortNumber] += 2 *
                                              values[i + PortNumber +
                                                     PortNumber] *
                                              er;
                } else {
                    const auto& msg        = get_qss_message<QssLevel>(lst);
                    values[i]              = msg[0];
                    values[i + PortNumber] = msg[1];
                    values[i + PortNumber + PortNumber] = msg[2];
                    message                             = true;
                }
            }
        }

        sigma = message ? time_domain::zero : time_domain::infinity;

        return success();
    }

    raw_sample observation(time t, time e) const noexcept
    {
        if constexpr (QssLevel == 1) {
            real value = zero;

            for (size_t i = 0; i != PortNumber; ++i)
                value += input_coeffs[i] * values[i];

            return { t, value };
        }

        if constexpr (QssLevel == 2) {
            real value = zero;
            real slope = zero;

            for (size_t i = 0; i != PortNumber; ++i) {
                value += input_coeffs[i] * values[i];
                slope += input_coeffs[i] * values[i + PortNumber];
            }

            return qss_observation(value, slope, t, e);
        }

        if constexpr (QssLevel == 3) {
            real value      = zero;
            real slope      = zero;
            real derivative = zero;

            for (size_t i = 0; i != PortNumber; ++i) {
                value += input_coeffs[i] * values[i];
                slope += input_coeffs[i] * values[i + PortNumber];
                derivative += input_coeffs[i] *
                              values[i + PortNumber + PortNumber];
            }

            return qss_observation(value, slope, derivative, t, e);
        }
    }
};

using qss1_wsum_2 = abstract_wsum<1, 2>;
using qss1_wsum_3 = abstract_wsum<1, 3>;
using qss1_wsum_4 = abstract_wsum<1, 4>;
using qss2_wsum_2 = abstract_wsum<2, 2>;
using qss2_wsum_3 = abstract_wsum<2, 3>;
using qss2_wsum_4 = abstract_wsum<2, 4>;
using qss3_wsum_2 = abstract_wsum<3, 2>;
using qss3_wsum_3 = abstract_wsum<3, 3>;
using qss3_wsum_4 = abstract_wsum<3, 4>;

template<std::size_t QssLevel>
struct abstract_inverse {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel> value;
    time                       sigma;

    abstract_inverse() noexcept = default;

    abstract_inverse(const abstract_inverse& other) noexcept
      : value(other.value)
      , sigma(other.sigma)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);

        sigma = time_domain::infinity;

        return success();
    }

    status transition(simulation& sim,
                      time /*t*/,
                      [[maybe_unused]] time e,
                      time /*r*/) noexcept
    {
        const auto lst = get_message(sim, x[0]);

        if (not lst.empty()) {
            update<QssLevel>(value, get_qss_message<QssLevel>(lst));
            sigma = time_domain::zero;
        } else {
            sigma = time_domain::infinity;
        }

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if (is_zero(value[0]))
            return make_error(simulation_errc::abstract_inverse_input_error);

        if constexpr (QssLevel == 1) {
            return send_message(sim, y[0], one / value[0]);
        }

        if constexpr (QssLevel == 2) {
            return send_message(sim, y[0], one / value[0],
                                -value[1] / (value[0] * value[0]));
        }

        if constexpr (QssLevel == 3) {
            return send_message(
              sim, y[0], one / value[0], -value[1] / (value[0] * value[0]),
              -(value[2] / (value[0] * value[0])) +
                ((value[1] * value[1]) / (value[0] * value[0] * value[0])));
        }

        return success();
    }

    raw_sample observation(time t, time e) const noexcept
    {
        if constexpr (QssLevel == 1) {
            return { t, is_zero(value[0])
                          ? std::numeric_limits<real>::infinity()
                          : one / value[0] };
        }

        if constexpr (QssLevel == 2) {
            return is_zero(value[0])
                     ? raw_sample{ t, std::numeric_limits<real>::infinity(),
                                   std::numeric_limits<real>::infinity(),
                                   std::numeric_limits<real>::infinity() }
                     : qss_observation(one / value[0],
                                       -value[1] / (value[0] * value[0]), t, e);
        }

        if constexpr (QssLevel == 3) {
            return is_zero(value[0])
                     ? raw_sample{ t, std::numeric_limits<real>::infinity(),
                                   std::numeric_limits<real>::infinity(),
                                   std::numeric_limits<real>::infinity() }
                     : qss_observation(one / value[0],
                                       -value[1] / (value[0] * value[0]),
                                       -(value[2] / (value[0] * value[0])) +
                                         ((two * value[1] * value[1]) /
                                          (value[0] * value[0] * value[0])),
                                       t, e);
        }
    }
};

using qss1_inverse = abstract_inverse<1>;
using qss2_inverse = abstract_inverse<2>;
using qss3_inverse = abstract_inverse<3>;

template<std::size_t QssLevel>
struct abstract_multiplier {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[2] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel * 2> values;
    time                           sigma;

    abstract_multiplier() noexcept = default;

    abstract_multiplier(const abstract_multiplier& other) noexcept
      : values(other.values)
      , sigma(other.sigma)
    {}

    /// Initialize all values to zero except the first @c PortNumber
    /// ones which are inialized with the parameters.
    status initialize(simulation& /*sim*/) noexcept
    {
        values.fill(0);

        sigma = time_domain::infinity;

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if constexpr (QssLevel == 1) {
            return send_message(sim, y[0], values[0] * values[1]);
        }

        if constexpr (QssLevel == 2) {
            return send_message(sim, y[0], values[0] * values[1],
                                values[2 + 0] * values[1] +
                                  values[2 + 1] * values[0]);
        }

        if constexpr (QssLevel == 3) {
            return send_message(
              sim, y[0], values[0] * values[1],
              values[2 + 0] * values[1] + values[2 + 1] * values[0],
              values[0] * values[2 + 2 + 1] + values[2 + 0] * values[2 + 1] +
                values[2 + 2 + 0] * values[1]);
        }

        return success();
    }

    status transition(simulation& sim,
                      time /*t*/,
                      [[maybe_unused]] time e,
                      time /*r*/) noexcept
    {
        const auto er = time_domain::to_real(e);

        const auto lst_0          = get_message(sim, x[0]);
        const auto lst_1          = get_message(sim, x[1]);
        const auto message_port_0 = not lst_0.empty();
        const auto message_port_1 = not lst_1.empty();
        sigma                     = time_domain::infinity;

        if (message_port_0) {
            const auto& msg = get_qss_message<QssLevel>(lst_0);
            sigma           = time_domain::zero;
            values[0]       = msg[0];

            if constexpr (QssLevel >= 2)
                values[2 + 0] = msg[1];

            if constexpr (QssLevel == 3)
                values[2 + 2 + 0] = msg[2];
        }

        if (message_port_1) {
            const auto& msg = get_qss_message<QssLevel>(lst_1);
            sigma           = time_domain::zero;
            values[1]       = msg[0];

            if constexpr (QssLevel >= 2)
                values[2 + 1] = msg[1];

            if constexpr (QssLevel == 3)
                values[2 + 2 + 1] = msg[2];
        }

        if constexpr (QssLevel == 2) {
            if (not message_port_0)
                values[0] += er * values[2 + 0];

            if (not message_port_1)
                values[1] += er * values[2 + 1];
        }

        if constexpr (QssLevel == 3) {
            if (not message_port_0) {
                values[0] += er * values[2 + 0] + values[2 + 2 + 0] * er * er;
                values[2 + 0] += 2 * values[2 + 2 + 0] * er;
            }

            if (not message_port_1) {
                values[1] += er * values[2 + 1] + values[2 + 2 + 1] * er * er;
                values[2 + 1] += 2 * values[2 + 2 + 1] * er;
            }
        }

        return success();
    }

    raw_sample observation(time t, time e) const noexcept
    {
        if constexpr (QssLevel == 1) {
            return { t, values[0] * values[1] };
        }

        if constexpr (QssLevel == 2) {
            return qss_observation(
              values[0] * values[1],
              values[2 + 0] * values[1] + values[2 + 1] * values[0], t, e);
        }

        if constexpr (QssLevel == 3) {
            return qss_observation(values[0] * values[1],
                                   values[2 + 0] * values[1] +
                                     values[2 + 1] * values[0],
                                   values[0] * values[2 + 2 + 1] +
                                     two * values[2 + 0] * values[2 + 1] +
                                     values[2 + 2 + 0] * values[1],
                                   t, e);
        }
    }
};

using qss1_multiplier = abstract_multiplier<1>;
using qss2_multiplier = abstract_multiplier<2>;
using qss3_multiplier = abstract_multiplier<3>;

template<typename std::size_t QssLevel>
struct abstract_compare {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[2] = {};
    output_port_id y[1] = {};
    static constexpr port_type y_types[] = { port_type::scalar };

    std::array<real, QssLevel> a;
    std::array<real, QssLevel> b;
    std::array<real, 2>        output; /**< output[0] for is_a_less_b false and
                                        output[1] for is_a_less_b true. */
    time                       sigma       = time_domain::infinity;
    bool is_a_less_b = false;

    abstract_compare() noexcept = default;

    abstract_compare(const abstract_compare& other) noexcept
      : a(other.a)
      , b(other.b)
      , output(other.output)
      , sigma(other.sigma)
      , is_a_less_b(other.is_a_less_b)
    {}

    /// Initialize all values to zero except the first element in @c a
    /// and
    /// @c b and all in @c output which are copy parameter.
    status initialize(simulation& /*sim*/) noexcept
    {
        if (not std::isfinite(output[0]) or not std::isfinite(output[1]))
            return make_error(
              simulation_errc::abstract_compare_output_value_error);

        a.fill(zero);
        b.fill(zero);

        sigma       = time_domain::infinity;
        is_a_less_b = false;

        return success();
    }

    /// @param x The difference @c a - @c b, null just after a crossing to
    /// skip the root of this crossing.
    time compute_next_cross(const real x) const noexcept
    {
        if constexpr (QssLevel == 2)
            return compute_wake_up(zero, x, a[1] - b[1]);

        if constexpr (QssLevel == 3)
            return compute_wake_up(zero, x, a[1] - b[1], a[2] - b[2]);

        return time_domain::infinity;
    }

    /// A finite and strictly positive time advance is the date of a predicted
    /// crossing of @c a and @c b: the output is the value after the crossing.
    bool is_crossing() const noexcept
    {
        return sigma > time_domain::zero and
               not time_domain::is_infinity(sigma);
    }

    status transition(simulation& sim, time /*t*/, time e, time r) noexcept
    {
        const auto er = time_domain::to_real(e);

        const auto crossing  = time_domain::is_zero(r) and is_crossing();
        const auto lst_a     = get_message(sim, x[0]);
        const auto lst_b     = get_message(sim, x[1]);
        const auto message_a = not lst_a.empty();
        const auto message_b = not lst_b.empty();

        if (not message_a and not message_b) {
            if constexpr (QssLevel == 2) {
                a[0] += a[1] * er;
                b[0] += b[1] * er;
            } else if constexpr (QssLevel == 3) {
                a[0] += a[1] * er + a[2] * er * er;
                a[1] += two * a[2] * er;
                b[0] += b[1] * er + b[2] * er * er;
                b[1] += two * b[2] * er;
            }
        } else {
            if (message_a) {
                const auto& msg = get_qss_message<QssLevel>(lst_a);

                a[0] = msg[0];
                if constexpr (QssLevel >= 2)
                    a[1] = msg[1];
                if constexpr (QssLevel == 3)
                    a[2] = msg[2];
            } else {
                if constexpr (QssLevel == 2) {
                    a[0] += a[1] * er;
                } else if constexpr (QssLevel == 3) {
                    a[0] += a[1] * er + a[2] * er * er;
                    a[1] += two * a[2] * er;
                }
            }

            if (message_b) {
                const auto& msg = get_qss_message<QssLevel>(lst_b);

                b[0] = msg[0];
                if constexpr (QssLevel >= 2)
                    b[1] = msg[1];
                if constexpr (QssLevel == 3)
                    b[2] = msg[2];
            } else {
                if constexpr (QssLevel == 2) {
                    b[0] += b[1] * er;
                } else if constexpr (QssLevel == 3) {
                    b[0] += b[1] * er + b[2] * er * er;
                    b[1] += two * b[2] * er;
                }
            }
        }

        // At a predicted crossing, the extrapolated difference is null up to
        // the rounding errors: its sign can not decide the new state.
        if (crossing) {
            is_a_less_b = not is_a_less_b;

            if (not message_a and not message_b) {
                sigma = compute_next_cross(zero);
                return success();
            }
        }

        const auto cross = compute_next_cross(a[0] - b[0]);
        if (a[0] - b[0] > 0 and is_a_less_b) {
            is_a_less_b = false;
            sigma       = time_domain::zero;
        } else if (a[0] - b[0] < 0 and not is_a_less_b) {
            is_a_less_b = true;
            sigma       = time_domain::zero;
        } else {
            sigma = cross;
        }

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        return send_message(
          sim, y[0], output[is_crossing() ? not is_a_less_b : is_a_less_b]);
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, output[is_a_less_b] };
    }
};

using qss1_compare = abstract_compare<1>;
using qss2_compare = abstract_compare<2>;
using qss3_compare = abstract_compare<3>;

template<std::size_t QssLevel>
struct abstract_gain {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel> value;
    real                       k = one;
    time                       sigma;

    abstract_gain() noexcept = default;

    abstract_gain(const abstract_gain& other) noexcept
      : value(other.value)
      , k(other.k)
      , sigma(other.sigma)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);

        sigma = time_domain::infinity;

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], k * value[0]);

        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], k * value[0], k * value[1]);

        if constexpr (QssLevel == 3)
            return send_message(sim, y[0], k * value[0], k * value[1],
                                k * value[2]);

        return success();
    }

    status transition(simulation& sim,
                      time /*t*/,
                      time /*e*/,
                      time /*r*/) noexcept
    {
        const auto lst = get_message(sim, x[0]);

        if (not lst.empty()) {
            update<QssLevel>(value, get_qss_message<QssLevel>(lst));
            sigma = time_domain::zero;
        } else {
            sigma = time_domain::infinity;
        }

        return success();
    }

    raw_sample observation(time t, time e) const noexcept
    {
        if constexpr (QssLevel == 1) {
            return { t, k * value[0] };
        }

        if constexpr (QssLevel == 2) {
            const auto X = k * value[0];
            const auto u = k * value[1];

            return qss_observation(X, u, t, e);
        }

        if constexpr (QssLevel == 3) {
            const auto X  = k * value[0];
            const auto u  = k * value[1];
            const auto mu = two * k * value[2];

            return qss_observation(X, u, mu, t, e);
        }
    }
};

using qss1_gain = abstract_gain<1>;
using qss2_gain = abstract_gain<2>;
using qss3_gain = abstract_gain<3>;

template<std::size_t QssLevel>
struct abstract_log {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel> value;
    time                       sigma;

    abstract_log() noexcept = default;

    abstract_log(const abstract_log& other) noexcept
      : value(other.value)
      , sigma(other.sigma)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);

        sigma = time_domain::infinity;

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if (is_zero(value[0]) or value[0] < 0)
            return make_error(simulation_errc::abstract_log_input_error);

        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], std::log(value[0]));

        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], std::log(value[0]),
                                value[1] / value[0]);

        if constexpr (QssLevel == 3)
            return send_message(
              sim, y[0], std::log(value[0]), value[1] / value[0],
              -(value[1] * value[1]) / (two * value[0] * value[0]) +
                value[2] / value[0]);

        return success();
    }

    status transition(simulation& sim,
                      time /*t*/,
                      time /*e*/,
                      time /*r*/) noexcept
    {
        const auto lst = get_message(sim, x[0]);

        if (not lst.empty()) {
            update<QssLevel>(value, get_qss_message<QssLevel>(lst));
            sigma = time_domain::zero;
        } else {
            sigma = time_domain::infinity;
        }

        return success();
    }

    raw_sample observation(time t, time e) const noexcept
    {
        if constexpr (QssLevel == 1) {
            return { t, std::log(value[0]) };
        }

        if constexpr (QssLevel == 2) {
            const auto X = std::log(value[0]);
            const auto u = value[1] / value[0];

            return qss_observation(X, u, t, e);
        }

        if constexpr (QssLevel == 3) {
            const auto X  = std::log(value[0]);
            const auto u  = value[1] / value[0];
            const auto mu = -(value[1] * value[1]) / (value[0] * value[0]) +
                            two * value[2] / value[0];
            const auto pu = -three * value[1] * value[2] /
                              (value[0] * value[0]) +
                            value[1] * value[1] * value[1] /
                              (value[0] * value[0] * value[0]);

            return qss_observation(X, u, mu, pu, t, e);
        }
    }
};

using qss1_log = abstract_log<1>;
using qss2_log = abstract_log<2>;
using qss3_log = abstract_log<3>;

template<std::size_t QssLevel>
struct abstract_exp {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel> value;
    time                       sigma;

    abstract_exp() noexcept = default;

    abstract_exp(const abstract_exp& other) noexcept
      : value(other.value)
      , sigma(other.sigma)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);

        sigma = time_domain::infinity;

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], std::exp(value[0]));

        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], std::exp(value[0]),
                                std::exp(value[0]) * value[1]);

        if constexpr (QssLevel == 3)
            return send_message(
              sim, y[0], std::exp(value[0]), std::exp(value[0]) * value[1],
              std::exp(value[0]) * (value[1] * value[1] / two + value[2]));

        return success();
    }

    status transition(simulation& sim,
                      time /*t*/,
                      time /*e*/,
                      time /*r*/) noexcept
    {
        const auto lst = get_message(sim, x[0]);

        if (not lst.empty()) {
            update<QssLevel>(value, get_qss_message<QssLevel>(lst));
            sigma = time_domain::zero;
        } else {
            sigma = time_domain::infinity;
        }

        return success();
    }

    raw_sample observation(time t, time e) const noexcept
    {
        if constexpr (QssLevel == 1) {
            return { t, std::exp(value[0]) };
        }

        if constexpr (QssLevel == 2) {
            const auto X = std::exp(value[0]);
            const auto u = std::exp(value[0]) * value[1];

            return qss_observation(X, u, t, e);
        }

        if constexpr (QssLevel == 3) {
            const auto X  = std::exp(value[0]);
            const auto u  = std::exp(value[0]) * value[1];
            const auto mu = std::exp(value[0]) *
                            (value[1] * value[1] + two * value[2]);
            const auto pu = std::exp(value[0]) *
                            (three * value[1] * value[2] +
                             value[1] * value[1] * value[1] / two);

            return qss_observation(X, u, mu, pu, t, e);
        }
    }
};

using qss1_exp = abstract_exp<1>;
using qss2_exp = abstract_exp<2>;
using qss3_exp = abstract_exp<3>;

template<std::size_t QssLevel>
struct abstract_sin {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel> value;
    time                       sigma;

    abstract_sin() noexcept = default;

    abstract_sin(const abstract_sin& other) noexcept
      : value(other.value)
      , sigma(other.sigma)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);

        sigma = time_domain::infinity;

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], std::sin(value[0]));

        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], std::sin(value[0]),
                                std::cos(value[0]) * value[1]);

        if constexpr (QssLevel == 3)
            return send_message(
              sim, y[0], std::sin(value[0]), std::cos(value[0]) * value[1],
              -std::sin(value[0]) * value[1] * value[1] / two +
                std::cos(value[0]) * value[2]);

        return success();
    }

    status transition(simulation& sim,
                      time /*t*/,
                      time /*e*/,
                      time /*r*/) noexcept
    {
        const auto lst = get_message(sim, x[0]);

        if (not lst.empty()) {
            update<QssLevel>(value, get_qss_message<QssLevel>(lst));
            sigma = time_domain::zero;
        } else {
            sigma = time_domain::infinity;
        }

        return success();
    }

    raw_sample observation(time t, time e) const noexcept
    {
        if constexpr (QssLevel == 1) {
            return { t, std::sin(value[0]) };
        }

        if constexpr (QssLevel == 2) {
            const auto X = std::sin(value[0]);
            const auto u = std::cos(value[0]) * value[1];

            return qss_observation(X, u, t, e);
        }

        if constexpr (QssLevel == 3) {
            const auto X  = std::sin(value[0]);
            const auto u  = std::cos(value[0]) * value[1];
            const auto mu = -std::sin(value[0]) * value[1] * value[1] +
                            two * std::cos(value[0]) * value[2];
            const auto pu = -three * std::sin(value[0]) * value[1] * value[2] -
                            std::cos(value[0]) * value[1] * value[1] *
                              value[1] / two;

            return qss_observation(X, u, mu, pu, t, e);
        }
    }
};

using qss1_sin = abstract_sin<1>;
using qss2_sin = abstract_sin<2>;
using qss3_sin = abstract_sin<3>;

template<std::size_t QssLevel>
struct abstract_cos {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel> value;
    time                       sigma;

    abstract_cos() noexcept = default;

    abstract_cos(const abstract_cos& other) noexcept
      : value(other.value)
      , sigma(other.sigma)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);

        sigma = time_domain::infinity;

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], std::cos(value[0]));

        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], std::cos(value[0]),
                                -std::sin(value[0]) * value[1]);

        if constexpr (QssLevel == 3)
            return send_message(
              sim, y[0], std::cos(value[0]), -std::sin(value[0]) * value[1],
              -std::cos(value[0]) * value[1] * value[1] / two -
                std::sin(value[0]) * value[2]);

        return success();
    }

    status transition(simulation& sim,
                      time /*t*/,
                      time /*e*/,
                      time /*r*/) noexcept
    {
        const auto lst = get_message(sim, x[0]);

        if (not lst.empty()) {
            update<QssLevel>(value, get_qss_message<QssLevel>(lst));
            sigma = time_domain::zero;
        } else {
            sigma = time_domain::infinity;
        }

        return success();
    }

    raw_sample observation(time t, time e) const noexcept
    {
        if constexpr (QssLevel == 1) {
            return { t, std::cos(value[0]) };
        }

        if constexpr (QssLevel == 2) {
            const auto X = std::cos(value[0]);
            const auto u = -std::sin(value[0]) * value[1];

            return qss_observation(X, u, t, e);
        }

        if constexpr (QssLevel == 3) {
            const auto X  = std::cos(value[0]);
            const auto u  = -std::sin(value[0]) * value[1];
            const auto mu = -std::cos(value[0]) * value[1] * value[1] -
                            two * std::sin(value[0]) * value[2];
            const auto pu = -three * std::cos(value[0]) * value[1] * value[2] +
                            std::sin(value[0]) * value[1] * value[1] *
                              value[1] / two;

            return qss_observation(X, u, mu, pu, t, e);
        }
    }
};

using qss1_cos = abstract_cos<1>;
using qss2_cos = abstract_cos<2>;
using qss3_cos = abstract_cos<3>;

struct counter {
    input_port x[1] = {};
    static constexpr port_type x_types[] = { port_type::ping };

    /// Enumeration mainly used in @c observation function to output the
    /// correct number
    enum class observation_type {
        event_number, ///< addition of all received events
        last_value,   ///< stores the last received value
        sum_value     ///< addition of all received values
    };

    constexpr static inline std::string_view observation_type_names[] = {
        "event-number", "last-value", "sum-values"
    };

    i64              event_number = 0;
    real             last_value   = 0;
    real             sum_values   = 0;
    time             sigma;
    observation_type type = observation_type::event_number;

    counter() noexcept = default;

    counter(const counter& other) noexcept
      : event_number(other.event_number)
      , last_value(other.last_value)
      , sum_values(other.sum_values)
      , sigma(other.sigma)
    {}

    real watched_value() const noexcept
    {
        return static_cast<real>(event_number);
    }

    status initialize(simulation& /*sim*/) noexcept
    {
        event_number = 0;
        last_value   = zero;
        sum_values   = zero;
        sigma        = time_domain::infinity;

        return success();
    }

    status transition(simulation& sim,
                      time /*t*/,
                      time /*e*/,
                      time /*r*/) noexcept
    {
        if (const auto lst = get_message(sim, x[0]); not lst.empty()) {
            event_number += numeric_cast<i64>(lst.size());

            for (const auto& msg : lst)
                sum_values += msg[0];

            last_value = get_qss_message<1>(lst)[0];
        }

        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, type == observation_type::event_number
                      ? static_cast<real>(event_number)
                    : type == observation_type::last_value ? last_value
                                                           : sum_values };
    }
};

/** Sends a value at each time advance. The input port @c x_value replaces the
 * value of the next outputs. The input port @c x_t replaces the time advance
 * from now: @c 0 sends at once, an infinite value pauses the generator until
 * the next message on @c x_t, a negative or NaN value is ignored. */
struct generator {
    enum : u8 { x_value, x_t };

    /// With @c ta_source_scaled, the time advance is the next value of the
    /// @c source_ta multiplied by @c ta: a factor of a simulation wrapper
    /// changes @c ta, the first real of the parameter, not a source. A source
    /// of exponential law of rate 1 and @c ta = 1 / lambda give Exp(lambda).
    enum class option : u8 {
        ta_use_source,
        value_use_source,
        ta_source_scaled
    };

    input_port     x[2] = {};
    output_port_id y[1] = {};
    static constexpr port_type x_types[] = { port_type::scalar,
                                             port_type::scalar };
    static constexpr port_type y_types[] = { port_type::scalar };

    time sigma = time_domain::infinity;
    time ta{ one };
    real value = zero;

    source_data src_data_ta;    // state of the @c source_ta.
    source_data src_data_value; // state of the @c source_value.
    source      source_ta;
    source      source_value;

    bitflags<option> flags;

    generator() noexcept = default;

    generator(const generator& other) noexcept
      : sigma(other.sigma)
      , ta(other.ta)
      , value(other.value)
      , source_ta(other.source_ta)
      , source_value(other.source_value)
      , flags(other.flags)
    {}

    /// Before calling this function, the @c sigma member is initialized
    /// with
    /// @c params.reals[0] and the @c value member is initialized with
    /// @c params.reals[1].
    status initialize(simulation& sim) noexcept
    {
        if (flags[option::ta_use_source]) {
            sigma = time_domain::infinity;

            if (sim.srcs.initialize_source(*this, source_ta, src_data_ta)
                  .has_error())
                return make_error(
                  simulation_errc::generator_ta_initialization_error);

            sigma = next_source_ta();

            if (time_domain::is_abnormal_duration(sigma))
                return make_error(simulation_errc::ta_abnormal);
        } else {
            if (time_domain::is_abnormal_duration(ta))
                return make_error(simulation_errc::ta_abnormal);

            sigma = ta;
        }

        if (flags[option::value_use_source]) {
            value = zero;

            if (sim.srcs
                  .initialize_source(*this, source_value, src_data_value, 1)
                  .has_error())
                return make_error(
                  simulation_errc::generator_source_initialization_error);

            value = source_value.next();
        }

        return success();
    }

    status finalize(simulation& sim) noexcept
    {
        if (flags[option::ta_use_source])
            irt_check(sim.srcs.finalize_source(source_ta, src_data_ta));

        if (flags[option::value_use_source])
            irt_check(sim.srcs.finalize_source(source_value, src_data_value));

        return success();
    }

    status transition(simulation& sim, time /*t*/, time /*e*/, time r) noexcept
    {
        auto update_source_by_input_port = false;

        // The kernel computes the next date from the date of this transition:
        // an external event keeps the remaining time.
        if (not time_domain::is_zero(r))
            sigma = r;

        if (const auto lst_value = get_message(sim, x[x_value]);
            not lst_value.empty()) {
            for (const auto& msg : lst_value)
                value = msg[0];

            update_source_by_input_port = true;
        }

        if (time_domain::is_zero(r)) {
            if (flags[option::value_use_source] and
                not update_source_by_input_port) {
                if (source_value.is_empty()) {
                    if (const auto ret = sim.srcs.update_source(source_value,
                                                                src_data_value);
                        ret.has_error())
                        return ret.error();
                }

                value = source_value.next();
            }

            if (flags[option::ta_use_source]) {
                if (source_ta.is_empty()) {
                    if (const auto ret = sim.srcs.update_source(source_ta,
                                                                src_data_ta);
                        ret.has_error())
                        return ret.error();
                }

                sigma = next_source_ta();

                if (time_domain::is_abnormal_duration(sigma))
                    return make_error(simulation_errc::ta_abnormal);
            } else {
                sigma = ta;
            }
        }

        if (const auto lst_t = get_message(sim, x[x_t]); not lst_t.empty())
            if (const auto t = get_min_message(lst_t); t >= zero)
                sigma = time_domain::from_real(t);

        if (sigma < time_domain::zero)
            sigma = time_domain::zero;

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        return send_message(sim, y[0], value);
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, value };
    }

private:
    time next_source_ta() noexcept
    {
        const auto next = source_ta.next();
        return flags[option::ta_source_scaled] ? next * ta
                                               : time_domain::from_real(next);
    }
};

struct constant {
    output_port_id y[1] = {};
    static constexpr port_type y_types[] = { port_type::scalar };
    time           sigma;

    enum class init_type : u8 {
        /// A constant value initialized at startup of the simulation.
        /// Use
        /// the
        /// @c default_value.
        constant,

        /// The numbers of incoming connections on all input ports of
        /// the
        /// component. The @c default_value is filled via the component
        /// to
        /// simulation algorithm. Otherwise, the default value is
        /// unmodified.
        incoming_component_all,

        /// The number of outcoming connections on all output ports of
        /// the
        /// component. The @c default_value is filled via the component
        /// to
        /// simulation algorithm. Otherwise, the default value is
        /// unmodified.
        outcoming_component_all,

        /// The number of incoming connections on the nth input port of
        /// the
        /// component. Use the @c port attribute to specify the
        /// identifier
        /// of
        /// the port. The @c default_value is filled via the component
        /// to
        /// simulation algorithm. Otherwise, the default value is
        /// unmodified.
        incoming_component_n,

        /// The number of incoming connections on the nth output ports
        /// of
        /// the
        /// component. Use the @c port attribute to specify the
        /// identifier
        /// of
        /// the port. The @c default_value is filled via the component
        /// to
        /// simulation algorithm. Otherwise, the default value is
        /// unmodified.
        outcoming_component_n,
    };

    static inline constexpr int init_type_count = 5;

    time      offset = time_domain::zero;
    real      value  = 0.0;
    init_type type   = init_type::constant;
    u64       port   = 0;

    constant() noexcept = default;

    constant(const constant& other) noexcept
      : sigma(other.sigma)
      , offset(other.offset)
      , value(other.value)
      , type(other.type)
      , port(other.port)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        if (not std::isfinite(value))
            return make_error(simulation_errc::constant_value_error);

        if (not time_domain::is_finite(offset) or offset < time_domain::zero)
            return make_error(simulation_errc::constant_offset_error);

        sigma = offset;

        return success();
    }

    status transition(simulation& /*sim*/,
                      time /*t*/,
                      time /*e*/,
                      time /*r*/) noexcept
    {
        sigma = time_domain::infinity;

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        return send_message(sim, y[0], value);
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, value };
    }
};

template<std::size_t QssLevel, bool IsMax>
struct abstract_min_max_hold {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    enum class mode_type : u8 { track, hold };

    input_port     x[2] = {};
    output_port_id y[1] = {};
    static constexpr port_type x_types[] = { port_type::qss,
                                             port_type::scalar };

    std::array<real, QssLevel> value;
    real                       extremum;
    time                       sigma;
    mode_type                  mode;

    enum i_port_name : u8 { port_value, port_reset };

    static constexpr bool improves(real v0, real ext) noexcept
    {
        if constexpr (IsMax)
            return v0 > ext;
        else
            return v0 < ext;
    }

    static constexpr bool extremum_reached(real slope) noexcept
    {
        if constexpr (IsMax)
            return slope <= zero;
        else
            return slope >= zero;
    }

    static constexpr bool returning(real v0, real ext, real slope) noexcept
    {
        if constexpr (IsMax)
            return v0 >= ext and slope > zero;
        else
            return v0 <= ext and slope < zero;
    }

    static constexpr bool curvature_admits_extremum(real curv) noexcept
    {
        if constexpr (IsMax)
            return curv < zero; // concave -> internal maximum
        else
            return curv > zero; // convex -> internak minimum
    }

    // -----------------------------------------------------------------------

    abstract_min_max_hold() noexcept = default;

    abstract_min_max_hold(const abstract_min_max_hold& other) noexcept
      : value(other.value)
      , extremum(other.extremum)
      , sigma(other.sigma)
      , mode(other.mode)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);

        if constexpr (IsMax)
            extremum = -std::numeric_limits<real>::infinity();
        else
            extremum = std::numeric_limits<real>::infinity();

        mode  = mode_type::track;
        sigma = time_domain::infinity;

        return success();
    }

    status transition(simulation& sim, time /*t*/, time e, time /*r*/) noexcept
    {
        const auto p_value   = get_message(sim, x[port_value]);
        const auto p_reset   = get_message(sim, x[port_reset]);
        const auto msg_value = not p_value.empty();
        const auto msg_reset = not p_reset.empty();

        msg_value ? update<QssLevel>(value, get_qss_message<QssLevel>(p_value))
                  : update<QssLevel>(value, e);

        if (msg_reset) {
            extremum = value[0];
            mode     = mode_type::track;
            sigma    = time_domain::zero;
            return success();
        }

        if constexpr (QssLevel == 1) {
            if (improves(value[0], extremum)) {
                extremum = value[0];
                sigma    = time_domain::zero;
            } else {
                sigma = time_domain::infinity;
            }
            return success();
        } else {
            if (mode == mode_type::track) {
                extremum = value[0];

                if (extremum_reached(value[1])) {
                    mode  = mode_type::hold;
                    sigma = time_domain::zero;
                } else if (msg_value) {
                    sigma = time_domain::zero;
                } else {
                    if constexpr (QssLevel == 2) {
                        sigma = time_domain::infinity;
                    }
                    if constexpr (QssLevel == 3) {
                        sigma = curvature_admits_extremum(value[2])
                                  ? time_domain::from_real_upward(
                                      -value[1] / (two * value[2]))
                                  : time_domain::infinity;
                    }
                }
            } else {
                if (returning(value[0], extremum, value[1])) {
                    mode     = mode_type::track;
                    extremum = value[0];
                    sigma    = time_domain::zero;
                } else {
                    if constexpr (QssLevel == 2)
                        sigma = compute_wake_up(extremum, value[0], value[1]);
                    if constexpr (QssLevel == 3)
                        sigma = compute_wake_up(extremum, value[0], value[1],
                                                value[2]);
                }
            }
            return success();
        }
    }

    status lambda(simulation& sim) noexcept
    {
        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], extremum);

        if (mode == mode_type::hold)
            return send_message(sim, y[0], extremum);

        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], value[0], value[1]);

        if constexpr (QssLevel == 3)
            return send_message(sim, y[0], value[0], value[1], value[2]);

        return success();
    }

    raw_sample observation(time t, time e) const noexcept
    {
        if constexpr (QssLevel == 1)
            return { t, extremum };

        if (mode == mode_type::hold)
            return { t, extremum };

        if constexpr (QssLevel == 2)
            return qss_observation(value[0], value[1], t, e);

        if constexpr (QssLevel == 3)
            return qss_observation(value[0], value[1], value[2], t, e);

        unreachable();
    }
};

using qss1_max_hold = abstract_min_max_hold<1, true>;
using qss2_max_hold = abstract_min_max_hold<2, true>;
using qss3_max_hold = abstract_min_max_hold<3, true>;
using qss1_min_hold = abstract_min_max_hold<1, false>;
using qss2_min_hold = abstract_min_max_hold<2, false>;
using qss3_min_hold = abstract_min_max_hold<3, false>;

template<std::size_t QssLevel>
struct abstract_sample_hold {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};
    static constexpr port_type y_types[] = { port_type::scalar };

    std::array<real, QssLevel> value;
    real                       sample;
    time                       ts;
    time                       sigma;
    bool                       emit;

    abstract_sample_hold() noexcept = default;

    abstract_sample_hold(const abstract_sample_hold& other) noexcept
      : value(other.value)
      , sample(other.sample)
      , ts(other.ts)
      , sigma(other.sigma)
      , emit(other.emit)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);
        sample = zero;
        emit   = false;
        sigma  = ts;
        return success();
    }

    status transition(simulation& sim, time /*t*/, time e, time r) noexcept
    {
        const auto lst      = get_message(sim, x[0]);
        const auto has      = not lst.empty();
        const auto internal = r <= time_domain::zero;

        // A message at the date of the sampling is read before the sampling:
        // the sample is the received value, not the previous one as with the
        // default confluent transition of Parallel DEVS (internal, then
        // external).
        has ? update<QssLevel>(value, get_qss_message<QssLevel>(lst))
            : update<QssLevel>(value, e);

        if (emit) {
            emit  = false;
            sigma = ts;
        } else if (internal) {
            sample = value[0];
            emit   = true;
            sigma  = time_domain::zero;
        } else {
            sigma = r;
        }
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if (emit)
            return send_message(sim, y[0], sample);
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, sample };
    }
};

using qss1_sample_hold = abstract_sample_hold<1>;
using qss2_sample_hold = abstract_sample_hold<2>;
using qss3_sample_hold = abstract_sample_hold<3>;

struct zero_order_hold {
    input_port     x[1] = {};
    output_port_id y[1] = {};
    static constexpr port_type y_types[] = { port_type::scalar };

    real held;
    time sigma;

    zero_order_hold() noexcept = default;

    zero_order_hold(const zero_order_hold& other) noexcept
      : held(other.held)
      , sigma(other.sigma)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        held  = zero;
        sigma = time_domain::infinity;
        return success();
    }

    status transition(simulation& sim,
                      time /*t*/,
                      time /*e*/,
                      time /*r*/) noexcept
    {
        const auto lst = get_message(sim, x[0]);

        if (not lst.empty()) {
            held  = get_qss_message<1>(lst)[0];
            sigma = time_domain::zero;
        } else {
            sigma = time_domain::infinity;
        }
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        return send_message(sim, y[0], held);
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, held };
    }
};

template<std::size_t QssLevel>
struct abstract_quantizer {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};
    static constexpr port_type y_types[] = { port_type::scalar };

    std::array<real, QssLevel> value;
    real                       q;
    real                       level;
    time                       sigma;
    bool                       emit;

    abstract_quantizer() noexcept = default;

    abstract_quantizer(const abstract_quantizer& other) noexcept
      : value(other.value)
      , q(other.q)
      , level(other.level)
      , sigma(other.sigma)
      , emit(other.emit)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);
        level = std::numeric_limits<real>::quiet_NaN();
        emit  = false;
        sigma = time_domain::infinity;
        return success();
    }

    time next_boundary() const noexcept
    {
        const auto upper = level + q / two;
        const auto lower = level - q / two;

        if constexpr (QssLevel == 1)
            return time_domain::infinity;

        if constexpr (QssLevel == 2)
            return std::min(compute_wake_up(upper, value[0], value[1]),
                            compute_wake_up(lower, value[0], value[1]));
        if constexpr (QssLevel == 3)
            return std::min(
              compute_wake_up(upper, value[0], value[1], value[2]),
              compute_wake_up(lower, value[0], value[1], value[2]));
    }

    status transition(simulation& sim, time /*t*/, time e, time /*r*/) noexcept
    {
        const auto lst = get_message(sim, x[0]);
        const auto has = not lst.empty();

        has ? update<QssLevel>(value, get_qss_message<QssLevel>(lst))
            : update<QssLevel>(value, e);

        // A message at the date of the emission is not lost: the output is
        // computed again from the new value.
        if (emit) {
            emit  = false;
            if (not has) {
                sigma = next_boundary();
                return success();
            }
        }

        auto new_level = q * std::round(value[0] / q);

        // Without message, the quantizer wakes up at the date where the value
        // reaches a boundary. The rounding of this date can stop the value a
        // hair before the boundary: the level changes anyway, else the crossing
        // is lost until the next boundary.
        if (not has and new_level == level)
            new_level = value[0] > level ? level + q : level - q;

        if (not(new_level == level)) {
            level = new_level;
            emit  = true;
            sigma = time_domain::zero;
        } else {
            sigma = next_boundary();
        }
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if (emit)
            return send_message(sim, y[0], level);
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, level };
    }
};

using qss1_quantizer = abstract_quantizer<1>;
using qss2_quantizer = abstract_quantizer<2>;
using qss3_quantizer = abstract_quantizer<3>;

template<std::size_t QssLevel>
struct abstract_integrate_and_fire {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[2] = {};
    output_port_id y[1] = {};
    static constexpr port_type x_types[] = { port_type::qss,
                                             port_type::scalar };
    static constexpr port_type y_types[] = { port_type::scalar };

    std::array<real, QssLevel> value;
    real                       acc;
    real                       theta;
    time                       sigma;
    bool                       fire;

    enum i_port_name : u8 { port_value, port_reset };

    abstract_integrate_and_fire() noexcept = default;

    abstract_integrate_and_fire(
      const abstract_integrate_and_fire& other) noexcept
      : value(other.value)
      , acc(other.acc)
      , theta(other.theta)
      , sigma(other.sigma)
      , fire(other.fire)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);
        acc   = zero;
        fire  = false;
        sigma = time_domain::infinity;
        return success();
    }

    status transition(simulation& sim, time /*t*/, time e, time /*r*/) noexcept
    {
        const auto er = time_domain::to_real(e);

        const auto p_value   = get_message(sim, x[port_value]);
        const auto p_reset   = get_message(sim, x[port_reset]);
        const auto has_value = not p_value.empty();
        const auto has_reset = not p_reset.empty();

        if constexpr (QssLevel == 1)
            acc += value[0] * er;
        if constexpr (QssLevel == 2)
            acc += value[0] * er + value[1] * er * er / two;
        if constexpr (QssLevel == 3)
            acc += value[0] * er + value[1] * er * er / two +
                   value[2] * er * er * er / real(3);

        has_value ? update<QssLevel>(value, get_qss_message<QssLevel>(p_value))
                  : update<QssLevel>(value, e);

        if (has_reset)
            acc = zero;

        if (fire)
            fire = false;

        if (acc >= theta) {
            acc -= theta;
            fire  = true;
            sigma = time_domain::zero;
        } else {
            if constexpr (QssLevel == 1)
                sigma = compute_wake_up(theta, acc, value[0]);
            if constexpr (QssLevel == 2)
                sigma = compute_wake_up(theta, acc, value[0], value[1] / two);
            if constexpr (QssLevel == 3)
                sigma = compute_wake_up(theta, acc, value[0], value[1] / two);
        }
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if (fire)
            return send_message(sim, y[0], one);

        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, acc };
    }
};

using qss1_integrate_and_fire = abstract_integrate_and_fire<1>;
using qss2_integrate_and_fire = abstract_integrate_and_fire<2>;
using qss3_integrate_and_fire = abstract_integrate_and_fire<3>;

template<std::size_t QssLevel>
struct abstract_threshold_crossing {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    enum class side_type : u8 { unknown, above, below };

    input_port     x[2] = {};
    output_port_id y[1] = {};
    static constexpr port_type x_types[] = { port_type::qss,
                                             port_type::scalar };
    static constexpr port_type y_types[] = { port_type::scalar };

    std::array<real, QssLevel> value;
    real                       threshold;
    real                       edge;
    time                       sigma;
    side_type                  side;

    enum i_port_name : u8 { port_value, port_threshold };

    abstract_threshold_crossing() noexcept = default;

    abstract_threshold_crossing(
      const abstract_threshold_crossing& other) noexcept
      : value(other.value)
      , threshold(other.threshold)
      , edge(other.edge)
      , sigma(other.sigma)
      , side(other.side)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);
        edge  = zero;
        side  = side_type::unknown;
        sigma = time_domain::infinity;
        return success();
    }

    time next_crossing() const noexcept
    {
        if constexpr (QssLevel == 1)
            return time_domain::infinity;
        if constexpr (QssLevel == 2)
            return compute_wake_up(threshold, value[0], value[1]);
        if constexpr (QssLevel == 3)
            return compute_wake_up(threshold, value[0], value[1], value[2]);
    }

    status transition(simulation& sim, time /*t*/, time e, time /*r*/) noexcept
    {
        const auto p_value     = get_message(sim, x[port_value]);
        const auto p_threshold = get_message(sim, x[port_threshold]);

        if (not p_threshold.empty())
            threshold = get_qss_message<QssLevel>(p_threshold)[0];

        not p_value.empty()
          ? update<QssLevel>(value, get_qss_message<QssLevel>(p_value))
          : update<QssLevel>(value, e);

        // A message at the date of the emission is not lost: the output is
        // computed again from the new value.
        if (edge != zero) {
            edge  = zero;
            if (p_value.empty() and p_threshold.empty()) {
                sigma = next_crossing();
                return success();
            }
        }

        const auto new_side = (value[0] >= threshold) ? side_type::above
                                                      : side_type::below;

        if (side != side_type::unknown and new_side != side) {
            edge  = (new_side == side_type::above) ? one : -one;
            side  = new_side;
            sigma = time_domain::zero;
        } else {
            side  = new_side;
            sigma = next_crossing();
        }
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if (edge != zero)
            return send_message(sim, y[0], edge);
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, value[0] };
    }
};

using qss1_threshold_crossing = abstract_threshold_crossing<1>;
using qss2_threshold_crossing = abstract_threshold_crossing<2>;
using qss3_threshold_crossing = abstract_threshold_crossing<3>;

template<std::size_t QssLevel>
struct abstract_pwm {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};
    static constexpr port_type y_types[] = { port_type::scalar };

    std::array<real, QssLevel> value;
    real                       period;
    real                       amplitude;
    real                       duty;
    real                       out_level;
    real                       phase_dur;
    time                       sigma;
    bool                       expect_fall;
    bool                       do_emit;

    abstract_pwm() noexcept = default;

    abstract_pwm(const abstract_pwm& other) noexcept
      : value(other.value)
      , period(other.period)
      , amplitude(other.amplitude)
      , duty(other.duty)
      , out_level(other.out_level)
      , phase_dur(other.phase_dur)
      , sigma(other.sigma)
      , expect_fall(other.expect_fall)
      , do_emit(other.do_emit)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);
        duty        = zero;
        out_level   = zero;
        phase_dur   = period;
        expect_fall = false;
        do_emit     = false;
        sigma       = time_domain::zero;
        return success();
    }

    status transition(simulation& sim, time /*t*/, time e, time r) noexcept
    {
        const auto lst      = get_message(sim, x[0]);
        const auto has      = not lst.empty();
        const auto internal = r <= time_domain::zero;

        has ? update<QssLevel>(value, get_qss_message<QssLevel>(lst))
            : update<QssLevel>(value, e);

        if (do_emit) {
            do_emit = false;
            sigma   = time_domain::from_real(phase_dur);
            return success();
        }

        if (not internal) {
            sigma = r;
            return success();
        }

        if (expect_fall) {
            out_level   = zero;
            expect_fall = false;
            phase_dur   = period - duty * period;
        } else {
            duty                = std::clamp(value[0], zero, one);
            const auto on_time  = duty * period;
            const auto off_time = period - on_time;

            if (on_time <= zero) {
                out_level   = zero;
                expect_fall = false;
                phase_dur   = period;
            } else if (off_time <= zero) {
                out_level   = amplitude;
                expect_fall = false;
                phase_dur   = period;
            } else {
                out_level   = amplitude;
                expect_fall = true;
                phase_dur   = on_time;
            }
        }

        do_emit = true;
        sigma   = time_domain::zero;
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if (do_emit)
            return send_message(sim, y[0], out_level);
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, out_level };
    }
};

using qss1_pwm = abstract_pwm<1>;
using qss2_pwm = abstract_pwm<2>;
using qss3_pwm = abstract_pwm<3>;

template<std::size_t QssLevel>
struct abstract_sqrt {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel> value;
    time                       sigma;

    abstract_sqrt() noexcept = default;
    abstract_sqrt(const abstract_sqrt& o) noexcept
      : value(o.value)
      , sigma(o.sigma)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);
        sigma = time_domain::infinity;
        return success();
    }

    status transition(simulation& sim, time, time, time) noexcept
    {
        const auto lst = get_message(sim, x[0]);
        if (not lst.empty()) {
            update<QssLevel>(value, get_qss_message<QssLevel>(lst));
            sigma = time_domain::zero;
        } else
            sigma = time_domain::infinity;
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if (value[0] <= zero)
            return make_error(simulation_errc::abstract_sqrt_input_error);

        const real s = std::sqrt(value[0]);
        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], s);

        const real fp = one / (two * s); // f'(v0)
        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], s, fp * value[1]);
        if constexpr (QssLevel == 3) {
            const real fpp = -one / (four * value[0] * s); // f''(v0)
            return send_message(sim, y[0], s, fp * value[1],
                                fpp * value[1] * value[1] / two +
                                  fp * value[2]);
        }
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, value[0] <= zero ? zero : std::sqrt(value[0]) };
    }
};

using qss1_sqrt = abstract_sqrt<1>;
using qss2_sqrt = abstract_sqrt<2>;
using qss3_sqrt = abstract_sqrt<3>;

template<std::size_t QssLevel>
struct abstract_atan {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel> value;
    time                       sigma;

    abstract_atan() noexcept = default;
    abstract_atan(const abstract_atan& o) noexcept
      : value(o.value)
      , sigma(o.sigma)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);
        sigma = time_domain::infinity;
        return success();
    }

    status transition(simulation& sim, time, time, time) noexcept
    {
        const auto lst = get_message(sim, x[0]);
        if (not lst.empty()) {
            update<QssLevel>(value, get_qss_message<QssLevel>(lst));
            sigma = time_domain::zero;
        } else
            sigma = time_domain::infinity;
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        const real a = std::atan(value[0]);
        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], a);

        const real d  = one + value[0] * value[0];
        const real fp = one / d; // f'(v0)
        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], a, fp * value[1]);
        if constexpr (QssLevel == 3) {
            const real fpp = -two * value[0] / (d * d); // f''(v0)
            return send_message(sim, y[0], a, fp * value[1],
                                fpp * value[1] * value[1] / two +
                                  fp * value[2]);
        }
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, std::atan(value[0]) };
    }
};

using qss1_atan = abstract_atan<1>;
using qss2_atan = abstract_atan<2>;
using qss3_atan = abstract_atan<3>;

template<std::size_t QssLevel>
struct abstract_tan {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel> value;
    time                       sigma;

    abstract_tan() noexcept = default;
    abstract_tan(const abstract_tan& o) noexcept
      : value(o.value)
      , sigma(o.sigma)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);
        sigma = time_domain::infinity;
        return success();
    }

    status transition(simulation& sim, time, time, time) noexcept
    {
        const auto lst = get_message(sim, x[0]);
        if (not lst.empty()) {
            update<QssLevel>(value, get_qss_message<QssLevel>(lst));
            sigma = time_domain::zero;
        } else
            sigma = time_domain::infinity;
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        const real T  = std::tan(value[0]);
        const real fp = one + T * T; // f'(v0) = sec^2 = 1 + tan^2
        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], T);
        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], T, fp * value[1]);
        if constexpr (QssLevel == 3) {
            const real fpp = two * T * fp; // f''(v0) = 2 tan (1 + tan^2)
            return send_message(sim, y[0], T, fp * value[1],
                                fpp * value[1] * value[1] / two +
                                  fp * value[2]);
        }
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, std::tan(value[0]) };
    }
};

using qss1_tan = abstract_tan<1>;
using qss2_tan = abstract_tan<2>;
using qss3_tan = abstract_tan<3>;

template<std::size_t QssLevel>
struct abstract_tanh {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel> value;
    time                       sigma;

    abstract_tanh() noexcept = default;
    abstract_tanh(const abstract_tanh& o) noexcept
      : value(o.value)
      , sigma(o.sigma)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);
        sigma = time_domain::infinity;
        return success();
    }

    status transition(simulation& sim, time, time, time) noexcept
    {
        const auto lst = get_message(sim, x[0]);
        if (not lst.empty()) {
            update<QssLevel>(value, get_qss_message<QssLevel>(lst));
            sigma = time_domain::zero;
        } else
            sigma = time_domain::infinity;
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        const real th = std::tanh(value[0]);
        const real fp = one - th * th; // f'(v0) = 1 - tanh^2
        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], th);
        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], th, fp * value[1]);
        if constexpr (QssLevel == 3) {
            const real fpp = -two * th * fp; // f''(v0) = -2 tanh (1 - tanh^2)
            return send_message(sim, y[0], th, fp * value[1],
                                fpp * value[1] * value[1] / two +
                                  fp * value[2]);
        }
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, std::tanh(value[0]) };
    }
};

using qss1_tanh = abstract_tanh<1>;
using qss2_tanh = abstract_tanh<2>;
using qss3_tanh = abstract_tanh<3>;

template<std::size_t QssLevel>
struct abstract_sigmoid {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel> value;
    time                       sigma;

    abstract_sigmoid() noexcept = default;
    abstract_sigmoid(const abstract_sigmoid& o) noexcept
      : value(o.value)
      , sigma(o.sigma)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);
        sigma = time_domain::infinity;
        return success();
    }

    status transition(simulation& sim, time, time, time) noexcept
    {
        const auto lst = get_message(sim, x[0]);
        if (not lst.empty()) {
            update<QssLevel>(value, get_qss_message<QssLevel>(lst));
            sigma = time_domain::zero;
        } else
            sigma = time_domain::infinity;
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        const real s  = one / (one + std::exp(-value[0]));
        const real fp = s * (one - s); // f'(v0) = s (1 - s)
        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], s);
        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], s, fp * value[1]);
        if constexpr (QssLevel == 3) {
            const real fpp = fp * (one - two * s); // f'' = s(1-s)(1-2s)
            return send_message(sim, y[0], s, fp * value[1],
                                fpp * value[1] * value[1] / two +
                                  fp * value[2]);
        }
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, one / (one + std::exp(-value[0])) };
    }
};

using qss1_sigmoid = abstract_sigmoid<1>;
using qss2_sigmoid = abstract_sigmoid<2>;
using qss3_sigmoid = abstract_sigmoid<3>;

template<std::size_t QssLevel>
struct abstract_division {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[2] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel * 2> values; // [a0,b0, a1,b1, a2,b2]
    time                           sigma;

    enum i_port_name : u8 { port_a, port_b };

    abstract_division() noexcept = default;
    abstract_division(const abstract_division& o) noexcept
      : values(o.values)
      , sigma(o.sigma)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        values.fill(zero);
        sigma = time_domain::infinity;
        return success();
    }

    status transition(simulation& sim, time, time e, time) noexcept
    {
        const auto er = time_domain::to_real(e);

        const auto lst_a = get_message(sim, x[port_a]);
        const auto lst_b = get_message(sim, x[port_b]);
        const auto msg_a = not lst_a.empty();
        const auto msg_b = not lst_b.empty();
        sigma            = time_domain::infinity;

        if (msg_a) {
            const auto& m = get_qss_message<QssLevel>(lst_a);
            sigma         = time_domain::zero;
            values[0]     = m[0];
            if constexpr (QssLevel >= 2)
                values[2 + 0] = m[1];
            if constexpr (QssLevel == 3)
                values[2 + 2 + 0] = m[2];
        }
        if (msg_b) {
            const auto& m = get_qss_message<QssLevel>(lst_b);
            sigma         = time_domain::zero;
            values[1]     = m[0];
            if constexpr (QssLevel >= 2)
                values[2 + 1] = m[1];
            if constexpr (QssLevel == 3)
                values[2 + 2 + 1] = m[2];
        }

        if constexpr (QssLevel == 2) {
            if (not msg_a)
                values[0] += er * values[2 + 0];
            if (not msg_b)
                values[1] += er * values[2 + 1];
        }
        if constexpr (QssLevel == 3) {
            if (not msg_a) {
                values[0] += er * values[2 + 0] + values[2 + 2 + 0] * er * er;
                values[2 + 0] += two * values[2 + 2 + 0] * er;
            }
            if (not msg_b) {
                values[1] += er * values[2 + 1] + values[2 + 2 + 1] * er * er;
                values[2 + 1] += two * values[2 + 2 + 1] * er;
            }
        }
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        const real a0 = values[0];
        const real b0 = values[1];
        if (is_zero(b0))
            return make_error(simulation_errc::abstract_division_by_zero_error);

        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], a0 / b0);

        const real a1 = values[2 + 0];
        const real b1 = values[2 + 1];
        const real c0 = one / b0;
        const real c1 = -b1 / (b0 * b0);
        const real z0 = a0 * c0;
        const real z1 = a1 * c0 + a0 * c1;
        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], z0, z1);
        if constexpr (QssLevel == 3) {
            const real a2 = values[2 + 2 + 0];
            const real b2 = values[2 + 2 + 1];
            const real c2 = b1 * b1 / (b0 * b0 * b0) - b2 / (b0 * b0);
            const real z2 = a0 * c2 + a1 * c1 + a2 * c0;
            return send_message(sim, y[0], z0, z1, z2);
        }
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, is_zero(values[1]) ? std::numeric_limits<real>::infinity()
                                       : values[0] / values[1] };
    }
};

using qss1_division = abstract_division<1>;
using qss2_division = abstract_division<2>;
using qss3_division = abstract_division<3>;

template<std::size_t QssLevel>
struct abstract_atan2 {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[2] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel * 2> values; // [y0,x0, y1,x1, y2,x2]
    time                           sigma;

    enum i_port_name : u8 { port_y, port_x };

    abstract_atan2() noexcept = default;
    abstract_atan2(const abstract_atan2& o) noexcept
      : values(o.values)
      , sigma(o.sigma)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        values.fill(zero);
        sigma = time_domain::infinity;
        return success();
    }

    status transition(simulation& sim, time, time e, time) noexcept
    {
        const auto er = time_domain::to_real(e);

        const auto lst_y = get_message(sim, x[port_y]);
        const auto lst_x = get_message(sim, x[port_x]);
        const auto msg_y = not lst_y.empty();
        const auto msg_x = not lst_x.empty();
        sigma            = time_domain::infinity;

        if (msg_y) {
            const auto& m = get_qss_message<QssLevel>(lst_y);
            sigma         = time_domain::zero;
            values[0]     = m[0];
            if constexpr (QssLevel >= 2)
                values[2 + 0] = m[1];
            if constexpr (QssLevel == 3)
                values[2 + 2 + 0] = m[2];
        }
        if (msg_x) {
            const auto& m = get_qss_message<QssLevel>(lst_x);
            sigma         = time_domain::zero;
            values[1]     = m[0];
            if constexpr (QssLevel >= 2)
                values[2 + 1] = m[1];
            if constexpr (QssLevel == 3)
                values[2 + 2 + 1] = m[2];
        }

        if constexpr (QssLevel == 2) {
            if (not msg_y)
                values[0] += er * values[2 + 0];
            if (not msg_x)
                values[1] += er * values[2 + 1];
        }
        if constexpr (QssLevel == 3) {
            if (not msg_y) {
                values[0] += er * values[2 + 0] + values[2 + 2 + 0] * er * er;
                values[2 + 0] += two * values[2 + 2 + 0] * er;
            }
            if (not msg_x) {
                values[1] += er * values[2 + 1] + values[2 + 2 + 1] * er * er;
                values[2 + 1] += two * values[2 + 2 + 1] * er;
            }
        }
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        const real y0  = values[0];
        const real x0  = values[1];
        const real ang = std::atan2(y0, x0);

        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], ang);

        if (is_zero(x0))
            return send_message(sim, y[0], ang);

        const real y1 = values[2 + 0];
        const real x1 = values[2 + 1];
        const real c0 = one / x0;
        const real c1 = -x1 / (x0 * x0);
        const real u0 = y0 * c0;
        const real u1 = y1 * c0 + y0 * c1;
        const real d  = one + u0 * u0;
        const real gp = one / d;

        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], ang, gp * u1);
        if constexpr (QssLevel == 3) {
            const real y2  = values[2 + 2 + 0];
            const real x2  = values[2 + 2 + 1];
            const real c2  = x1 * x1 / (x0 * x0 * x0) - x2 / (x0 * x0);
            const real u2  = y0 * c2 + y1 * c1 + y2 * c0;
            const real gpp = -two * u0 / (d * d); // g''(u0)
            return send_message(sim, y[0], ang, gp * u1,
                                gpp * u1 * u1 / two + gp * u2);
        }
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, std::atan2(values[0], values[1]) };
    }
};

using qss1_atan2 = abstract_atan2<1>;
using qss2_atan2 = abstract_atan2<2>;
using qss3_atan2 = abstract_atan2<3>;

template<std::size_t QssLevel>
struct abstract_saturation {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    enum class zone : u8 { below, linear, above };

    input_port     x[1] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel> value;
    real                       lower; // parameter
    real                       upper; // parameter
    time                       sigma;
    zone                       z;
    bool                       emit;

    abstract_saturation() noexcept = default;
    abstract_saturation(const abstract_saturation& o) noexcept
      : value(o.value)
      , lower(o.lower)
      , upper(o.upper)
      , sigma(o.sigma)
      , z(o.z)
      , emit(o.emit)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);
        z     = zone::linear;
        emit  = false;
        sigma = time_domain::infinity;
        return success();
    }

    zone classify() const noexcept
    {
        if constexpr (QssLevel == 1) {
            if (value[0] >= upper)
                return zone::above;
            if (value[0] <= lower)
                return zone::below;
            return zone::linear;
        } else {
            if (value[0] > upper)
                return zone::above;
            if (value[0] < lower)
                return zone::below;
            if (value[0] >= upper) // == upper : on tranche par la pente
                return value[1] >= zero ? zone::above : zone::linear;
            if (value[0] <= lower)
                return value[1] <= zero ? zone::below : zone::linear;
            return zone::linear;
        }
    }

    time schedule() const noexcept
    {
        if constexpr (QssLevel == 1)
            return time_domain::infinity;
        else if constexpr (QssLevel == 2) {
            if (z == zone::below)
                return compute_wake_up(lower, value[0], value[1]);
            if (z == zone::above)
                return compute_wake_up(upper, value[0], value[1]);
            return std::min(compute_wake_up(lower, value[0], value[1]),
                            compute_wake_up(upper, value[0], value[1]));
        } else {
            if (z == zone::below)
                return compute_wake_up(lower, value[0], value[1], value[2]);
            if (z == zone::above)
                return compute_wake_up(upper, value[0], value[1], value[2]);
            return std::min(
              compute_wake_up(lower, value[0], value[1], value[2]),
              compute_wake_up(upper, value[0], value[1], value[2]));
        }
    }

    status transition(simulation& sim, time, time e, time) noexcept
    {
        const auto lst = get_message(sim, x[0]);
        const auto has = not lst.empty();
        has ? update<QssLevel>(value, get_qss_message<QssLevel>(lst))
            : update<QssLevel>(value, e);

        // A message at the date of the emission is not lost: the output is
        // computed again from the new value.
        if (emit) {
            emit  = false;
            if (not has) {
                sigma = schedule();
                return success();
            }
        }
        const auto nz = classify();
        if (has or nz != z) {
            z     = nz;
            emit  = true;
            sigma = time_domain::zero;
        } else
            sigma = schedule();
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if (not emit)
            return success();
        if (z == zone::below)
            return send_message(sim, y[0], lower);
        if (z == zone::above)
            return send_message(sim, y[0], upper);
        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], value[0]);
        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], value[0], value[1]);
        if constexpr (QssLevel == 3)
            return send_message(sim, y[0], value[0], value[1], value[2]);
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        const real o = z == zone::below   ? lower
                       : z == zone::above ? upper
                                          : value[0];
        return { t, o };
    }
};

using qss1_saturation = abstract_saturation<1>;
using qss2_saturation = abstract_saturation<2>;
using qss3_saturation = abstract_saturation<3>;

template<std::size_t QssLevel>
struct abstract_dead_zone {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    enum class zone : u8 { below, dead, above };

    input_port     x[1] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel> value;
    real                       lower; // parameter
    real                       upper; // parameter
    time                       sigma;
    zone                       z;
    bool                       emit;

    abstract_dead_zone() noexcept = default;
    abstract_dead_zone(const abstract_dead_zone& o) noexcept
      : value(o.value)
      , lower(o.lower)
      , upper(o.upper)
      , sigma(o.sigma)
      , z(o.z)
      , emit(o.emit)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);
        z     = zone::dead;
        emit  = false;
        sigma = time_domain::infinity;
        return success();
    }

    zone classify() const noexcept
    {
        if constexpr (QssLevel == 1) {
            if (value[0] >= upper)
                return zone::above;
            if (value[0] <= lower)
                return zone::below;
            return zone::dead;
        } else {
            if (value[0] > upper)
                return zone::above;
            if (value[0] < lower)
                return zone::below;
            if (value[0] >= upper)
                return value[1] >= zero ? zone::above : zone::dead;
            if (value[0] <= lower)
                return value[1] <= zero ? zone::below : zone::dead;
            return zone::dead;
        }
    }

    time schedule() const noexcept
    {
        if constexpr (QssLevel == 1)
            return time_domain::infinity;
        else if constexpr (QssLevel == 2) {
            if (z == zone::below)
                return compute_wake_up(lower, value[0], value[1]);
            if (z == zone::above)
                return compute_wake_up(upper, value[0], value[1]);
            return std::min(compute_wake_up(lower, value[0], value[1]),
                            compute_wake_up(upper, value[0], value[1]));
        } else {
            if (z == zone::below)
                return compute_wake_up(lower, value[0], value[1], value[2]);
            if (z == zone::above)
                return compute_wake_up(upper, value[0], value[1], value[2]);
            return std::min(
              compute_wake_up(lower, value[0], value[1], value[2]),
              compute_wake_up(upper, value[0], value[1], value[2]));
        }
    }

    status transition(simulation& sim, time, time e, time) noexcept
    {
        const auto lst = get_message(sim, x[0]);
        const auto has = not lst.empty();
        has ? update<QssLevel>(value, get_qss_message<QssLevel>(lst))
            : update<QssLevel>(value, e);

        // A message at the date of the emission is not lost: the output is
        // computed again from the new value.
        if (emit) {
            emit  = false;
            if (not has) {
                sigma = schedule();
                return success();
            }
        }
        const auto nz = classify();
        if (has or nz != z) {
            z     = nz;
            emit  = true;
            sigma = time_domain::zero;
        } else
            sigma = schedule();
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if (not emit)
            return success();
        if (z == zone::dead)
            return send_message(sim, y[0], zero);

        const real shift = (z == zone::below) ? lower : upper;
        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], value[0] - shift);
        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], value[0] - shift, value[1]);
        if constexpr (QssLevel == 3)
            return send_message(sim, y[0], value[0] - shift, value[1],
                                value[2]);
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        const real o = z == zone::below   ? value[0] - lower
                       : z == zone::above ? value[0] - upper
                                          : zero;
        return { t, o };
    }
};

using qss1_dead_zone = abstract_dead_zone<1>;
using qss2_dead_zone = abstract_dead_zone<2>;
using qss3_dead_zone = abstract_dead_zone<3>;

template<std::size_t QssLevel>
struct abstract_abs {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel> value;
    time                       sigma;
    bool                       positive; // x >= 0 ?
    bool                       emit;

    abstract_abs() noexcept = default;
    abstract_abs(const abstract_abs& o) noexcept
      : value(o.value)
      , sigma(o.sigma)
      , positive(o.positive)
      , emit(o.emit)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);
        positive = true;
        emit     = false;
        sigma    = time_domain::infinity;
        return success();
    }

    bool classify() const noexcept
    {
        if constexpr (QssLevel == 1)
            return value[0] >= zero;
        else {
            if (value[0] > zero)
                return true;
            if (value[0] < zero)
                return false;
            return value[1] >= zero;
        }
    }

    time schedule() const noexcept
    {
        if constexpr (QssLevel == 1)
            return time_domain::infinity;
        else if constexpr (QssLevel == 2)
            return compute_wake_up(zero, value[0], value[1]);
        else
            return compute_wake_up(zero, value[0], value[1], value[2]);
    }

    status transition(simulation& sim, time, time e, time) noexcept
    {
        const auto lst = get_message(sim, x[0]);
        const auto has = not lst.empty();
        has ? update<QssLevel>(value, get_qss_message<QssLevel>(lst))
            : update<QssLevel>(value, e);

        // A message at the date of the emission is not lost: the output is
        // computed again from the new value.
        if (emit) {
            emit  = false;
            if (not has) {
                sigma = schedule();
                return success();
            }
        }
        const auto np = classify();
        if (has or np != positive) {
            positive = np;
            emit     = true;
            sigma    = time_domain::zero;
        } else
            sigma = schedule();
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if (not emit)
            return success();
        const real s = positive ? one : -one;
        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], s * value[0]);
        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], s * value[0], s * value[1]);
        if constexpr (QssLevel == 3)
            return send_message(sim, y[0], s * value[0], s * value[1],
                                s * value[2]);
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, std::abs(value[0]) };
    }
};

using qss1_abs = abstract_abs<1>;
using qss2_abs = abstract_abs<2>;
using qss3_abs = abstract_abs<3>;

template<std::size_t QssLevel>
struct abstract_sign {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};
    static constexpr port_type y_types[] = { port_type::scalar };

    std::array<real, QssLevel> value;
    time                       sigma;
    real                       out; // -1 / 0 / +1
    bool                       emit;

    abstract_sign() noexcept = default;
    abstract_sign(const abstract_sign& o) noexcept
      : value(o.value)
      , sigma(o.sigma)
      , out(o.out)
      , emit(o.emit)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);
        out   = std::numeric_limits<real>::quiet_NaN(); // force first emit
        emit  = false;
        sigma = time_domain::infinity;
        return success();
    }

    real classify() const noexcept
    {
        if (value[0] > zero)
            return one;
        if (value[0] < zero)
            return -one;
        if constexpr (QssLevel >= 2) {
            if (value[1] > zero)
                return one;
            if (value[1] < zero)
                return -one;
        }
        return zero;
    }

    time schedule() const noexcept
    {
        if constexpr (QssLevel == 1)
            return time_domain::infinity;
        else if constexpr (QssLevel == 2)
            return compute_wake_up(zero, value[0], value[1]);
        else
            return compute_wake_up(zero, value[0], value[1], value[2]);
    }

    status transition(simulation& sim, time, time e, time) noexcept
    {
        const auto lst = get_message(sim, x[0]);
        const auto has = not lst.empty();
        has ? update<QssLevel>(value, get_qss_message<QssLevel>(lst))
            : update<QssLevel>(value, e);

        // A message at the date of the emission is not lost: the output is
        // computed again from the new value.
        if (emit) {
            emit  = false;
            if (not has) {
                sigma = schedule();
                return success();
            }
        }
        const auto no = classify();
        if (not(no == out)) { // NaN-safe : true for the first emit
            out   = no;
            emit  = true;
            sigma = time_domain::zero;
        } else
            sigma = schedule();
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if (emit)
            return send_message(sim, y[0], out);
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, out };
    }
};

using qss1_sign = abstract_sign<1>;
using qss2_sign = abstract_sign<2>;
using qss3_sign = abstract_sign<3>;

template<std::size_t QssLevel>
struct abstract_hysteresis {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};
    static constexpr port_type y_types[] = { port_type::scalar };

    std::array<real, QssLevel> value;
    real                       lower;    // param (down threshold)
    real                       upper;    // param (up threshold)
    real                       out_low;  // param
    real                       out_high; // param
    time                       sigma;
    bool                       high;
    bool                       emit;

    abstract_hysteresis() noexcept = default;
    abstract_hysteresis(const abstract_hysteresis& o) noexcept
      : value(o.value)
      , lower(o.lower)
      , upper(o.upper)
      , out_low(o.out_low)
      , out_high(o.out_high)
      , sigma(o.sigma)
      , high(o.high)
      , emit(o.emit)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);
        high  = false;
        emit  = true;
        sigma = time_domain::zero;
        return success();
    }

    time schedule() const noexcept
    {
        if constexpr (QssLevel == 1)
            return time_domain::infinity;
        else if constexpr (QssLevel == 2)
            return high ? compute_wake_up(lower, value[0], value[1])
                        : compute_wake_up(upper, value[0], value[1]);
        else
            return high ? compute_wake_up(lower, value[0], value[1], value[2])
                        : compute_wake_up(upper, value[0], value[1], value[2]);
    }

    status transition(simulation& sim, time, time e, time) noexcept
    {
        const auto lst = get_message(sim, x[0]);
        const auto has = not lst.empty();
        has ? update<QssLevel>(value, get_qss_message<QssLevel>(lst))
            : update<QssLevel>(value, e);

        // A message at the date of the emission is not lost: the output is
        // computed again from the new value.
        if (emit) {
            emit  = false;
            if (not has) {
                sigma = schedule();
                return success();
            }
        }
        bool nh = high;
        if (high) {
            if (value[0] <= lower)
                nh = false;
        } else {
            if (value[0] >= upper)
                nh = true;
        }
        if (nh != high) {
            high  = nh;
            emit  = true;
            sigma = time_domain::zero;
        } else
            sigma = schedule();
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if (emit)
            return send_message(sim, y[0], high ? out_high : out_low);
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, high ? out_high : out_low };
    }
};

using qss1_hysteresis = abstract_hysteresis<1>;
using qss2_hysteresis = abstract_hysteresis<2>;
using qss3_hysteresis = abstract_hysteresis<3>;

template<std::size_t QssLevel, bool IsMax>
struct abstract_min_max {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[2] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel * 2> values; // [a0,b0, a1,b1, a2,b2]
    time                           sigma;
    bool                           sel_a;
    bool                           emit;

    enum i_port_name : u8 { port_a, port_b };

    abstract_min_max() noexcept = default;
    abstract_min_max(const abstract_min_max& o) noexcept
      : values(o.values)
      , sigma(o.sigma)
      , sel_a(o.sel_a)
      , emit(o.emit)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        values.fill(zero);
        sel_a = true;
        emit  = false;
        sigma = time_domain::infinity;
        return success();
    }

    bool select_a() const noexcept
    {
        const real d0 = values[0] - values[1]; // a0 - b0
        if (not is_zero(d0))
            return IsMax ? d0 > zero : d0 < zero;
        if constexpr (QssLevel >= 2) {
            const real d1 = values[2 + 0] - values[2 + 1];
            return IsMax ? d1 >= zero : d1 <= zero;
        }
        return true;
    }

    time schedule() const noexcept
    {
        if constexpr (QssLevel == 1)
            return time_domain::infinity;
        else if constexpr (QssLevel == 2)
            return compute_wake_up(zero, values[0] - values[1],
                                   values[2 + 0] - values[2 + 1]);
        else
            return compute_wake_up(zero, values[0] - values[1],
                                   values[2 + 0] - values[2 + 1],
                                   values[2 + 2 + 0] - values[2 + 2 + 1]);
    }

    status transition(simulation& sim, time, time e, time) noexcept
    {
        const auto er = time_domain::to_real(e);

        const auto lst_a = get_message(sim, x[port_a]);
        const auto lst_b = get_message(sim, x[port_b]);
        const auto msg_a = not lst_a.empty();
        const auto msg_b = not lst_b.empty();

        if (msg_a) {
            const auto& m = get_qss_message<QssLevel>(lst_a);
            values[0]     = m[0];
            if constexpr (QssLevel >= 2)
                values[2 + 0] = m[1];
            if constexpr (QssLevel == 3)
                values[2 + 2 + 0] = m[2];
        }
        if (msg_b) {
            const auto& m = get_qss_message<QssLevel>(lst_b);
            values[1]     = m[0];
            if constexpr (QssLevel >= 2)
                values[2 + 1] = m[1];
            if constexpr (QssLevel == 3)
                values[2 + 2 + 1] = m[2];
        }
        if constexpr (QssLevel == 2) {
            if (not msg_a)
                values[0] += er * values[2 + 0];
            if (not msg_b)
                values[1] += er * values[2 + 1];
        }
        if constexpr (QssLevel == 3) {
            if (not msg_a) {
                values[0] += er * values[2 + 0] + values[2 + 2 + 0] * er * er;
                values[2 + 0] += two * values[2 + 2 + 0] * er;
            }
            if (not msg_b) {
                values[1] += er * values[2 + 1] + values[2 + 2 + 1] * er * er;
                values[2 + 1] += two * values[2 + 2 + 1] * er;
            }
        }

        // A message at the date of the emission is not lost: the output is
        // computed again from the new value.
        if (emit) {
            emit  = false;
            if (not(msg_a or msg_b)) {
                sigma = schedule();
                return success();
            }
        }
        const bool ns = select_a();
        if (msg_a or msg_b or ns != sel_a) {
            sel_a = ns;
            emit  = true;
            sigma = time_domain::zero;
        } else
            sigma = schedule();
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if (not emit)
            return success();
        const std::size_t i = sel_a ? 0u : 1u;
        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], values[i]);
        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], values[i], values[2 + i]);
        if constexpr (QssLevel == 3)
            return send_message(sim, y[0], values[i], values[2 + i],
                                values[2 + 2 + i]);
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, sel_a ? values[0] : values[1] };
    }
};

using qss1_minimum = abstract_min_max<1, false>;
using qss2_minimum = abstract_min_max<2, false>;
using qss3_minimum = abstract_min_max<3, false>;
using qss1_maximum = abstract_min_max<1, true>;
using qss2_maximum = abstract_min_max<2, true>;
using qss3_maximum = abstract_min_max<3, true>;

/** Reduction of the simultaneous messages of one port of a priority model. */
enum class priority_selection : u8 { maximum, minimum, mean };

inline constexpr std::string_view priority_selection_names[] = { "maximum",
                                                                 "minimum",
                                                                 "mean" };

/** Forwards the message of the last emitting source. Simultaneous messages
 * on several ports: the port of the smallest index wins. Simultaneous
 * messages on the same port: they are reduced by the @c selection_type of
 * the port. */
template<std::size_t QssLevel, std::size_t PortNumber>
struct abstract_priority {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");
    static_assert(2 <= PortNumber && PortNumber <= 4, "Only 2, 3 or 4 ports");

    using selection_type = priority_selection;

    input_port     x[PortNumber] = {};
    output_port_id y[1]          = {};

    std::array<selection_type, PortNumber> selections;
    std::array<real, QssLevel>             value;
    time                                   sigma;

    abstract_priority() noexcept = default;

    abstract_priority(const abstract_priority& other) noexcept
      : selections(other.selections)
      , value(other.value)
      , sigma(other.sigma)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);
        sigma = time_domain::infinity;

        return success();
    }

    static bool less(const message& a, const message& b) noexcept
    {
        for (std::size_t i = 0; i != QssLevel; ++i)
            if (a[i] != b[i])
                return a[i] < b[i];

        return false;
    }

    void select(std::span<const message> msgs,
                const selection_type     type) noexcept
    {
        switch (type) {
        case selection_type::minimum: {
            const auto& m = *std::ranges::min_element(msgs, less);
            for (std::size_t i = 0; i != QssLevel; ++i)
                value[i] = m[i];
        } break;

        case selection_type::mean:
            value.fill(zero);
            for (const auto& m : msgs)
                for (std::size_t i = 0; i != QssLevel; ++i)
                    value[i] += m[i];
            for (auto& v : value)
                v /= static_cast<real>(msgs.size());
            break;

        case selection_type::maximum:
        default: {
            const auto& m = *std::ranges::max_element(msgs, less);
            for (std::size_t i = 0; i != QssLevel; ++i)
                value[i] = m[i];
        } break;
        }
    }

    status transition(simulation& sim,
                      time /*t*/,
                      time /*e*/,
                      time /*r*/) noexcept
    {
        for (std::size_t i = 0; i != PortNumber; ++i) {
            const auto lst = get_message(sim, x[i]);

            if (not lst.empty()) {
                select(lst, selections[i]);
                sigma = time_domain::zero;
                return success();
            }
        }

        sigma = time_domain::infinity;
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], value[0]);
        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], value[0], value[1]);
        if constexpr (QssLevel == 3)
            return send_message(sim, y[0], value[0], value[1], value[2]);
        return success();
    }

    raw_sample observation(time t, time e) const noexcept
    {
        if constexpr (QssLevel == 1)
            return { t, value[0] };
        else if constexpr (QssLevel == 2)
            return { t, value[0] + value[1] * time_domain::to_real(e) };
        else {
            const auto er = time_domain::to_real(e);

            return { t, value[0] + value[1] * er + value[2] * er * er };
        }
    }
};

using qss1_priority_2 = abstract_priority<1, 2>;
using qss1_priority_3 = abstract_priority<1, 3>;
using qss1_priority_4 = abstract_priority<1, 4>;
using qss2_priority_2 = abstract_priority<2, 2>;
using qss2_priority_3 = abstract_priority<2, 3>;
using qss2_priority_4 = abstract_priority<2, 4>;
using qss3_priority_2 = abstract_priority<3, 2>;
using qss3_priority_3 = abstract_priority<3, 3>;
using qss3_priority_4 = abstract_priority<3, 4>;

template<std::size_t QssLevel>
struct abstract_wrap {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel> value;
    real                       origin;
    real                       modulo;
    time                       sigma;
    real                       laps;
    bool                       emit;

    abstract_wrap() noexcept = default;
    abstract_wrap(const abstract_wrap& o) noexcept
      : value(o.value)
      , origin(o.origin)
      , modulo(o.modulo)
      , sigma(o.sigma)
      , laps(o.laps)
      , emit(o.emit)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);
        laps  = zero;
        emit  = false;
        sigma = time_domain::infinity;
        return success();
    }

    real current_laps() const noexcept
    {
        return std::floor((value[0] - origin) / modulo);
    }

    time schedule() const noexcept
    {
        if constexpr (QssLevel == 1)
            return time_domain::infinity;
        else {
            const real lo = origin + laps * modulo;
            const real hi = lo + modulo;
            if constexpr (QssLevel == 2)
                return std::min(compute_wake_up(lo, value[0], value[1]),
                                compute_wake_up(hi, value[0], value[1]));
            else
                return std::min(
                  compute_wake_up(lo, value[0], value[1], value[2]),
                  compute_wake_up(hi, value[0], value[1], value[2]));
        }
    }

    status transition(simulation& sim, time, time e, time) noexcept
    {
        const auto lst = get_message(sim, x[0]);
        const auto has = not lst.empty();
        has ? update<QssLevel>(value, get_qss_message<QssLevel>(lst))
            : update<QssLevel>(value, e);

        // A message at the date of the emission is not lost: the output is
        // computed again from the new value.
        if (emit) {
            emit  = false;
            if (not has) {
                sigma = schedule();
                return success();
            }
        }
        const real nl = current_laps();
        if (has or not(nl == laps)) {
            laps  = nl;
            emit  = true;
            sigma = time_domain::zero;
        } else
            sigma = schedule();
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if (not emit)
            return success();
        const real shift = laps * modulo;
        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], value[0] - shift);
        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], value[0] - shift, value[1]);
        if constexpr (QssLevel == 3)
            return send_message(sim, y[0], value[0] - shift, value[1],
                                value[2]);
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, value[0] - laps * modulo };
    }
};

using qss1_wrap = abstract_wrap<1>;
using qss2_wrap = abstract_wrap<2>;
using qss3_wrap = abstract_wrap<3>;

/** The function of its input given by points and linear between them. With QSS2
 * and QSS3, the output is exact and changes its slope at the exact date where
 * the input reaches a point. */
template<std::size_t QssLevel>
struct abstract_table {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[1] = {};
    output_port_id y[1] = {};

    std::array<real, QssLevel> value{};

    lookup_table_id id      = undefined<lookup_table_id>();
    i64             content = 0;                   // parameter
    i32             points  = 0;                   // parameter
    table_outside   outside = table_outside::hold; // parameter

    real output = zero;
    real slope  = zero; ///< Of the table, not of the output.

    i32  segment = 0; ///< Starts at this point, -1 before the first one.
    i32  knot    = 0; ///< The point reached after @c sigma, without message.
    time sigma   = time_domain::infinity;
    bool emit    = false;

    abstract_table() noexcept = default;

    /** A copy finds its table at its initialization. */
    abstract_table(const abstract_table& other) noexcept
      : value(other.value)
      , content(other.content)
      , points(other.points)
      , outside(other.outside)
    {}

    status initialize(simulation& sim) noexcept
    {
        id = undefined<lookup_table_id>();

        const auto table = sim.load_table(content, points);
        if (not table)
            return table.error();

        id = *table;
        value.fill(zero);
        output  = zero;
        slope   = zero;
        segment = 0;
        knot    = 0;
        emit    = false;
        sigma   = time_domain::infinity;

        return success();
    }

    i32 find_segment(const lookup_table& table) const noexcept
    {
        const auto begin = table.xs.begin();
        const auto last  = static_cast<i32>(table.xs.ssize()) - 1;

        auto ret = static_cast<i32>(
          std::upper_bound(begin, table.xs.end(), value[0]) - begin - 1);

        if constexpr (QssLevel >= 2) {
            auto direction = value[1];
            if constexpr (QssLevel == 3)
                if (direction == zero)
                    direction = value[2];

            if (ret >= 0 and value[0] == table.xs[ret] and direction < zero)
                --ret;
        }

        return outside == table_outside::extend ? std::clamp(ret, 0, last - 1)
                                                : ret;
    }

    time date_of(const real threshold) const noexcept
    {
        if constexpr (QssLevel == 2)
            return compute_wake_up(threshold, value[0], value[1]);
        else if constexpr (QssLevel == 3)
            return compute_wake_up(threshold, value[0], value[1], value[2]);
        else
            return time_domain::infinity;
    }

    void schedule(const lookup_table& table) noexcept
    {
        const auto last  = static_cast<i32>(table.xs.ssize()) - 1;
        const auto first = outside == table_outside::extend ? 1 : 0;

        sigma = time_domain::infinity;

        for (const auto i : { segment, segment + 1 }) {
            if (i < first or i > last - first)
                continue;

            if (const auto date = date_of(table.xs[i]); date < sigma) {
                sigma = date;
                knot  = i;
            }
        }
    }

    /// The output and its slope at the current input.
    void read(const lookup_table& table) noexcept
    {
        const auto last = static_cast<i32>(table.xs.ssize()) - 1;

        if (segment < 0 or segment >= last) {
            output = table.ys[segment < 0 ? 0 : last];
            slope  = zero;
            return;
        }

        const auto x0 = table.xs[segment];
        const auto y0 = table.ys[segment];

        slope = (table.ys[segment + 1] - y0) / (table.xs[segment + 1] - x0);

        // From the nearest point: the value of each point is exact.
        output = value[0] == table.xs[segment + 1]
                   ? table.ys[segment + 1]
                   : y0 + slope * (value[0] - x0);
    }

    status transition(simulation& sim, time /*t*/, time e, time /*r*/) noexcept
    {
        const auto* table = sim.tables.try_to_get(id);
        if (not table)
            return make_error(simulation_errc::table_content_error);

        const auto lst = get_message(sim, x[0]);

        if (not lst.empty()) {
            update<QssLevel>(value, get_qss_message<QssLevel>(lst));
        } else {
            update<QssLevel>(value, e);

            if (emit) {
                emit = false;
                schedule(*table);
                return success();
            }

            // The exact abscissa: a rounding error would leave the input
            // before the point and wake up the model again.
            value[0] = table->xs[knot];
        }

        segment = find_segment(*table);
        read(*table);
        emit  = true;
        sigma = time_domain::zero;

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if (not emit)
            return success();

        if constexpr (QssLevel == 1)
            return send_message(sim, y[0], output);
        if constexpr (QssLevel == 2)
            return send_message(sim, y[0], output, slope * value[1]);
        if constexpr (QssLevel == 3)
            return send_message(sim, y[0], output, slope * value[1],
                                slope * value[2]);
    }

    raw_sample observation(time t, time e) const noexcept
    {
        if constexpr (QssLevel == 1)
            return { t, output };
        if constexpr (QssLevel == 2)
            return qss_observation(output, slope * value[1], t, e);
        if constexpr (QssLevel == 3)
            return qss_observation(output, slope * value[1],
                                   two * slope * value[2], t, e);
    }
};

using qss1_table = abstract_table<1>;
using qss2_table = abstract_table<2>;
using qss3_table = abstract_table<3>;

struct abstract_and_check {
    template<typename Iterator>
    bool operator()(Iterator begin, Iterator end) const noexcept
    {
        return std::all_of(
          begin, end, [](const bool value) noexcept { return value == true; });
    }
};

struct abstract_or_check {
    template<typename Iterator>
    bool operator()(Iterator begin, Iterator end) const noexcept
    {
        return std::any_of(
          begin, end, [](const bool value) noexcept { return value == true; });
    }
};

struct abstract_xor_check {
    template<typename Iterator>
    bool operator()(Iterator begin, Iterator end) const noexcept
    {
        return std::count(begin, end, true) % 2 == 1;
    }
};

template<typename AbstractLogicalTester, std::size_t PortNumber>
struct abstract_logical {
    input_port     x[PortNumber];
    output_port_id y[1];
    static constexpr auto x_types = repeat_port_type<PortNumber>(
      port_type::boolean);
    static constexpr port_type y_types[] = { port_type::boolean };

    std::array<bool, PortNumber> values;
    time                         sigma = time_domain::infinity;

    bool is_valid      = true;
    bool value_changed = false;

    abstract_logical() noexcept = default;

    status initialize(simulation& /*sim*/) noexcept
    {
        values.fill(false);

        sigma         = time_domain::infinity;
        is_valid      = false;
        value_changed = false;

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if (value_changed)
            return send_message(sim, y[0], is_valid ? one : zero);

        return success();
    }

    status transition(simulation& sim, time, time, time) noexcept
    {
        const bool old_is_value = is_valid;

        for (sz i = 0; i < PortNumber; ++i)
            if (const auto lst = get_message(sim, x[i]); not lst.empty())
                values[i] = have_true_message(lst);

        AbstractLogicalTester tester{};
        is_valid = tester(std::begin(values), std::end(values));

        if (is_valid != old_is_value) {
            value_changed = true;
            sigma         = time_domain::zero;
        } else {
            value_changed = false;
            sigma         = time_domain::infinity;
        }

        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, is_valid ? one : zero };
    }
};

using logical_and_2 = abstract_logical<abstract_and_check, 2>;
using logical_and_3 = abstract_logical<abstract_and_check, 3>;
using logical_or_2  = abstract_logical<abstract_or_check, 2>;
using logical_or_3  = abstract_logical<abstract_or_check, 3>;
using logical_xor_2 = abstract_logical<abstract_xor_check, 2>;

struct logical_invert {
    input_port     x[1] = {};
    output_port_id y[1] = {};
    static constexpr port_type x_types[] = { port_type::boolean };
    static constexpr port_type y_types[] = { port_type::boolean };

    time sigma         = time_domain::infinity;
    bool value         = false;
    bool value_changed = false;

    logical_invert() noexcept = default;

    status initialize(simulation& /*sim*/) noexcept
    {
        // The output starts true: it is sent at once, the models fed by this
        // inverter start false and would miss it until the input changes.
        sigma         = time_domain::zero;
        value         = false;
        value_changed = true;

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if (value_changed)
            return send_message(sim, y[0], value ? zero : one);

        return success();
    }

    status transition(simulation& sim, time, time, time) noexcept
    {
        value_changed  = false;
        const auto lst = get_message(sim, x[0]);

        if (not lst.empty()) {
            const auto received = have_true_message(lst);
            value_changed       = received != value;
            value               = received;
        }

        sigma = value_changed ? time_domain::zero : time_domain::infinity;
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, value ? zero : one };
    }
};

/** A D flip-flop: @c q takes the value of @c d on a rising edge of @c clk.
 * When @c d and the edge arrive at the same date, @c q takes the value @c d had
 * before this date, as the hold time of an electronic flip-flop: a register
 * fed by its own output through zero delay gates does not race the clock. */
struct logical_d_flipflop {
    input_port                 x[2]      = {};
    output_port_id             y[1]      = {};
    static constexpr port_type x_types[] = { port_type::boolean,
                                             port_type::boolean };
    static constexpr port_type y_types[] = { port_type::boolean };

    enum : u8 { port_d, port_clk };

    time sigma     = time_domain::infinity;
    bool d         = false;
    bool clk       = false;
    bool q         = false;
    bool q_changed = false;

    logical_d_flipflop() noexcept = default;

    status initialize(simulation& /*sim*/) noexcept
    {
        sigma     = time_domain::infinity;
        d         = false;
        clk       = false;
        q         = false;
        q_changed = false;

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        if (q_changed)
            return send_message(sim, y[0], q ? one : zero);

        return success();
    }

    status transition(simulation& sim, time, time, time) noexcept
    {
        q_changed = false;

        if (const auto lst = get_message(sim, x[port_clk]); not lst.empty()) {
            const auto received = have_true_message(lst);
            if (received and not clk) {
                q_changed = q != d;
                q         = d;
            }
            clk = received;
        }

        if (const auto lst = get_message(sim, x[port_d]); not lst.empty())
            d = have_true_message(lst);

        sigma = q_changed ? time_domain::zero : time_domain::infinity;
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, q ? one : zero };
    }
};

/** A memory of 64 KiB addressed bit by bit: q follows the byte at the address
 * a, and d is written at this address on a rising edge of clk if we (write
 * enable) is true. As the D flip-flop, the write uses the address, the data
 * and we before the edge. The bytes are in @c simulation::memories. */
struct logical_memory {
    enum : u8 { port_a = 0, port_d = 16, port_we = 24, port_clk = 25 };

    input_port            x[26]   = {};
    output_port_id        y[8]    = {};
    static constexpr auto x_types = repeat_port_type<26>(port_type::boolean);
    static constexpr auto y_types = repeat_port_type<8>(port_type::boolean);

    memory_id id = undefined<memory_id>();
    source    content; ///< Bytes loaded from address 0 at initialization.
    i32       content_size = 0;
    time      sigma        = time_domain::infinity;
    u16       address      = 0;
    u8        data    = 0;
    u8        out     = 0;
    u8        changed = 0;
    bool      we      = false;
    bool      clk     = false;

    logical_memory() noexcept = default;

    /** A copy has its own bytes, allocated at its initialization. */
    logical_memory(const logical_memory& other) noexcept
      : content(other.content)
      , content_size(other.content_size)
    {}

    status initialize(simulation& sim) noexcept
    {
        auto* bank = sim.memories.try_to_get(id);
        if (not bank) {
            if (not sim.memories.can_alloc(1) and not sim.memories.grow<2, 1>())
                return make_error(simulation_errc::memory_error);

            bank = &sim.memories.alloc();
            id   = sim.memories.get_id(*bank);
        }

        if (not bank->bytes.resize(memory_bank::size))
            return make_error(simulation_errc::memory_error);

        std::fill(bank->bytes.begin(), bank->bytes.end(), u8{ 0 });

        if (content_size < 0 or content_size > memory_bank::size)
            return make_error(simulation_errc::memory_content_error);

        if (content_size > 0)
            irt_check(load_content(sim, *bank));

        // The q outputs start false: the bits of the byte at address 0 are
        // sent at once.
        address = 0;
        data    = 0;
        out     = bank->bytes[0];
        changed = out;
        sigma   = changed ? time_domain::zero : time_domain::infinity;
        we    = false;
        clk   = false;

        return success();
    }

    status load_content(simulation& sim, memory_bank& bank) noexcept
    {
        // finalize_source() clears the source: the model keeps it for
        // parameter_init().
        source      src(content);
        source_data data;
        if (sim.srcs.initialize_source(*this, src, data).has_error())
            return make_error(simulation_errc::memory_content_error);

        for (int i = 0; i < content_size; ++i) {
            if (src.is_empty() and
                sim.srcs.update_source(src, data).has_error())
                return make_error(simulation_errc::memory_content_error);

            const auto value = src.next();
            if (not(value >= 0.0 and value <= 255.0) or
                value != std::floor(value))
                return make_error(simulation_errc::memory_content_error);

            bank.bytes[i] = static_cast<u8>(value);
        }

        return sim.srcs.finalize_source(src, data);
    }

    status lambda(simulation& sim) noexcept
    {
        for (int i = 0; i < 8; ++i)
            if (changed & (1u << i))
                irt_check(
                  send_message(sim, y[i], (out >> i) & 1u ? one : zero));

        return success();
    }

    status transition(simulation& sim, time, time, time) noexcept
    {
        auto* bank = sim.memories.try_to_get(id);
        if (not bank)
            return make_error(simulation_errc::memory_error);

        const auto old_address = address;
        const auto old_data    = data;
        const auto old_we      = we;

        const auto read_bit = [&](const int port, auto& value, const int bit) {
            if (const auto lst = get_message(sim, x[port]); not lst.empty()) {
                using value_type = std::remove_reference_t<decltype(value)>;
                const auto mask  = static_cast<value_type>(1u << bit);
                value            = have_true_message(lst)
                                     ? static_cast<value_type>(value | mask)
                                     : static_cast<value_type>(value & ~mask);
            }
        };

        for (int i = 0; i < 16; ++i)
            read_bit(port_a + i, address, i);
        for (int i = 0; i < 8; ++i)
            read_bit(port_d + i, data, i);

        if (const auto lst = get_message(sim, x[port_we]); not lst.empty())
            we = have_true_message(lst);

        if (const auto lst = get_message(sim, x[port_clk]); not lst.empty()) {
            const auto received = have_true_message(lst);
            if (received and not clk and old_we)
                bank->bytes[old_address] = old_data;
            clk = received;
        }

        const auto value = bank->bytes[address];
        changed          = static_cast<u8>(value ^ out);
        out              = value;

        sigma = changed ? time_domain::zero : time_domain::infinity;
        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, static_cast<real>(out) };
    }
};

/** A clock: false until @c offset, then a rising edge at @c offset and the
 * output toggles every half @c period. */
struct logical_clock {
    output_port_id             y[1]      = {};
    static constexpr port_type y_types[] = { port_type::boolean };

    time period{ one };
    time offset = time_domain::zero;
    time sigma  = time_domain::infinity;
    bool value  = false;

    logical_clock() noexcept = default;

    status initialize(simulation& /*sim*/) noexcept
    {
        if (not time_domain::is_finite(period) or period <= time_domain::zero)
            return make_error(simulation_errc::clock_period_error);

        if (not time_domain::is_finite(offset) or offset < time_domain::zero)
            return make_error(simulation_errc::clock_offset_error);

        value = false;
        sigma = offset;

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        return send_message(sim, y[0], value ? zero : one);
    }

    status transition(simulation& /*sim*/, time, time, time) noexcept
    {
        value = not value;
        sigma = period / two;

        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, value ? one : zero };
    }
};

/** Hierarchical state machine.
 *
 * @note This implementation have the standard restriction for
 * HSM:
 * 1. You can not call Transition from HSM::event_type::enter and
 * HSM::event_type::exit! These event are provided to execute
 * your construction/destruction.
 * 2. You are not allowed to dispatch an event from within an
 * event dispatch. You should queue events if you want such
 * behavior. This restriction is imposed only to prevent the user
 * from creating extremely complicated to trace state machines
 * (which is what we are trying to avoid).
 */
class hierarchical_state_machine
{
public:
    using state_id = u8;
    struct execution;

    static constexpr const u8 max_number_of_state = 254;
    static constexpr const u8 invalid_state_id    = 255;
    static constexpr const u8 max_constants       = 8;

    /// The maximum number of levels of the hierarchy, the top state included.
    static constexpr const u8 max_depth = 8;

    /// Bounds the events of one @c run_to_completion: a cycle of guarded
    /// completion transitions or of null timers is not found by
    /// @c find_error.
    static constexpr const int max_run_to_completion_steps = 65536;

    struct top_state_error {};
    struct next_state_error {};
    struct empty_value_error {};

    constexpr static int event_type_count     = 5;
    constexpr static int variable_count       = 21;
    constexpr static int action_type_count    = 16;
    constexpr static int condition_type_count = 9;

    enum class option : u8 {
        use_source, /**< An action reads @c variable::source, computed by
                       the editor. The simulation does not read it: a
                       wrapper reads its source when it is defined. */
    };

    enum class event_type : u8 {
        enter,
        exit,
        input_changed, /**< HSM receives an expected input
                          message. */
        internal,      /**< HSM move to the next state if @c check()
                          is valid. */
        wake_up,       /**< HSM receives an end of a timer message with
                          or without input message (priority to timer
                          event). */

    };

    enum class variable : u8 {
        none,
        port_0,
        port_1,
        port_2,
        port_3,
        var_i1,
        var_i2,
        var_r1,
        var_r2,
        var_timer,
        constant_i,
        constant_r,
        hsm_constant_0, /**< Real from the HSM component not HSM
                           wrapper. */
        hsm_constant_1,
        hsm_constant_2,
        hsm_constant_3,
        hsm_constant_4,
        hsm_constant_5,
        hsm_constant_6,
        hsm_constant_7,
        source, /**< A value read from external source. The
                    hsm_t::option::use_value must be defined to
                   receives external data. */
    };

    enum class action_type : u8 {
        none,       //!< do nothing.
        set,        //!< port identifer + a variable.
        unset,      //!< port identifier to clear.
        reset,      //!< all port to reset
        output,     //!< port identifier + a variable.
        affect,     //!< x = y
        plus,       //!< x = x + y
        minus,      //!< x = x - y
        negate,     //!< x = -y
        multiplies, //!< x = x * y
        divides,    //!< x = x / y (if y is nul, x equals infinity)
        modulus,    //!< x = x % y (if y is nul, x equals infinity)
        bit_and,    //!< x = x & y (only if y is integer)
        bit_or,     //!< x = x | y (only if y is integer)
        bit_not,    //!< x = !y (only if y is integer)
        bit_xor     //!< x = x ^ y (only if y is integer)
    };

    enum class condition_type : u8 {
        none,  // No condition (always true)
        port,  // Wait a message on port.
        sigma, // Wait a wakup after a `ta(sigma)`.
        equal_to,
        not_equal_to,
        greater,
        greater_equal,
        less,
        less_equal,
    };

    /**
       Action available when state is processed during enter,
       exit or DEVS condition event. @note Only one action (value
       set/unset, devs output, etc.) by action. To perform more
       action, use several states.
     */
    struct state_action {
        variable    var1 = variable::none;
        variable    var2 = variable::none;
        action_type type = action_type::none;

        union {
            i32   i = 0;
            float f;
        } constant;

        /**
         * Assign the @a action_type @a t to the @a this state_action
         * and set the @a var1, @a var2 and @a constant union to the
         * default @a action_type.
         *
         * @param t The type of action to assign.
         */
        void set_default(const action_type t) noexcept;

        void set_setport(variable v1) noexcept;
        void set_unsetport(variable v1) noexcept;
        void set_reset() noexcept;
        void set_output(variable v1, variable v2) noexcept;
        void set_output(variable v1, i32 i) noexcept;
        void set_output(variable v1, float f) noexcept;

        void set_affect(variable v1, variable v2) noexcept;
        void set_affect(variable v1, i32 i) noexcept;
        void set_affect(variable v1, float f) noexcept;
        void set_plus(variable v1, variable v2) noexcept;
        void set_plus(variable v1, i32 i) noexcept;
        void set_plus(variable v1, float f) noexcept;
        void set_minus(variable v1, variable v2) noexcept;
        void set_minus(variable v1, i32 i) noexcept;
        void set_minus(variable v1, float f) noexcept;
        void set_negate(variable v1, variable v2) noexcept;
        void set_multiplies(variable v1, variable v2) noexcept;
        void set_multiplies(variable v1, i32 i) noexcept;
        void set_multiplies(variable v1, float f) noexcept;
        void set_divides(variable v1, variable v2) noexcept;
        void set_divides(variable v1, i32 i) noexcept;
        void set_divides(variable v1, float f) noexcept;
        void set_modulus(variable v1, variable v2) noexcept;
        void set_modulus(variable v1, i32 i) noexcept;
        void set_modulus(variable v1, float f) noexcept;
        void set_bit_and(variable v1, variable v2) noexcept;
        void set_bit_and(variable v1, i32 i) noexcept;
        void set_bit_or(variable v1, variable v2) noexcept;
        void set_bit_or(variable v1, i32 i) noexcept;
        void set_bit_not(variable v1, variable v2) noexcept;
        void set_bit_not(variable v1, i32 i) noexcept;
        void set_bit_xor(variable v1, variable v2) noexcept;
        void set_bit_xor(variable v1, i32 i) noexcept;

        void clear() noexcept;

        constexpr auto operator<=>(const state_action& other) const noexcept
        {
            using cmp_type = std::common_comparison_category_t<
              decltype(var1 <=> other.var1), decltype(var2 <=> other.var2),
              decltype(type <=> other.type),
              decltype(constant.i <=> other.constant.i),
              decltype(constant.f <=> other.constant.f)>;

            if (const auto cmp = var1 <=> other.var1; cmp != 0)
                return cmp_type(cmp);

            if (const auto cmp = var2 <=> other.var2; cmp != 0)
                return cmp_type(cmp);

            if (const auto cmp = type <=> other.type; cmp != 0)
                return cmp_type(cmp);

            if (is_using_i_constant() && other.is_using_i_constant())
                return cmp_type(constant.i <=> other.constant.i);

            if (is_using_r_constant() && other.is_using_r_constant())
                return cmp_type(constant.f <=> other.constant.f);

            return cmp_type::equivalent;
        }

        constexpr bool operator==(const state_action& other) const noexcept
        {
            if (var1 != other.var1 or var2 != other.var2 or type != other.type)
                return false;

            if (is_using_i_constant() and other.is_using_i_constant())
                return constant.i == other.constant.i;

            if (is_using_r_constant() and other.is_using_r_constant())
                return constant.f == other.constant.f;

            return false;
        }

        constexpr bool is_using_i_constant() const noexcept
        {
            return var1 == variable::var_i1 or var1 == variable::var_i2 or
                   var2 == variable::var_i1 or var2 == variable::var_i2;
        }

        constexpr bool is_using_r_constant() const noexcept
        {
            return var1 == variable::var_r1 or var1 == variable::var_r2 or
                   var2 == variable::var_r1 or var2 == variable::var_r2;
        }
    };

    /**
       1. @c value_condition stores the bit for input value
       corresponding to the user request to satisfy the
       condition. @c value_mask stores the bit useful in
       value_condition. If value_mask equal @c 0x0 then, the
       condition is always true. If @c value_mask equals @c 0xff
       the @c value_condition bit are mandatory.
       2. @c condition_state_action stores transition or action
       conditions. Condition can use input port state or
       condition on integer a or b.
     */
    struct condition_action {
        variable       var1 = variable::none;
        variable       var2 = variable::none;
        condition_type type = condition_type::none;

        union {
            i32   i;
            u32   u;
            float f;
        } constant;

        void set(u8 port, u8 mask) noexcept;
        void get(u8& port, u8& mask) const noexcept;

        void set(const std::bitset<4> port, const std::bitset<4> mask) noexcept;
        std::pair<std::bitset<4>, std::bitset<4>> get_bitset() const noexcept;

        void set_timer() noexcept;
        void set_equal_to(variable v1, variable v2) noexcept;
        void set_equal_to(variable v1, i32 i) noexcept;
        void set_equal_to(variable v1, float i) noexcept;
        void set_not_equal_to(variable v1, variable v2) noexcept;
        void set_not_equal_to(variable v1, i32 i) noexcept;
        void set_not_equal_to(variable v1, float i) noexcept;
        void set_greater(variable v1, variable v2) noexcept;
        void set_greater(variable v1, i32 i) noexcept;
        void set_greater(variable v1, float i) noexcept;
        void set_greater_equal(variable v1, variable v2) noexcept;
        void set_greater_equal(variable v1, i32 i) noexcept;
        void set_greater_equal(variable v1, float i) noexcept;
        void set_less(variable v1, variable v2) noexcept;
        void set_less(variable v1, i32 i) noexcept;
        void set_less(variable v1, float i) noexcept;
        void set_less_equal(variable v1, variable v2) noexcept;
        void set_less_equal(variable v1, i32 i) noexcept;
        void set_less_equal(variable v1, float i) noexcept;

        bool check(const std::span<const real, max_constants> c,
                   execution&                                 e) const noexcept;
        void clear() noexcept;

        constexpr auto operator<=>(const condition_action& other) const noexcept
        {
            using cmp_type = std::common_comparison_category_t<
              decltype(var1 <=> other.var1), decltype(var2 <=> other.var2),
              decltype(type <=> other.type),
              decltype(constant.i <=> other.constant.i),
              decltype(constant.f <=> other.constant.f)>;

            if (const auto cmp = var1 <=> other.var1; cmp != 0)
                return cmp_type(cmp);

            if (const auto cmp = var2 <=> other.var2; cmp != 0)
                return cmp_type(cmp);

            if (const auto cmp = type <=> other.type; cmp != 0)
                return cmp_type(cmp);

            if (is_using_i_constant() && other.is_using_i_constant())
                return cmp_type(constant.i <=> other.constant.i);

            if (is_using_r_constant() && other.is_using_r_constant())
                return cmp_type(constant.f <=> other.constant.f);

            return cmp_type::equivalent;
        }

        constexpr bool operator==(const condition_action& other) const noexcept
        {
            if (var1 != other.var1 or var2 != other.var2 or type != other.type)
                return false;

            if (is_using_i_constant() and other.is_using_i_constant())
                return constant.i == other.constant.i;

            if (is_using_r_constant() and other.is_using_r_constant())
                return constant.f == other.constant.f;

            return false;
        }

        constexpr bool is_using_i_constant() const noexcept
        {
            return var1 == variable::var_i1 or var1 == variable::var_i2 or
                   var2 == variable::var_i1 or var2 == variable::var_i2;
        }

        constexpr bool is_using_r_constant() const noexcept
        {
            return var1 == variable::var_r1 or var1 == variable::var_r2 or
                   var2 == variable::var_r1 or var2 == variable::var_r2;
        }
    };

    struct state {
        state() noexcept = default;

        state_action enter_action;
        state_action exit_action;

        state_action     if_action;
        state_action     else_action;
        condition_action condition;

        state_id if_transition   = invalid_state_id;
        state_id else_transition = invalid_state_id;

        state_id super_id = invalid_state_id;
        state_id sub_id   = invalid_state_id;

        bool is_terminal() const noexcept
        {
            return if_transition == invalid_state_id and
                   else_transition == invalid_state_id;
        }
    };

    struct execution {
        i32  i1    = 0;
        i32  i2    = 0;
        real r1    = 0.0;
        real r2    = 0.0;
        time timer = time_domain::infinity;

        /// The remaining durations of the timers of the active states with a
        /// @c condition_type::sigma, indexed by their depth in the hierarchy:
        /// the timer of a super state survives the transitions of its sub
        /// states.
        std::array<time, max_depth> timers = infinite_timers();

        std::array<real, 4> ports; //<! Stores value of input messages in big
                                   //<! endian order. ports[0] is port_3 etc..

        std::array<real, 4> message_values;
        std::array<u8, 4>   message_ports;
        int                 messages = 0;

        source_data src_data;
        source      source_value;

        std::bitset<4> values; //<! Bit storage message available on X port
                               // in big endian.
                               // values[0] stores value of input port_3.

        state_id current_state        = invalid_state_id;
        state_id next_state           = invalid_state_id;
        state_id source_state         = invalid_state_id;
        state_id current_source_state = invalid_state_id;
        state_id previous_state       = invalid_state_id;
        bool     disallow_transition  = false;

        /// A transition tried to send more messages than the buffer holds:
        /// @c start and @c dispatch fail instead of losing them.
        bool message_overflow = false;

        constexpr void push_message(real               value,
                                    std::integral auto port) noexcept
        {
            debug::ensure(
              not(std::cmp_less(port, 0) or std::cmp_greater(port, 4)));

            if (std::cmp_less(port, 0) or std::cmp_greater(port, 4))
                return;

            if (messages >= std::ssize(message_values)) {
                message_overflow = true;
                return;
            }

            message_values[messages] = value;
            message_ports[messages]  = port;
            ++messages;
        }

        void clear() noexcept
        {
            ports.fill(0.0);
            values.reset();

            current_state        = invalid_state_id;
            next_state           = invalid_state_id;
            source_state         = invalid_state_id;
            current_source_state = invalid_state_id;
            previous_state       = invalid_state_id;
            disallow_transition  = false;
            message_overflow     = false;

            messages = 0;
            timers   = infinite_timers();
        }

        void advance_timers(const time elapsed) noexcept
        {
            for (auto& t : timers)
                if (not time_domain::is_infinity(t))
                    t -= elapsed;
        }

        constexpr time next_timer() const noexcept
        {
            return *std::ranges::min_element(timers);
        }

        static constexpr std::array<time, max_depth> infinite_timers() noexcept
        {
            std::array<time, max_depth> ret;
            ret.fill(time_domain::infinity);
            return ret;
        }
    };

    hierarchical_state_machine() noexcept = default;

    //! Initialize the @c execution object from the HSM and start
    //! the automate. During the handle of the automate, @c srcs
    //! may be use to read value from external source buffer.
    //!
    //! @c return @c empty_value_error{} if the external source
    //! fail to update the buffer.
    status start(execution& state, external_source& srcs) noexcept;

    void clear() noexcept
    {
        states = {};

        top_state = invalid_state_id;
    }

    /** Dispatches an event with the UML semantics: the active states,
     * from the deepest one, try to consume the event until one consumes it.
     * A @c wake_up goes only to the deepest active state whose timer is
     * expired.
     *
     * @return @c true if a state consumed the event, an error if the
     * automata is badly defined or if the external source fails to update
     * the buffer.
     */
    expected<bool> dispatch(const event_type e,
                            execution&       exec,
                            external_source& srcs) noexcept;

    /// Return true if the state machine is currently dispatching
    /// an event.
    bool is_dispatching(execution& state) const noexcept;

    /** Runs the machine to completion after a DEVS transition. The completion
     * event of a newly entered state goes first, so the machine is stable when
     * it handles the next expired timer, then the @c input_changed event if
     * @c input_received. The condition of the current state is checked again
     * last, since the timers and the message can change the variables it
     * reads.
     */
    status run_to_completion(execution&       exec,
                             bool             input_received,
                             external_source& srcs) noexcept;

    /** Starts an external UML transition from the dispatching state to
     * @c target: exits the active states up to the least common ancestor,
     * then runs the @c effect. The caller enters the states down to
     * @c target. This function can not be called from enter or exit
     * actions.
     */
    status transition(state_id            target,
                      const state_action& effect,
                      execution&          exec,
                      external_source&    srcs) noexcept;

    /// Set a handler for a state ID. This function will
    /// overwrite the current state handler. \param id state id
    /// from 0 to max_number_of_state \param super_id id of the
    /// super state, if invalid_state_id this is a top state.
    /// Only one state can be a top state. \param sub_id if !=
    /// invalid_state_id this sub state (child state) will be
    /// entered after the state Enter event is executed.
    status set_state(state_id id,
                     state_id super_id = invalid_state_id,
                     state_id sub_id   = invalid_state_id) noexcept;

    /// Resets the state to invalid mode.
    void clear_state(state_id id) noexcept;

    bool is_in_state(execution& state, state_id id) const noexcept;

    //! Handle the @c event_type @event for the @c state_id @c
    //! state. If a underlying action use external source, @c
    //! external_source functions may be use to update the
    //! buffer.
    //!
    //! @c return empty_value_error if the external source fail
    //! to update the buffer.
    expected<bool> handle(const state_id   state,
                          const event_type event,
                          execution&       exec,
                          external_source& srcs) noexcept;

    /// @return The lowest proper ancestor of @c source which is also a proper
    /// ancestor of @c target, or @c invalid_state_id.
    state_id find_lca(state_id source, state_id target) const noexcept;

    /// @return The number of super states of @c id, 0 for the top state.
    int depth_of(state_id id) const noexcept;

    /** Checks the hierarchy before a simulation: a top state, no cycle, at
     * most @c max_depth levels, an initial sub state for each composite
     * state, no transition from or to the top state, and no cycle of
     * completion transitions without guard (a self-transition included).
     *
     * @return The first error or @c simulation_errc::none. Unlike
     * @c check(), it does not call the error callback: an editor can call
     * it at each frame.
     */
    simulation_errc find_error() const noexcept;

    status check() const noexcept
    {
        if (const auto ec = find_error(); ec != simulation_errc::none)
            return make_error(ec);

        return success();
    }

    status on_enter_sub_state(execution& state, external_source& srcs) noexcept;

    void affect_action(const state_action& action, execution& exec) noexcept;

    std::array<state, max_number_of_state> states;

    constexpr bool is_using_source() const noexcept
    {
        return flags[option::use_source];
    }

    //! Return true if at least one action use the
    //! variable::source.
    //!
    //! Linear traversal of all valid states to detect if @c
    //! if_action,
    //! @c else_action, @c enter_action or @c exit_action actions
    //! use a variable::source.
    bool compute_is_using_source() const noexcept;

    //! Return the biggest state index used in the HSM.
    int compute_max_state_used() const noexcept;

    /** @c constants array are real and can be use in the @c
     * state_action or @c condition_action to perform easy
     * initilization and quick test. */
    std::array<real, 8> constants;

    /// The ordinal value of the hsm_component identifier. If defined,
    /// simulation can get state names from component (in modeling
    /// layer).
    u64 parent_id = 0;

    state_id         top_state = invalid_state_id;
    bitflags<option> flags;
};

auto get_hierarchical_state_machine(simulation& sim, hsm_id id) noexcept
  -> expected<hierarchical_state_machine*>;

/// Runs a @c hierarchical_state_machine as a DEVS atomic model. When several
/// messages arrive on the same input port at the same date, the port reads
/// their maximum value, as the QSS models do.
struct hsm_wrapper {
    using hsm      = hierarchical_state_machine;
    using state_id = hsm::state_id;

    input_port     x[4] = {};
    output_port_id y[4] = {};
    static constexpr port_type x_types[] = { port_type::scalar,
                                             port_type::scalar,
                                             port_type::scalar,
                                             port_type::scalar };
    static constexpr port_type y_types[] = { port_type::scalar,
                                             port_type::scalar,
                                             port_type::scalar,
                                             port_type::scalar };

    hsm::execution exec;

    time   sigma;
    hsm_id id = undefined<hsm_id>();

    hsm_wrapper() noexcept;
    hsm_wrapper(const hsm_wrapper& other) noexcept;

    status     initialize(simulation& sim) noexcept;
    status     transition(simulation& sim, time t, time e, time r) noexcept;
    status     lambda(simulation& sim) noexcept;
    status     finalize(simulation& sim) noexcept;
    raw_sample observation(time t, time e) const noexcept;
};

/// A wrapper to an @c embedded_simulation of the @c simulation::sims array.
///
/// This dynamics embeds an experimental design into the current simulation
/// graph: one sub-simulation per combination of the factors values (cross
/// product). After a run, the objective selects the best sub-simulation and
/// the wrapper sends its factors values and its selections results.
///
/// - The results leave the wrapper after the value of the run message, a
///   delay (zero for the until run type where the value is a date).
/// - A selection without observation excludes its sub-simulation from the
///   choice. Without any eligible sub-simulation, for example when no
///   sub-simulation satisfies the epsilon constraints, nothing is sent.
/// - A new factor value on @c x[2..] restarts the sub-simulations at the next
///   run message.
struct simulation_wrapper {
    /** x[0] initializes the sub-simulations, x[1] runs them according to the
     * @c run_type, x[2..] give a new value to each factor (combined with the
     * factor according to its @c factor_type). */
    small_vector<input_port, 12> x;

    /** y[0..] send the factors values of the best sub-simulation, then the
     * results of its selections. */
    small_vector<output_port_id, 12> y;

    static constexpr port_type x_types[] = { port_type::ping, port_type::ping };
    static constexpr port_type x_extra_type                = port_type::scalar;
    static constexpr std::array<port_type, 0> y_types      = {};
    static constexpr port_type                y_extra_type = port_type::scalar;

    /** Identifier of the source of the simulation to run. This
     * identifier references simulation in simulation::sims member. */
    embedded_simulation_id sim_id = {};

    constexpr static inline std::string_view run_type_names[] = {
        "bag", "complete", "during", "time", "until",
    };

    /// Manage the behaviour of the embedded simulation.
    enum class run_type : u8 {
        bag,      ///< Run the simulation for a bag.
        complete, ///< Run until the end of the simulation (time lime or
                  ///< infinity).
        during,   ///< Run for @c real parameter in message or infinity.
        time,     ///< Run the simulation until the time change.
        until,    ///< Run until @c real parameter in message or infinity.
    };

    enum class run_state : u8 {
        uninitialized,
        initialized,
        running,
        finish,
        input_changed
    };

    enum i_port : u8 {
        input_init, ///< Like simulation, a message on this port
                    ///< initialize the simulation (copy parameter into
                    ///< models). Useless wit the @c run_type::complete
                    ///< parameter.
        input_run,  ///< Run the simulation according to the @c run_type
                    ///< parameter.
    };

    time      sigma                 = time_domain::infinity;
    time      observation_time_step{ 0.1 };
    run_type  run                   = run_type::complete;
    run_state state                 = run_state::uninitialized;

    simulation_wrapper() noexcept = default;

    /** Copy ctor does not copy embedded simulation but keep the
     * simulation identifier @c sim_id. */
    simulation_wrapper(const simulation_wrapper& other) noexcept;

    status initialize(simulation& sim) noexcept;
    status transition(simulation& sim, time t, time e, time r) noexcept;
    status lambda(simulation& sim) noexcept;
    status finalize(simulation& sim) noexcept;
};

template<std::size_t PortNumber>
struct accumulator {
    input_port x[2u * PortNumber] = {};
    static constexpr auto x_types            = concat_port_types(
      repeat_port_type<PortNumber>(port_type::boolean),
      repeat_port_type<PortNumber>(port_type::scalar));
    time       sigma;
    real       number;
    real       numbers[PortNumber];

    accumulator() = default;

    accumulator(const accumulator& other) noexcept
      : sigma(other.sigma)
      , number(other.number)
    {
        std::copy_n(other.numbers, std::size(numbers), numbers);
    }

    real watched_value() const noexcept { return number; }

    status initialize(simulation& /*sim*/) noexcept
    {
        number = zero;
        std::fill_n(numbers, PortNumber, zero);

        sigma = time_domain::infinity;

        return success();
    }

    status transition(simulation& sim,
                      time /*t*/,
                      time /*e*/,
                      time /*r`*/) noexcept
    {
        for (size_t i = 0; i != PortNumber; ++i) {
            if (const auto lst = get_message(sim, x[i + PortNumber]);
                not lst.empty()) {
                numbers[i] = get_qss_message<1>(lst)[0];
            }
        }

        for (size_t i = 0; i != PortNumber; ++i)
            if (have_true_message(get_message(sim, x[i])))
                number += numbers[i];

        return success();
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, number };
    }
};

template<std::size_t QssLevel>
struct abstract_cross {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    enum class zone_type : u8 { undefined, up, down };

    input_port     x[2] = {};
    output_port_id y[2] = {};
    static constexpr port_type x_types[] = { port_type::qss,
                                             port_type::scalar };
    static constexpr port_type y_types[] = { port_type::scalar,
                                             port_type::scalar };

    std::array<real, 2>        output_values;
    std::array<real, QssLevel> value;
    real                       threshold = zero;
    time                       sigma;
    zone_type                  zone = zone_type::undefined;

    abstract_cross() noexcept = default;

    abstract_cross(const abstract_cross& other) noexcept
      : output_values(other.output_values)
      , value(other.value)
      , threshold(other.threshold)
      , sigma(other.sigma)
      , zone(other.zone)
    {}

    enum i_port_name : u8 { port_value, port_threshold };
    enum o_port_name : u8 { port_up, port_down };

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);

        sigma = time_domain::infinity;
        zone  = zone_type::undefined;

        return success();
    }

    constexpr zone_type compute_zone(
      [[maybe_unused]] const real old_value) noexcept
    {
        // The value is too close to threshold, for QSS2 and 3 we use
        // the slope or derivative to decide the zone_type otherwise for
        // QSS1 we use the previous value.

        if (std::abs(value[0] - threshold) < 0x1p-30) {
            if constexpr (QssLevel == 1) {
                if (old_value > value[0])
                    return zone_type::down;
                if (old_value < value[0])
                    return zone_type::up;

                // No new value (the internal transition after the output of
                // the zone): the zone stays, otherwise a value that reaches
                // the threshold going down would be sent down then up.
                return zone == zone_type::undefined ? zone_type::up : zone;
            }

            if constexpr (QssLevel >= 2) {
                if (value[1] >= 0)
                    return zone_type::up;
                else
                    return zone_type::down;
            }
        } else {
            if (value[0] >= threshold)
                return zone_type::up;
            else
                return zone_type::down;
        }
    }

    status transition(simulation& sim, time /*t*/, time e, time /*r*/) noexcept
    {
        const auto p_threshold   = get_message(sim, x[port_threshold]);
        const auto p_value       = get_message(sim, x[port_value]);
        const auto msg_threshold = not p_threshold.empty();
        const auto msg_value     = not p_value.empty();

        if (msg_threshold)
            threshold = get_qss_message<QssLevel>(p_threshold)[0];

        const auto old_value = value[0];
        msg_value ? update<QssLevel>(value, get_qss_message<QssLevel>(p_value))
                  : update<QssLevel>(value, e);

        const auto new_zone = compute_zone(old_value);
        if (new_zone != zone) {
            zone  = new_zone;
            sigma = time_domain::zero;
        } else {
            if constexpr (QssLevel == 1)
                sigma = time_domain::infinity;

            if constexpr (QssLevel == 2)
                sigma = compute_wake_up(threshold, value[0], value[1]);

            if constexpr (QssLevel == 3)
                sigma = compute_wake_up(threshold, value[0], value[1],
                                        value[2]);
        }

        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        // A strictly positive time advance is a predicted crossing: the zone
        // is still the old one, the next transition changes it and the
        // output is sent at the same date.
        if (sigma > time_domain::zero)
            return success();

        return zone == zone_type::up
                 ? send_message(sim, y[port_up], output_values[0])
                 : send_message(sim, y[port_down], output_values[1]);
    }

    raw_sample observation(time t, time e) const noexcept
    {
        if constexpr (QssLevel == 1)
            return { t, value[0] };

        if constexpr (QssLevel == 2)
            return qss_observation(value[0], value[1], t, e);

        if constexpr (QssLevel == 3)
            return qss_observation(value[0], value[1], value[2], t, e);

        unreachable();
    }
};

using qss1_cross = abstract_cross<1>;
using qss2_cross = abstract_cross<2>;
using qss3_cross = abstract_cross<3>;

template<std::size_t QssLevel>
struct abstract_flipflop {
    static_assert(1 <= QssLevel && QssLevel <= 3, "Only for Qss1, 2 and 3");

    input_port     x[2] = {};
    output_port_id y[1] = {};
    static constexpr port_type x_types[] = { port_type::qss, port_type::ping };

    std::array<real, QssLevel> value;
    time                       sigma = time_domain::zero;

    enum o_port_name : u8 { port_in, port_event };
    enum i_port_name : u8 { port_out };

    abstract_flipflop() noexcept = default;

    abstract_flipflop(const abstract_flipflop& other) noexcept
      : value(other.value)
      , sigma(other.sigma)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        value.fill(zero);
        value[0] = std::numeric_limits<real>::infinity();

        sigma = time_domain::infinity;

        return success();
    }

    status transition(simulation& sim, time /*t*/, time e, time /*r*/) noexcept
    {
        const auto lst_value   = get_message(sim, x[port_in]);
        const auto lst_event   = get_message(sim, x[port_event]);
        const auto have_values = not lst_value.empty();
        const auto have_event  = not lst_event.empty();

        have_values
          ? update<QssLevel>(value, get_qss_message<QssLevel>(lst_value))
          : update<QssLevel>(value, e);

        sigma = have_event ? time_domain::zero : time_domain::infinity;

        return success();
    }

    /** flipflop send QSS value, slope and derivative if and only if a
     * message was received on @c x[port_in] input port. */
    status lambda(simulation& sim) noexcept
    {

        if (value[0] != std::numeric_limits<real>::infinity()) {
            if constexpr (QssLevel == 1)
                return send_message(sim, y[port_out], value[0]);

            if constexpr (QssLevel == 2)
                return send_message(sim, y[port_out], value[0], value[1]);

            if constexpr (QssLevel == 3)
                return send_message(sim, y[port_out], value[0], value[1],
                                    value[2]);
        }

        return success();
    }

    raw_sample observation(time t, time e) const noexcept
    {
        if constexpr (QssLevel == 1)
            return { t, value[0] };

        if constexpr (QssLevel == 2)
            return qss_observation(value[0], value[1], t, e);

        if constexpr (QssLevel == 3)
            return qss_observation(value[0], value[1], value[2], t, e);

        unreachable();
    }
};

using qss1_flipflop = abstract_flipflop<1>;
using qss2_flipflop = abstract_flipflop<2>;
using qss3_flipflop = abstract_flipflop<3>;

struct time_func {
    output_port_id y[1] = {};
    static constexpr port_type y_types[] = { port_type::scalar };

    enum class function_type : u8 { sine, square, linear };
    constexpr static u8 function_type_count = ordinal(function_type::linear);

    time offset = time_domain::zero;
    time timestep{ 0.01 };
    real value    = 0;
    time sigma;

    function_type function = function_type::linear;

    time_func() noexcept = default;

    time_func(const time_func& other) noexcept
      : offset(other.offset)
      , timestep(other.timestep)
      , value(other.value)
      , function(other.function)
    {}

    real call_function(real t) const noexcept
    {
        constexpr real pi = 3.141592653589793238462643383279502884;

        switch (function) {
        case function_type::sine:
            return std::sin(two * 0.1 * pi * t);
        case function_type::square:
            return t * t;
        case function_type::linear:
            return t;
        default:
            unreachable();
        }
    }

    status initialize(simulation& sim) noexcept
    {
        if (not time_domain::is_finite(offset) or offset < time_domain::zero)
            return make_error(simulation_errc::time_func_offset_error);

        if (not time_domain::is_finite(timestep) or
            timestep <= time_domain::zero)
            return make_error(simulation_errc::time_func_timestep_error);

        // The value is computed for the date of the next output with the
        // expression of the kernel (t + sigma): the output at tn is f(tn).
        sigma = offset;
        value = call_function(
          time_domain::to_real(sim.current_time() + offset));

        return success();
    }

    status transition(simulation& /*sim*/,
                      time t,
                      time /*e*/,
                      time /*r*/) noexcept
    {
        sigma = timestep;
        value = call_function(time_domain::to_real(t + timestep));
        return success();
    }

    status lambda(simulation& sim) noexcept
    {
        return send_message(sim, y[0], value);
    }

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, value };
    }
};

using accumulator_2 = accumulator<2>;

struct queue {
    input_port     x[1] = {};
    output_port_id y[1] = {};
    time           sigma;

    dated_message_id fifo = undefined<dated_message_id>();

    time ta{ one };

    fifo_overflow overflow = fifo_overflow::grow;
    i32           capacity = default_fifo_capacity;

    queue() noexcept = default;

    queue(const queue& other) noexcept
      : sigma(other.sigma)
      , fifo(undefined<dated_message_id>())
      , ta(other.ta)
      , overflow(other.overflow)
      , capacity(other.capacity)
    {}

    status initialize(simulation& /*sim*/) noexcept
    {
        if (ta <= time_domain::zero)
            return make_error(simulation_errc::queue_ta_error);

        if (capacity < 1)
            return make_error(simulation_errc::queue_capacity_error);

        sigma = time_domain::infinity;
        fifo  = undefined<dated_message_id>();

        return success();
    }

    status finalize(simulation& sim) noexcept
    {
        if (auto* ar = sim.dated_messages.try_to_get(fifo)) {
            ar->clear();
            sim.dated_messages.free(*ar);
            fifo = undefined<dated_message_id>();
        }

        return success();
    }

    status transition(simulation& sim, time t, time /*e*/, time /*r*/) noexcept;

    //! Sends the head of the @c fifo: the message with the smallest date.
    status lambda(simulation& sim) noexcept;
};

//! A FIFO queue: the messages leave in the order of arrival. The delay of each
//! message is read in the @c source_ta and a message leaves at the date
//! max(arrival + delay, date of the previous message).
struct dynamic_queue {
    input_port       x[1] = {};
    output_port_id   y[1] = {};
    time             sigma;
    dated_message_id fifo = undefined<dated_message_id>();

    source_data src_data;
    source      source_ta;

    fifo_overflow overflow = fifo_overflow::grow;
    i32           capacity = default_fifo_capacity;

    dynamic_queue() noexcept = default;

    dynamic_queue(const dynamic_queue& other) noexcept
      : sigma(other.sigma)
      , fifo(undefined<dated_message_id>())
      , source_ta(other.source_ta)
      , overflow(other.overflow)
      , capacity(other.capacity)
    {}

    status initialize(simulation& sim) noexcept
    {
        if (capacity < 1)
            return make_error(simulation_errc::queue_capacity_error);

        sigma = time_domain::infinity;
        fifo  = undefined<dated_message_id>();

        irt_check(sim.srcs.initialize_source(*this, source_ta, src_data));

        return success();
    }

    status finalize(simulation& sim) noexcept
    {
        if (auto* ar = sim.dated_messages.try_to_get(fifo); ar) {
            ar->clear();
            sim.dated_messages.free(*ar);
            fifo = undefined<dated_message_id>();
        }

        irt_check(sim.srcs.finalize_source(source_ta, src_data));

        return success();
    }

    status transition(simulation& sim, time t, time /*e*/, time /*r*/) noexcept;

    //! Sends the head of the @c fifo: the message with the smallest date.
    status lambda(simulation& sim) noexcept;
};

//! A queue ordered by date: a message leaves at the date arrival + delay where
//! the delay is read in the @c source_ta. The messages with the same date
//! leave in the order of arrival.
struct priority_queue {
    input_port       x[1] = {};
    output_port_id   y[1] = {};
    time             sigma;
    dated_message_id fifo = undefined<dated_message_id>();

    source_data src_data;
    source      source_ta;

    fifo_overflow overflow = fifo_overflow::grow;
    i32           capacity = default_fifo_capacity;

    priority_queue() noexcept = default;

    priority_queue(const priority_queue& other) noexcept
      : sigma(other.sigma)
      , fifo(undefined<dated_message_id>())
      , source_ta(other.source_ta)
      , overflow(other.overflow)
      , capacity(other.capacity)
    {}

    status initialize(simulation& sim) noexcept
    {
        if (capacity < 1)
            return make_error(simulation_errc::queue_capacity_error);

        irt_check(sim.srcs.initialize_source(*this, source_ta, src_data));

        sigma = time_domain::infinity;
        fifo  = undefined<dated_message_id>();

        return success();
    }

    status finalize(simulation& sim) noexcept
    {
        if (auto* ar = sim.dated_messages.try_to_get(fifo); ar) {
            ar->clear();
            sim.dated_messages.free(*ar);
            fifo = undefined<dated_message_id>();
        }

        irt_check(sim.srcs.finalize_source(source_ta, src_data));

        return success();
    }

    status transition(simulation& sim, time t, time /*e*/, time /*r*/) noexcept;

    //! Sends the head of the @c fifo: the message with the smallest date.
    status lambda(simulation& sim) noexcept;
};

/** A FIFO queue with one server: the G/G/1 queue, M/M/1/K with exponential
 * sources and a capacity of K.
 *
 * The client n arrived at t_n leaves at d_n = max(t_n, d_{n-1}) + S_n
 * (Lindley). The service time S_n is the next value of @c source_ta divided by
 * @c rate: a factor of a simulation wrapper changes the rate, the first real
 * of the parameter, not a source. S_n is read at the arrival of the client:
 * for independent and identically distributed services, the law is the one of
 * a read at the start of the service.
 *
 * The @c fifo stores the clients in the system, its head is the client in
 * service: @c capacity is the maximal number of clients in the system. A
 * client refused with @c fifo_overflow::forget reads no service time. The
 * policies @c fifo_overflow::replace_first and @c fifo_overflow::replace_last
 * change the dates of the next clients and fail the initialization with @c
 * simulation_errc::queue_overflow_error.
 *
 * A message on @c x[1] gives a new rate, finite and positive. It applies to
 * the services not started: the clients waiting keep their draws scaled by
 * the ratio of the rates, the client in service keeps its date. For
 * exponential services, a scaled draw has the law of a draw at the start of
 * the service with the new rate. With several messages in a bag, the
 * greatest rate wins: the order of a bag is not defined.
 *
 * A message of value k on @c x[2] adds k clients, with the value 0, each
 * one with its own service: a projection starts from the number of clients
 * believed present. They arrive before the clients of @c x[0] of the same
 * bag. A value not finite or negative fails with @c
 * simulation_errc::queue_batch_error.
 *
 * The observation is the number of clients in the system. */
struct single_server_queue {
    enum : u8 { x_in, x_rate, x_batch };

    input_port       x[3] = {};
    output_port_id   y[1] = {};
    time             sigma;
    dated_message_id fifo = undefined<dated_message_id>();

    source_data src_data;
    source      source_ta;

    fifo_overflow overflow = fifo_overflow::grow;
    i32           capacity = default_fifo_capacity;
    i32           size     = 0;
    real          rate     = one;

    single_server_queue() noexcept = default;

    single_server_queue(const single_server_queue& other) noexcept
      : sigma(other.sigma)
      , fifo(undefined<dated_message_id>())
      , source_ta(other.source_ta)
      , overflow(other.overflow)
      , capacity(other.capacity)
      , rate(other.rate)
    {}

    status initialize(simulation& sim) noexcept
    {
        if (capacity < 1)
            return make_error(simulation_errc::queue_capacity_error);

        if (overflow == fifo_overflow::replace_first or
            overflow == fifo_overflow::replace_last)
            return make_error(simulation_errc::queue_overflow_error);

        if (not std::isfinite(rate) or rate <= zero)
            return make_error(simulation_errc::queue_ta_error);

        irt_check(sim.srcs.initialize_source(*this, source_ta, src_data));

        sigma = time_domain::infinity;
        fifo  = undefined<dated_message_id>();
        size  = 0;

        return success();
    }

    status finalize(simulation& sim) noexcept
    {
        if (auto* ar = sim.dated_messages.try_to_get(fifo); ar) {
            ar->clear();
            sim.dated_messages.free(*ar);
            fifo = undefined<dated_message_id>();
        }

        irt_check(sim.srcs.finalize_source(source_ta, src_data));

        return success();
    }

    status transition(simulation& sim, time t, time /*e*/, time /*r*/) noexcept;

    //! Sends the head of the @c fifo: the client which ends its service.
    status lambda(simulation& sim) noexcept;

    raw_sample observation(time t, time /*e*/) const noexcept
    {
        return { t, static_cast<real>(size) };
    }
};

template<typename... Ts>
struct type_list {};

/// The dynamics in the order of @c dynamics_type: the ordinal of a type is its
/// index in this list.
using dynamics_list = type_list<qss1_integrator,
                                qss1_multiplier,
                                qss1_cross,
                                qss1_max_hold,
                                qss1_min_hold,
                                qss1_flipflop,
                                qss1_power,
                                qss1_square,
                                qss1_sum_2,
                                qss1_sum_3,
                                qss1_sum_4,
                                qss1_wsum_2,
                                qss1_wsum_3,
                                qss1_wsum_4,
                                qss1_inverse,
                                qss1_compare,
                                qss1_gain,
                                qss1_sin,
                                qss1_cos,
                                qss1_log,
                                qss1_exp,
                                qss1_sample_hold,
                                qss1_quantizer,
                                qss1_integrate_and_fire,
                                qss1_threshold_crossing,
                                qss1_pwm,
                                qss1_abs,
                                qss1_atan,
                                qss1_atan2,
                                qss1_dead_zone,
                                qss1_division,
                                qss1_hysteresis,
                                qss1_maximum,
                                qss1_minimum,
                                qss1_priority_2,
                                qss1_priority_3,
                                qss1_priority_4,
                                qss1_saturation,
                                qss1_sigmoid,
                                qss1_sign,
                                qss1_sqrt,
                                qss1_tan,
                                qss1_tanh,
                                qss1_wrap,
                                qss1_bounded_integrator,
                                qss1_table,
                                qss2_integrator,
                                qss2_multiplier,
                                qss2_cross,
                                qss2_max_hold,
                                qss2_min_hold,
                                qss2_flipflop,
                                qss2_power,
                                qss2_square,
                                qss2_sum_2,
                                qss2_sum_3,
                                qss2_sum_4,
                                qss2_wsum_2,
                                qss2_wsum_3,
                                qss2_wsum_4,
                                qss2_inverse,
                                qss2_compare,
                                qss2_gain,
                                qss2_sin,
                                qss2_cos,
                                qss2_log,
                                qss2_exp,
                                qss2_sample_hold,
                                qss2_quantizer,
                                qss2_integrate_and_fire,
                                qss2_threshold_crossing,
                                qss2_pwm,
                                qss2_abs,
                                qss2_atan,
                                qss2_atan2,
                                qss2_dead_zone,
                                qss2_division,
                                qss2_hysteresis,
                                qss2_maximum,
                                qss2_minimum,
                                qss2_priority_2,
                                qss2_priority_3,
                                qss2_priority_4,
                                qss2_saturation,
                                qss2_sigmoid,
                                qss2_sign,
                                qss2_sqrt,
                                qss2_tan,
                                qss2_tanh,
                                qss2_wrap,
                                qss2_bounded_integrator,
                                qss2_table,
                                qss3_integrator,
                                qss3_multiplier,
                                qss3_cross,
                                qss3_max_hold,
                                qss3_min_hold,
                                qss3_flipflop,
                                qss3_power,
                                qss3_square,
                                qss3_sum_2,
                                qss3_sum_3,
                                qss3_sum_4,
                                qss3_wsum_2,
                                qss3_wsum_3,
                                qss3_wsum_4,
                                qss3_inverse,
                                qss3_compare,
                                qss3_gain,
                                qss3_sin,
                                qss3_cos,
                                qss3_log,
                                qss3_exp,
                                qss3_sample_hold,
                                qss3_quantizer,
                                qss3_integrate_and_fire,
                                qss3_threshold_crossing,
                                qss3_pwm,
                                qss3_abs,
                                qss3_atan,
                                qss3_atan2,
                                qss3_dead_zone,
                                qss3_division,
                                qss3_hysteresis,
                                qss3_maximum,
                                qss3_minimum,
                                qss3_priority_2,
                                qss3_priority_3,
                                qss3_priority_4,
                                qss3_saturation,
                                qss3_sigmoid,
                                qss3_sign,
                                qss3_sqrt,
                                qss3_tan,
                                qss3_tanh,
                                qss3_wrap,
                                qss3_bounded_integrator,
                                qss3_table,
                                counter,
                                queue,
                                dynamic_queue,
                                priority_queue,
                                generator,
                                constant,
                                time_func,
                                accumulator_2,
                                logical_and_2,
                                logical_and_3,
                                logical_or_2,
                                logical_or_3,
                                logical_invert,
                                hsm_wrapper,
                                simulation_wrapper,
                                zero_order_hold,
                                logical_xor_2,
                                logical_d_flipflop,
                                logical_clock,
                                logical_memory,
                                single_server_queue>;

template<typename T, typename... Ts>
consteval int type_list_index(type_list<Ts...>) noexcept
{
    constexpr bool same[] = { std::is_same_v<T, Ts>... };

    for (int i = 0; i != static_cast<int>(sizeof...(Ts)); ++i)
        if (same[i])
            return i;

    return -1;
}

template<typename... Ts>
consteval int type_list_size(type_list<Ts...>) noexcept
{
    return static_cast<int>(sizeof...(Ts));
}

static_assert(type_list_size(dynamics_list{}) == dynamics_type_size(),
              "dynamics_list and dynamics_type must have the same size");

template<typename Dynamics>
concept dynamics = type_list_index<Dynamics>(dynamics_list{}) >= 0;

/// The head of a model: its dynamics follows in its slot of the @c
/// model_store, see @c get_dyn.
struct alignas(alignof(std::max_align_t)) model {
    time          tl     = time_domain::zero;
    time          tn     = time_domain::infinity;
    observer_id   obs_id = observer_id{ 0 };
    u32           handle = invalid_heap_handle;
    dynamics_type type   = dynamics_type::constant;

    // A copy of the head would leave its dynamics behind.
    model() noexcept               = default;
    model(const model&)            = delete;
    model& operator=(const model&) = delete;
};

static_assert(std::is_standard_layout_v<model>,
              "model must be standard-layout");

namespace detail {

inline std::byte* dynamics_storage(model& mdl) noexcept
{
    return reinterpret_cast<std::byte*>(&mdl) + sizeof(model);
}

template<typename Dynamics>
Dynamics* dynamics_after(model& mdl) noexcept
{
    static_assert(alignof(Dynamics) <= alignof(model),
                  "Dynamics alignment too strict");
    return std::launder(reinterpret_cast<Dynamics*>(dynamics_storage(mdl)));
}

template<typename Dynamics>
const Dynamics* dynamics_after(const model& mdl) noexcept
{
    static_assert(alignof(Dynamics) <= alignof(model),
                  "Dynamics alignment too strict");
    return std::launder(reinterpret_cast<const Dynamics*>(
      reinterpret_cast<const std::byte*>(&mdl) + sizeof(model)));
}

} // namespace detail

template<dynamics Dynamics>
static constexpr dynamics_type dynamics_typeof() noexcept
{
    return enum_cast<dynamics_type>(type_list_index<Dynamics>(dynamics_list{}));
}

static_assert(dynamics_typeof<qss1_integrator>() ==
              dynamics_type::qss1_integrator);
static_assert(dynamics_typeof<qss1_wrap>() == dynamics_type::qss1_wrap);
static_assert(dynamics_typeof<qss2_integrator>() ==
              dynamics_type::qss2_integrator);
static_assert(dynamics_typeof<qss2_wrap>() == dynamics_type::qss2_wrap);
static_assert(dynamics_typeof<qss3_integrator>() ==
              dynamics_type::qss3_integrator);
static_assert(dynamics_typeof<qss3_wrap>() == dynamics_type::qss3_wrap);
static_assert(dynamics_typeof<counter>() == dynamics_type::counter);
static_assert(dynamics_typeof<zero_order_hold>() ==
              dynamics_type::zero_order_hold);

namespace detail {

template<typename Ports>
consteval int port_count() noexcept
{
    // The ports of a simulation_wrapper are only known at run time.
    if constexpr (std::is_array_v<Ports>)
        return static_cast<int>(std::extent_v<Ports>);
    else
        return std::numeric_limits<int>::max();
}

template<typename Dynamics>
consteval bool have_one_type_per_port() noexcept
{
    if constexpr (requires { Dynamics::x_types; })
        if constexpr (std::is_array_v<decltype(Dynamics::x)>)
            static_assert(std::size(Dynamics::x_types) ==
                          std::extent_v<decltype(Dynamics::x)>);

    if constexpr (requires { Dynamics::y_types; })
        if constexpr (std::is_array_v<decltype(Dynamics::y)>)
            static_assert(std::size(Dynamics::y_types) ==
                          std::extent_v<decltype(Dynamics::y)>);

    return true;
}

} // namespace detail

static_assert([]<typename... Ts>(type_list<Ts...>) {
    return (detail::have_one_type_per_port<Ts>() and ...);
}(dynamics_list{}));

/** @return the type of the input port @c port of @c Dynamics or @c nullopt if
 * this port does not exist. */
template<typename Dynamics>
constexpr auto get_input_port_type(const int port) noexcept
  -> std::optional<port_type>
{
    if constexpr (not requires { Dynamics::x; }) {
        return std::nullopt;
    } else {
        if (port < 0 or port >= detail::port_count<decltype(Dynamics::x)>())
            return std::nullopt;

        if constexpr (requires { Dynamics::x_types; })
            if (port < std::ssize(Dynamics::x_types))
                return Dynamics::x_types[port];

        if constexpr (requires { Dynamics::x_extra_type; })
            return Dynamics::x_extra_type;
        else
            return port_type::qss;
    }
}

/** @return the type of the output port @c port of @c Dynamics or @c nullopt
 * if this port does not exist. */
template<typename Dynamics>
constexpr auto get_output_port_type(const int port) noexcept
  -> std::optional<port_type>
{
    if constexpr (not requires { Dynamics::y; }) {
        return std::nullopt;
    } else {
        if (port < 0 or port >= detail::port_count<decltype(Dynamics::y)>())
            return std::nullopt;

        if constexpr (requires { Dynamics::y_types; })
            if (port < std::ssize(Dynamics::y_types))
                return Dynamics::y_types[port];

        if constexpr (requires { Dynamics::y_extra_type; })
            return Dynamics::y_extra_type;
        else
            return port_type::qss;
    }
}

namespace detail {

using port_type_function = std::optional<port_type> (*)(int) noexcept;

template<typename... Ts>
constexpr auto make_input_port_types(type_list<Ts...>) noexcept
{
    return std::array<port_type_function, sizeof...(Ts)>{
        &get_input_port_type<Ts>...
    };
}

template<typename... Ts>
constexpr auto make_output_port_types(type_list<Ts...>) noexcept
{
    return std::array<port_type_function, sizeof...(Ts)>{
        &get_output_port_type<Ts>...
    };
}

inline constexpr auto input_port_types = make_input_port_types(dynamics_list{});
inline constexpr auto output_port_types = make_output_port_types(
  dynamics_list{});

} // namespace detail

constexpr auto get_input_port_type(const dynamics_type type,
                                   const int           port) noexcept
  -> std::optional<port_type>
{
    return detail::input_port_types[ordinal(type)](port);
}

constexpr auto get_output_port_type(const dynamics_type type,
                                    const int           port) noexcept
  -> std::optional<port_type>
{
    return detail::output_port_types[ordinal(type)](port);
}

/// One function per dynamics, called through a table indexed by the
/// @c dynamics_type: a single indirect call, as a jump table of a switch, and
/// the body of @c Function stays inlined in each function.
template<typename Model, typename R, typename Function, typename... Args>
struct dynamics_dispatch_table {
    using function_type = R (*)(Model&, Function&, Args&&...) noexcept;

    template<typename... Ts>
    static constexpr auto make(type_list<Ts...>) noexcept
    {
        return std::array<function_type,
                          sizeof...(Ts)>{ +[](Model& mdl, Function& f,
                                              Args&&... args) noexcept -> R {
            using D = std::conditional_t<std::is_const_v<Model>, const Ts, Ts>;
            return std::invoke(f, *detail::dynamics_after<D>(mdl),
                               std::forward<Args>(args)...);
        }... };
    }

    static constexpr auto table = make(dynamics_list{});
};

template<typename Model, typename Function, typename... Args>
constexpr auto dispatch_model(Model& mdl, Function& f, Args&&... args) noexcept
{
    using D = std::conditional_t<std::is_const_v<Model>, const qss1_integrator,
                                 qss1_integrator>;
    using R = std::invoke_result_t<Function&, D&, Args&&...>;
    using T = dynamics_dispatch_table<Model, R, Function, Args...>;

    return T::table[ordinal(mdl.type)](mdl, f, std::forward<Args>(args)...);
}

/// Calls @a f with the dynamics of @a mdl, known to be of type @a type: the
/// type taken from the @c model_id does not wait for the load of the model.
template<typename Function, typename... Args>
constexpr auto dispatch(model&        mdl,
                        dynamics_type type,
                        Function&&    f,
                        Args&&... args) noexcept
{
    using R = std::invoke_result_t<Function&, qss1_integrator&, Args&&...>;
    using T = dynamics_dispatch_table<model, R, Function, Args...>;

    debug::ensure(mdl.type == type);
    return T::table[ordinal(type)](mdl, f, std::forward<Args>(args)...);
}

template<typename Function, typename... Args>
constexpr auto dispatch(const model& mdl, Function&& f, Args&&... args) noexcept
{
    return dispatch_model(mdl, f, std::forward<Args>(args)...);
}

template<typename Function, typename... Args>
constexpr auto dispatch(model& mdl, Function&& f, Args&&... args) noexcept
{
    return dispatch_model(mdl, f, std::forward<Args>(args)...);
}

template<dynamics Dynamics>
Dynamics& get_dyn(model& mdl) noexcept
{
    debug::ensure(dynamics_typeof<Dynamics>() == mdl.type);
    return *detail::dynamics_after<Dynamics>(mdl);
}

template<dynamics Dynamics>
const Dynamics& get_dyn(const model& mdl) noexcept
{
    debug::ensure(dynamics_typeof<Dynamics>() == mdl.type);
    return *detail::dynamics_after<Dynamics>(mdl);
}

/// Starts the lifetime of the dynamics of @a mdl, whose slot is sized for
/// @c Dynamics.
template<dynamics Dynamics, typename... Args>
Dynamics& construct_dyn(model& mdl, Args&&... args) noexcept
{
    debug::ensure(dynamics_typeof<Dynamics>() == mdl.type);
    return *std::construct_at(
      reinterpret_cast<Dynamics*>(detail::dynamics_storage(mdl)),
      std::forward<Args>(args)...);
}

template<dynamics Dynamics>
model& get_model(Dynamics& d) noexcept
{
    return *std::launder(reinterpret_cast<model*>(
      reinterpret_cast<std::byte*>(&d) - sizeof(model)));
}

template<dynamics Dynamics>
const model& get_model(const Dynamics& d) noexcept
{
    return *std::launder(reinterpret_cast<const model*>(
      reinterpret_cast<const std::byte*>(&d) - sizeof(model)));
}

namespace detail {

template<typename... Ts>
constexpr auto make_slot_sizes(type_list<Ts...>) noexcept
{
    return std::array<u32, sizeof...(Ts)>{ static_cast<u32>(
      (model_store::slot_head + sizeof(model) + sizeof(Ts) + 15u) / 16u *
      16u)... };
}

inline constexpr auto slot_sizes = make_slot_sizes(dynamics_list{});

static_assert(model_store::slot_head % alignof(model) == 0,
              "the model and its dynamics must stay aligned in a slot");

static_assert(slot_sizes.size() <= model_store::type_count);
static_assert(model_store::type_bits + model_store::place_bits +
                model_store::generation_bits + model_store::dense_bits ==
              64);

/// The places of a block: a power of two, for a block of 128 KiB at most.
inline constexpr auto block_shifts = [] {
    std::array<u32, slot_sizes.size()> shifts{};
    for (sz i = 0; i < slot_sizes.size(); ++i)
        shifts[i] = static_cast<u32>(std::bit_width(131072u / slot_sizes[i])) -
                    1u;
    return shifts;
}();

inline constexpr std::align_val_t block_alignment{ 64 };

inline sz block_bytes(const u32 type) noexcept
{
    return (sz{ 1 } << block_shifts[type]) * slot_sizes[type];
}

} // namespace detail

inline std::byte* model_store::slot(const u32 type,
                                    const u32 place) const noexcept
{
    const auto shift = detail::block_shifts[type];
    const auto mask  = (1u << shift) - 1u;

    return m_blocks[type][place >> shift] +
           sz{ place & mask } * detail::slot_sizes[type];
}

inline model* model_store::address(const model_id id) const noexcept
{
    return std::launder(
      reinterpret_cast<model*>(slot(type_of(id), place_of(id)) + slot_head));
}

inline bool model_store::add_block(const u32 type) noexcept
{
    auto* block = static_cast<std::byte*>(::operator new(
      detail::block_bytes(type), detail::block_alignment, std::nothrow));
    if (not block)
        return false;

    std::memset(block, 0, detail::block_bytes(type));
    if (not m_blocks[type].emplace_back(block)) {
        ::operator delete(block, detail::block_alignment);
        return false;
    }

    return true;
}

inline bool model_store::ensure_places(const u32 type,
                                       const u32 places) noexcept
{
    const auto blocks = (sz{ places } +
                         (sz{ 1 } << detail::block_shifts[type]) - 1u) >>
                        detail::block_shifts[type];

    while (m_blocks[type].size() < blocks)
        if (not add_block(type))
            return false;

    return true;
}

inline model& model_store::construct(const model_id id) noexcept
{
    const auto type       = type_of(id);
    const auto generation = generation_of(id);
    auto*      p          = slot(type, place_of(id));
    std::memset(p, 0, detail::slot_sizes[type]);
    std::memcpy(p, &id, sizeof(id));
    std::memcpy(p + generation_offset, &generation, sizeof(generation));

    auto* mdl = ::new (static_cast<void*>(p + slot_head)) model;
    mdl->type = static_cast<dynamics_type>(type);
    return *mdl;
}

inline model& model_store::alloc(const dynamics_type type) noexcept
{
    fatal::ensure(can_alloc(1));

    const auto t = static_cast<u32>(ordinal(type));

    u32 place;
    if (not m_free_places[t].empty()) {
        place = m_free_places[t].back();
        m_free_places[t].pop_back();
    } else {
        fatal::ensure(m_used[t] < max_places);
        place = m_used[t]++;
        if ((place >> detail::block_shifts[t]) == m_blocks[t].size())
            fatal::ensure(add_block(t));
    }

    u32 dense;
    if (not m_free_dense.empty()) {
        dense = m_free_dense.back();
        m_free_dense.pop_back();
    } else {
        dense = m_max_used++;
    }

    u32 generation;
    std::memcpy(&generation, slot(t, place) + generation_offset,
                sizeof(generation));

    const auto id  = make_id(t, generation, place, dense);
    m_dense[dense] = id;
    ++m_size;
    return construct(id);
}

inline model* model_store::try_to_get(const model_id id) const noexcept
{
    if (is_undefined(id))
        return nullptr;

    // m_used covers every 8-bit type and stays zero for a type without
    // slots: one test checks the type and the place.
    const auto t     = type_of(id);
    const auto place = place_of(id);
    if (place >= m_used[t])
        return nullptr;

    const auto* p = slot(t, place);
    model_id    stored;
    std::memcpy(&stored, p, sizeof(stored));

    return stored == id ? address(id) : nullptr;
}

inline model_id model_store::get_id(const model& mdl) const noexcept
{
    model_id id;
    std::memcpy(&id, reinterpret_cast<const std::byte*>(&mdl) - slot_head,
                sizeof(id));
    return id;
}

inline void model_store::free(const model_id id) noexcept
{
    if (not try_to_get(id))
        return;

    const auto t     = type_of(id);
    const auto place = place_of(id);
    const auto dense = static_cast<u32>(get_index(id));
    const auto none  = undefined<model_id>();

    const auto next = (generation_of(id) + 1u) & ((1u << generation_bits) - 1u);
    std::memcpy(slot(t, place), &none, sizeof(none));
    std::memcpy(slot(t, place) + generation_offset, &next, sizeof(next));
    m_free_places[t].push_back(place);
    m_dense[dense] = none;
    m_free_dense.push_back(dense);
    --m_size;
}

inline void model_store::free(model& mdl) noexcept { free(get_id(mdl)); }

inline bool model_store::next(model*& mdl) noexcept
{
    const model* c = mdl;
    if (next(c)) {
        mdl = const_cast<model*>(c);
        return true;
    }
    return false;
}

inline bool model_store::next(const model*& mdl) const noexcept
{
    for (u32 i = mdl ? static_cast<u32>(get_index(get_id(*mdl))) + 1u : 0u;
         i < m_max_used; ++i) {
        if (is_defined(m_dense[i])) {
            mdl = address(m_dense[i]);
            return true;
        }
    }
    return false;
}

inline void model_store::clear() noexcept
{
    for (u32 i = 0; i < m_max_used; ++i)
        m_dense[i] = undefined<model_id>();

    m_free_dense.clear();
    for (u32 t = 0; t < type_count; ++t) {
        m_used[t] = 0;
        m_free_places[t].clear();
    }

    m_size     = 0;
    m_max_used = 0;
}

inline void model_store::destroy() noexcept
{
    for (u32 t = 0; t < type_count; ++t) {
        for (auto* block : m_blocks[t])
            ::operator delete(block, detail::block_alignment);
        m_blocks[t].destroy();
        m_used[t] = 0;
        m_free_places[t].destroy();
    }

    m_dense.destroy();
    m_free_dense.destroy();
    m_capacity = 0;
    m_size     = 0;
    m_max_used = 0;
}

inline model_store::model_store(const model_store& other) noexcept
{
    *this = other;
}

inline model_store::model_store(model_store&& other) noexcept
{
    *this = std::move(other);
}

inline model_store& model_store::operator=(const model_store& other) noexcept
{
    if (this == &other)
        return *this;

    clear();
    (void)reserve(other.m_capacity);

    for (u32 t = 0; t < type_count; ++t) {
        m_free_places[t] = other.m_free_places[t];
        m_used[t]        = other.m_used[t];

        if (other.m_used[t] > 0) {
            fatal::ensure(ensure_places(t, other.m_used[t]));

            const auto per_block = u32{ 1 } << detail::block_shifts[t];
            for (u32 first = 0; first < other.m_used[t]; first += per_block)
                std::memcpy(slot(t, first), other.slot(t, first),
                            sz{ std::min(per_block, other.m_used[t] - first) } *
                              detail::slot_sizes[t]);
        }
    }

    for (u32 i = 0; i < other.m_max_used; ++i)
        m_dense[i] = other.m_dense[i];

    m_free_dense = other.m_free_dense;
    m_size       = other.m_size;
    m_max_used   = other.m_max_used;

    return *this;
}

inline model_store& model_store::operator=(model_store&& other) noexcept
{
    if (this == &other)
        return *this;

    destroy();

    m_used = other.m_used;
    for (u32 t = 0; t < type_count; ++t) {
        m_blocks[t]      = std::move(other.m_blocks[t]);
        m_free_places[t] = std::move(other.m_free_places[t]);
    }
    m_dense      = std::move(other.m_dense);
    m_free_dense = std::move(other.m_free_dense);
    m_capacity   = other.m_capacity;
    m_size       = other.m_size;
    m_max_used   = other.m_max_used;

    other.m_used.fill(0);
    other.m_capacity = 0;
    other.m_size     = 0;
    other.m_max_used = 0;

    return *this;
}

template<typename Ar>
void model_store::serialize(Ar& ar) noexcept
{
    const auto io_list = [&](vector<u32>& list) noexcept {
        u32 n = static_cast<u32>(list.size());
        ar(n);
        if constexpr (Ar::is_reader) {
            list.clear();
            if (not ar.ok() or n > max_places) {
                ar.fail();
                return;
            }
            for (u32 i = 0; i < n and ar.ok(); ++i) {
                u32 v = 0;
                ar(v);
                list.push_back(v);
            }
        } else {
            for (auto v : list)
                ar(v);
        }
    };

    u32 capacity = m_capacity, max_used = m_max_used, size = m_size;
    ar(capacity, max_used, size);

    if constexpr (Ar::is_reader) {
        clear();
        // A corrupted capacity must not allocate the whole memory.
        if (not ar.ok() or capacity > max_dense or max_used > capacity or
            size > max_used or
            not ar.can_allocate(static_cast<std::size_t>(capacity) *
                                sizeof(model_id)) or
            not reserve(capacity)) {
            ar.fail();
            return;
        }
    }

    for (u32 i = 0; i < max_used and ar.ok(); ++i) {
        auto id = m_dense[i];
        ar(id);
        m_dense[i] = id;
    }

    io_list(m_free_dense);

    for (u32 t = 0; t < type_count and ar.ok(); ++t) {
        ar(m_used[t]);
        io_list(m_free_places[t]);
    }

    if constexpr (Ar::is_reader) {
        if (not ar.ok())
            return;

        // Each place ever used is alive or free: the blocks are allocated
        // only for counters that agree with the data read.
        u64 alive = 0;
        for (u32 t = 0; t < type_count; ++t) {
            if (m_used[t] < m_free_places[t].size() or
                (m_used[t] > 0 and t >= detail::slot_sizes.size())) {
                ar.fail();
                return;
            }
            for (const auto place : m_free_places[t]) {
                if (place >= m_used[t]) {
                    ar.fail();
                    return;
                }
            }
            alive += m_used[t] - m_free_places[t].size();
        }

        if (alive != size) {
            ar.fail();
            return;
        }

        for (u32 t = 0; t < type_count; ++t) {
            if (m_used[t] > 0 and not ensure_places(t, m_used[t])) {
                ar.fail();
                return;
            }
        }

        m_max_used = max_used;
        m_size     = size;
    }

    // The generations of the free slots: the next identifiers are the ones
    // of the original.
    for (u32 t = 0; t < type_count and ar.ok(); ++t) {
        for (const auto place : m_free_places[t]) {
            auto* head       = slot(t, place) + generation_offset;
            u32   generation = 0;
            std::memcpy(&generation, head, sizeof(generation));
            ar(generation);

            if constexpr (Ar::is_reader) {
                if (generation >= (1u << generation_bits)) {
                    ar.fail();
                    return;
                }
                std::memcpy(head, &generation, sizeof(generation));
            }
        }
    }

    for (u32 i = 0; i < max_used and ar.ok(); ++i) {
        const auto id = m_dense[i];
        if (is_undefined(id))
            continue;

        if constexpr (Ar::is_reader) {
            const auto t = type_of(id);
            if (t >= detail::slot_sizes.size() or place_of(id) >= m_used[t] or
                get_index(id) != i) {
                ar.fail();
                return;
            }
            ar(construct(id));
        } else {
            ar(get(id));
        }
    }
}

// inline expected<message_id> get_input_port(model& src, int port_src)
// noexcept;
//
// inline status get_input_port(model& src, int port_src, message_id*&
// p) noexcept; inline expected<block_node_id> get_output_port(model&
// dst,
//                                                int    port_dst)
//                                                noexcept;
// inline status                  get_output_port(model&          dst,
//                                                int port_dst,
//                                                block_node_id*& p)
//                                                noexcept;

/** @return true if the output port @c o_port_index of a @c mdl_src dynamics
 * can feed the input port @c i_port_index of a @c mdl_dst dynamics. */
constexpr bool is_ports_compatible(const dynamics_type mdl_src,
                                   const int           o_port_index,
                                   const dynamics_type mdl_dst,
                                   const int           i_port_index) noexcept
{
    const auto out = get_output_port_type(mdl_src, o_port_index);
    const auto in  = get_input_port_type(mdl_dst, i_port_index);

    return out.has_value() and in.has_value() and is_convertible(*out, *in);
}

inline bool is_ports_compatible(const model& mdl_src,
                                const int    o_port_index,
                                const model& mdl_dst,
                                const int    i_port_index) noexcept;

/*****************************************************************************
 *
 * simulation
 *
 ****************************************************************************/

template<typename Dynamics>
inline status external_source::initialize_source(Dynamics&    dyn,
                                                 source&      src,
                                                 source_data& data,
                                                 const u64    stream) noexcept
{

    switch (src.type) {
    case source_type::binary_file: {
        if (auto* bin_src = binary_file_sources.try_to_get(
              src.id.binary_file_id))
            return bin_src->init(src, data);

        return make_error(simulation_errc::external_source_binary_file_unknown);
    } break;

    case source_type::constant: {
        if (auto* cst_src = constant_sources.try_to_get(src.id.constant_id))
            return cst_src->init(src, data);

        return make_error(simulation_errc::external_source_constant_unknown);
    } break;

    case source_type::random: {
        const auto& sim = container_of(this, &simulation::srcs);

        if (auto* rnd_src = random_sources.try_to_get(src.id.random_id))
            return rnd_src->init(sim.srcs.seed,
                                 sim.models.get_id(get_model(dyn)), stream, src,
                                 data);

        return make_error(simulation_errc::external_source_random_unknown);

    } break;

    case source_type::text_file: {
        if (auto* txt_src = text_file_sources.try_to_get(src.id.text_file_id))
            return txt_src->init(src, data);

        return make_error(simulation_errc::external_source_text_file_unknown);
    } break;
    }

    unreachable();
}

inline status external_source::restore_source(source&      src,
                                              source_data& data) noexcept
{
    switch (src.type) {
    case source_type::binary_file: {
        if (auto* bin_src = binary_file_sources.try_to_get(
              src.id.binary_file_id))
            return bin_src->restore(src, data);

        return make_error(simulation_errc::external_source_binary_file_unknown);
    } break;

    case source_type::constant: {
        if (auto* cst_src = constant_sources.try_to_get(src.id.constant_id))
            return cst_src->restore(src, data);

        return make_error(simulation_errc::external_source_constant_unknown);
    } break;

    case source_type::random: {
        if (auto* rnd_src = random_sources.try_to_get(src.id.random_id))
            return rnd_src->restore(src, data);

        return make_error(simulation_errc::external_source_random_unknown);

    } break;

    case source_type::text_file: {
        if (auto* txt_src = text_file_sources.try_to_get(src.id.text_file_id))
            return txt_src->restore(src, data);

        return make_error(simulation_errc::external_source_text_file_unknown);
    } break;
    }

    unreachable();
}

inline status external_source::update_source(source&      src,
                                             source_data& data) noexcept
{
    switch (src.type) {
    case source_type::binary_file: {
        if (auto* bin_src = binary_file_sources.try_to_get(
              src.id.binary_file_id))
            return bin_src->update(src, data);

        return make_error(simulation_errc::external_source_binary_file_unknown);
    } break;

    case source_type::constant: {
        if (auto* cst_src = constant_sources.try_to_get(src.id.constant_id))
            return cst_src->update(src, data);

        return make_error(simulation_errc::external_source_constant_unknown);
    } break;

    case source_type::random: {
        if (auto* rnd_src = random_sources.try_to_get(src.id.random_id))
            return rnd_src->update(src, data);

        return make_error(simulation_errc::external_source_random_unknown);

    } break;

    case source_type::text_file: {
        if (auto* txt_src = text_file_sources.try_to_get(src.id.text_file_id))
            return txt_src->update(src, data);

        return make_error(simulation_errc::external_source_text_file_unknown);
    } break;
    }

    unreachable();
}

inline status external_source::finalize_source(source&      src,
                                               source_data& data) noexcept
{
    switch (src.type) {
    case source_type::binary_file: {
        if (auto* bin_src = binary_file_sources.try_to_get(
              src.id.binary_file_id))
            return bin_src->finalize(src, data);

        return make_error(simulation_errc::external_source_binary_file_unknown);
    } break;

    case source_type::constant: {
        if (auto* cst_src = constant_sources.try_to_get(src.id.constant_id))
            return cst_src->finalize(src, data);

        return make_error(simulation_errc::external_source_constant_unknown);
    } break;

    case source_type::random: {
        if (auto* rnd_src = random_sources.try_to_get(src.id.random_id))
            return rnd_src->finalize(src, data);

        return make_error(simulation_errc::external_source_random_unknown);

    } break;

    case source_type::text_file: {
        if (auto* txt_src = text_file_sources.try_to_get(src.id.text_file_id))
            return txt_src->finalize(src, data);

        return make_error(simulation_errc::external_source_text_file_unknown);
    } break;
    }

    unreachable();
}

//! observer

inline status send_message(simulation&    sim,
                           output_port_id output_port,
                           real           r1,
                           real           r2,
                           real           r3) noexcept
{
    if (sim.output_ports.try_to_get(output_port)) {
        if ((not sim.active_output_ports.can_alloc(1) and
             not sim.active_output_ports.grow<3, 2>()) or
            (not sim.active_output_messages.can_alloc(1) and
             not sim.active_output_messages.grow<3, 2>()))
            return make_error(simulation_errc::emitting_output_ports_full);

        // Two parallel arrays: an output port can send several messages in the
        // same step (a Parallel DEVS bag) and the counting pass of
        // simulation::run reads only the dense array of the ports.
        sim.active_output_ports.push_back(output_port);
        sim.active_output_messages.push_back(message{ r1, r2, r3 });
    }

    return success();
}

inline constexpr auto get_message(simulation&       sim,
                                  const input_port& port) noexcept
  -> std::span<message>
{
    debug::ensure(port.size == port.capacity);
    debug::ensure(port.position + port.size <= sim.message_buffer.size());

    return std::span(sim.message_buffer.data() + port.position, port.size);
}

template<size_t QssLevel>
inline auto get_qss_message(std::span<const message> msgs) noexcept
  -> const message&
{
    debug::ensure(not msgs.empty());

    if (msgs.empty()) {
        constexpr static const message msg_empty{};
        return msg_empty;
    }

    if (msgs.size() == 1) {
        return msgs.front();
    }

    if constexpr (QssLevel == 1)
        return *std::max_element(
          msgs.begin(), msgs.end(),
          [](const auto& a, const auto& b) noexcept -> bool {
              return a[0] < b[0];
          });

    if constexpr (QssLevel == 2)
        return *std::max_element(
          msgs.begin(), msgs.end(),
          [](const auto& a, const auto& b) noexcept -> bool {
              if (a[0] < b[0])
                  return true;

              if (a[0] == b[0])
                  return a[1] < b[1];

              return false;
          });

    if constexpr (QssLevel == 3)
        return *std::max_element(
          msgs.begin(), msgs.end(),
          [](const auto& a, const auto& b) noexcept -> bool {
              if (a[0] < b[0])
                  return true;

              if (a[0] == b[0]) {
                  if (a[1] < b[1])
                      return true;

                  if (a[1] == b[1])
                      return a[2] < b[2];
              }

              return false;
          });
}

constexpr inline auto get_min_message(std::span<const message> msgs) noexcept
  -> real
{
    return msgs.empty() ? zero : (*std::ranges::min_element(msgs))[0];
}

/**
 * Get an @a hierarchical_state_machine pointer from the
 * @a hierarchical_state_machine::exec::id index in the
 * simulation @a hsms data_array.
 *
 * @return @a the pointer or a new error @c
 * simulation::hsms_error{} @a unknown_error{} and e_ulong_id{
 * idx }.
 */
inline auto get_hierarchical_state_machine(simulation&  sim,
                                           const hsm_id id) noexcept
  -> expected<hierarchical_state_machine*>
{
    if (auto* hsm = sim.hsms.try_to_get(id))
        return hsm;

    return make_error(simulation_errc::hsm_unknown);
}

//
// template<typename A>
// heap<A>
//

template<typename A>
constexpr std::size_t heap<A>::buffer_bytes(const u32 cap) noexcept
{
    return static_cast<std::size_t>(cap) *
           (sizeof(entry) + sizeof(model_id) + sizeof(u32));
}

template<typename A>
constexpr heap<A>::heap(clamped_value<int, 512, INT_MAX> pcapacity) noexcept
{
    reserve(pcapacity.value());
}

template<typename A>
constexpr heap<A>::heap(const heap<A>& other) noexcept
{
    if (other.capacity > 0 and reserve(other.capacity)) {
        std::copy_n(other.m_entries, other.m_size, m_entries);
        std::copy_n(other.m_ids, other.max_size, m_ids);
        std::copy_n(other.m_pos, other.max_size, m_pos);

        m_size    = other.m_size;
        max_size  = other.max_size;
        free_list = other.free_list;
    }
}

template<typename A>
constexpr heap<A>::heap(heap<A>&& other) noexcept
  : m_entries(std::exchange(other.m_entries, nullptr))
  , m_ids(std::exchange(other.m_ids, nullptr))
  , m_pos(std::exchange(other.m_pos, nullptr))
  , m_size(std::exchange(other.m_size, 0))
  , max_size(std::exchange(other.max_size, 0))
  , capacity(std::exchange(other.capacity, 0))
  , free_list(std::exchange(other.free_list, invalid_heap_handle))
{}

template<typename A>
constexpr heap<A>& heap<A>::operator=(const heap<A>& other) noexcept
{
    if (&other != this) {
        auto copy = other;
        std::swap(copy, *this);
    }

    return *this;
}

template<typename A>
constexpr heap<A>& heap<A>::operator=(heap<A>&& other) noexcept
{
    if (&other != this) {
        destroy();

        m_entries = std::exchange(other.m_entries, nullptr);
        m_ids     = std::exchange(other.m_ids, nullptr);
        m_pos     = std::exchange(other.m_pos, nullptr);
        m_size    = std::exchange(other.m_size, 0);
        max_size  = std::exchange(other.max_size, 0);
        capacity  = std::exchange(other.capacity, 0);
        free_list = std::exchange(other.free_list, invalid_heap_handle);
    }

    return *this;
}

template<typename A>
constexpr heap<A>::~heap() noexcept
{
    destroy();
}

template<typename A>
constexpr void heap<A>::destroy() noexcept
{
    if (m_entries)
        A::deallocate(m_entries, buffer_bytes(capacity));

    m_entries = nullptr;
    m_ids     = nullptr;
    m_pos     = nullptr;
    m_size    = 0;
    max_size  = 0;
    capacity  = 0;
    free_list = invalid_heap_handle;
}

template<typename A>
constexpr void heap<A>::clear() noexcept
{
    m_size    = 0;
    max_size  = 0;
    free_list = invalid_heap_handle;
}

template<typename A>
constexpr bool heap<A>::reserve(std::integral auto new_capacity) noexcept
{
    if (std::cmp_less_equal(new_capacity, capacity))
        return true;

    if (std::cmp_less_equal(new_capacity, max_size) or
        std::cmp_greater_equal(new_capacity, free_end))
        return false;

    const auto cap = static_cast<u32>(new_capacity);

    // One buffer for the three arrays: the entries first for their alignment.
    auto* buffer = reinterpret_cast<std::byte*>(A::allocate(buffer_bytes(cap)));
    if (not buffer)
        return false;

    auto* entries = reinterpret_cast<entry*>(buffer);
    auto* ids     = reinterpret_cast<model_id*>(buffer +
                                                sizeof(entry) * std::size_t{ cap });
    auto* pos     = reinterpret_cast<u32*>(
      buffer + (sizeof(entry) + sizeof(model_id)) * std::size_t{ cap });

    if (m_entries) {
        std::copy_n(m_entries, m_size, entries);
        std::copy_n(m_ids, max_size, ids);
        std::copy_n(m_pos, max_size, pos);
        A::deallocate(m_entries, buffer_bytes(capacity));
    }

    m_entries = entries;
    m_ids     = ids;
    m_pos     = pos;
    capacity  = cap;

    return true;
}

template<typename A>
constexpr typename heap<A>::handle heap<A>::alloc(time tn, model_id id) noexcept
{
    u32 new_node;

    if (free_list != invalid_heap_handle) {
        new_node        = free_list;
        const auto next = m_pos[new_node] & ~free_tag;
        free_list       = next == free_end ? invalid_heap_handle : next;
    } else {
        debug::ensure(max_size < capacity);
        new_node = max_size++;
    }

    m_ids[new_node] = id;
    m_pos[new_node] = invalid_heap_handle;

    reintegrate(tn, new_node);

    return new_node;
}

template<typename A>
constexpr void heap<A>::destroy(handle elem) noexcept
{
    debug::ensure(elem < max_size);
    debug::ensure(m_pos[elem] == invalid_heap_handle);

    m_ids[elem] = static_cast<model_id>(0);
    m_pos[elem] = free_tag |
                  (free_list == invalid_heap_handle ? free_end : free_list);
    free_list = elem;
}

template<typename A>
constexpr void heap<A>::place(const u32 pos, const entry e) noexcept
{
    m_entries[pos]  = e;
    m_pos[e.handle] = pos;
}

template<typename A>
constexpr void heap<A>::sift_up(u32 pos, const entry e) noexcept
{
    while (pos > 0) {
        const auto parent = (pos - 1u) / arity;
        if (not less(e, m_entries[parent]))
            break;

        place(pos, m_entries[parent]);
        pos = parent;
    }

    place(pos, e);
}

template<typename A>
constexpr void heap<A>::sift_down(u32 pos, const entry e) noexcept
{
    for (;;) {
        const auto first = pos * arity + 1u;
        if (first >= m_size)
            break;

        const auto last = std::min(first + arity, m_size);
        auto       best = first;
        for (auto c = first + 1u; c < last; ++c)
            if (less(m_entries[c], m_entries[best]))
                best = c;

        if (not less(m_entries[best], e))
            break;

        place(pos, m_entries[best]);
        pos = best;
    }

    place(pos, e);
}

template<typename A>
constexpr void heap<A>::erase_at(const u32 pos) noexcept
{
    m_pos[m_entries[pos].handle] = invalid_heap_handle;

    if (--m_size == pos)
        return;

    const auto last = m_entries[m_size];
    if (pos > 0 and less(last, m_entries[(pos - 1u) / arity]))
        sift_up(pos, last);
    else
        sift_down(pos, last);
}

template<typename A>
constexpr void heap<A>::reintegrate(time tn, handle elem) noexcept
{
    debug::ensure(elem < max_size);
    debug::ensure(m_pos[elem] == invalid_heap_handle);

    sift_up(m_size++, entry{ tn, elem, g_get_index(m_ids[elem]) });
}

template<typename A>
constexpr void heap<A>::remove(handle elem) noexcept
{
    debug::ensure(elem != invalid_heap_handle);

    if (is_in_tree(elem))
        erase_at(m_pos[elem]);
}

template<typename A>
constexpr typename heap<A>::handle heap<A>::pop() noexcept
{
    debug::ensure(m_size > 0);

    const auto old_root = m_entries[0].handle;
    erase_at(0);

    return old_root;
}

template<typename A>
constexpr void heap<A>::decrease(time tn, handle elem) noexcept
{
    debug::ensure(is_in_tree(elem));

    const auto pos = m_pos[elem];
    sift_up(pos, entry{ tn, elem, m_entries[pos].key });
}

template<typename A>
constexpr void heap<A>::increase(time tn, handle elem) noexcept
{
    debug::ensure(is_in_tree(elem));

    const auto pos = m_pos[elem];
    sift_down(pos, entry{ tn, elem, m_entries[pos].key });
}

template<typename A>
constexpr unsigned heap<A>::size() const noexcept
{
    return static_cast<unsigned>(m_size);
}

template<typename A>
constexpr bool heap<A>::full() const noexcept
{
    return m_size == capacity;
}

template<typename A>
constexpr bool heap<A>::empty() const noexcept
{
    return m_size == 0;
}

template<typename A>
constexpr bool heap<A>::is_in_tree(handle h) const noexcept
{
    return h < max_size and m_pos[h] < free_tag;
}

template<typename A>
constexpr typename heap<A>::handle heap<A>::top() const noexcept
{
    return m_size == 0 ? invalid_heap_handle : m_entries[0].handle;
}

template<typename A>
constexpr time heap<A>::top_tn() const noexcept
{
    debug::ensure(m_size > 0);

    return m_entries[0].tn;
}

template<typename A>
constexpr typename heap<A>::node heap<A>::operator[](handle h) const noexcept
{
    debug::ensure(h < max_size);

    return node{ is_in_tree(h) ? m_entries[m_pos[h]].tn : time_domain::infinity,
                 m_ids[h] };
}

//
// template<typename A>
// scheduller<A>
//

template<typename A>
inline scheduller<A>::scheduller(
  clamped_value<int, 512, INT_MAX> capacity) noexcept
  : m_heap(capacity)
{}

template<typename A>
inline bool scheduller<A>::reserve(std::integral auto new_capacity) noexcept
{
    return m_heap.reserve(new_capacity);
}

template<typename A>
inline void scheduller<A>::clear() noexcept
{
    m_heap.clear();
}

template<typename A>
inline void scheduller<A>::destroy() noexcept
{
    m_heap.destroy();
}

template<typename A>
inline void scheduller<A>::alloc(model& mdl, model_id id, time tn) noexcept
{
    debug::ensure(mdl.handle == invalid_heap_handle);

    mdl.handle = m_heap.alloc(tn, id);
}

template<typename A>
inline void scheduller<A>::reintegrate(model& mdl, time tn) noexcept
{
    debug::ensure(mdl.handle != invalid_heap_handle);

    m_heap.reintegrate(tn, mdl.handle);
}

template<typename A>
inline void scheduller<A>::remove(model& mdl) noexcept
{
    if (mdl.handle != invalid_heap_handle)
        m_heap.remove(mdl.handle);
}

template<typename A>
inline void scheduller<A>::free(model& mdl) noexcept
{
    if (mdl.handle != invalid_heap_handle) {
        m_heap.remove(mdl.handle);
        m_heap.destroy(mdl.handle);
        mdl.handle = invalid_heap_handle;
    }
}

template<typename A>
inline void scheduller<A>::update(model& mdl, time tn) noexcept
{
    debug::ensure(mdl.handle != invalid_heap_handle);
    debug::ensure(tn <= mdl.tn);
    debug::ensure(not time_domain::is_infinity(tn));

    if (time_domain::is_infinity(tn)) {
        remove(mdl);
    } else {
        if (tn < mdl.tn)
            m_heap.decrease(tn, mdl.handle);
        else if (tn > mdl.tn)
            m_heap.increase(tn, mdl.handle);
    }
}

template<typename A>
inline void scheduller<A>::reschedule(model& mdl, time tn) noexcept
{
    debug::ensure(m_heap.is_in_tree(mdl.handle));

    const auto old = m_heap[mdl.handle].tn;
    if (tn < old)
        m_heap.decrease(tn, mdl.handle);
    else if (old < tn)
        m_heap.increase(tn, mdl.handle);
}

template<typename A>
inline void scheduller<A>::decrease(model& mdl, time tn) noexcept
{
    debug::ensure(mdl.handle != invalid_heap_handle);
    debug::ensure(tn <= mdl.tn);

    m_heap.decrease(tn, mdl.handle);
}

template<typename A>
inline void scheduller<A>::increase(model& mdl, time tn) noexcept
{
    debug::ensure(mdl.handle != invalid_heap_handle);
    debug::ensure(tn <= mdl.tn);

    m_heap.increase(tn, mdl.handle);
}

template<typename A>
inline void scheduller<A>::pop(vector<model_id>& out) noexcept
{
    time t = tn();

    out.emplace_back(m_heap[m_heap.pop()].id);

    while (!m_heap.empty() && t == tn())
        out.emplace_back(m_heap[m_heap.pop()].id);
}

template<typename A>
inline time scheduller<A>::tn() const noexcept
{
    return m_heap.top_tn();
}

template<typename A>
inline time scheduller<A>::tn(handle h) const noexcept
{
    return m_heap[h].tn;
}

template<typename A>
inline bool scheduller<A>::is_in_tree(handle h) const noexcept
{
    return m_heap.is_in_tree(h);
}

template<typename A>
inline bool scheduller<A>::empty() const noexcept
{
    return m_heap.empty();
}

//
// simulation
//

inline constexpr bool time_limit::set_bound(const time begin_,
                                            const time end_) noexcept
{
    if (not time_domain::is_finite(begin_) or not(begin_ < end_))
        return false;

    m_begin = begin_;
    m_end   = end_;

    return true;
}

inline constexpr bool time_limit::set_duration(const time begin_,
                                               const time duration_) noexcept
{
    if (not time_domain::is_finite(begin_) or
        not(duration_ > time_domain::zero))
        return false;

    m_begin = begin_;
    m_end   = begin_ + duration_;

    return true;
}

inline constexpr bool time_limit::expired(const time value) const noexcept
{
    return not(value < m_end);
}

inline constexpr time time_limit::duration() const noexcept
{
    return m_end - m_begin;
}

inline constexpr time time_limit::begin() const noexcept { return m_begin; }

inline constexpr time time_limit::end() const noexcept { return m_end; }

inline simulation::simulation(
  const simulation_reserve_definition&      res,
  const external_source_reserve_definition& p_srcs) noexcept
  : immediate_models(res.models.value())
  , zero_ta_models(res.models.value(), reserve_tag)
  , active_output_ports(res.models.value())
  , active_output_messages(res.models.value())
  , message_buffer(res.connections.value())
  , deliveries(res.connections.value(), reserve_tag)
  , parameters(res.models.value())
  , immediate_observers(res.models.value())
  , models(res.models.value())
  , hsms(res.hsms.value())
  , memories(res.memories.value())
  , observers(res.models.value())
  , nodes(res.connections.value())
  , output_ports(res.connections.value())
  , dated_messages(res.dated_messages.value())
  , sched(res.models)
  , srcs(p_srcs)
{}

inline simulation::simulation(const simulation& other) noexcept
  : immediate_models(other.immediate_models)
  , transitions(other.transitions)
  , zero_ta_models(other.zero_ta_models)
  , active_output_ports(other.active_output_ports)
  , active_output_messages(other.active_output_messages)
  , message_buffer(other.message_buffer)
  , deliveries(other.deliveries.capacity(), reserve_tag)
  , parameters(other.parameters)
  , immediate_observers(other.immediate_observers)
  , sum_inputs(other.sum_inputs)
  , sum_ports(other.sum_ports)
  , sum_destinations(other.sum_destinations)
  , active_sum_ports(other.active_sum_ports.capacity(), reserve_tag)
  , models(other.models)
  , hsms(other.hsms)
  , sims(other.sims)
  , memories(other.memories)
  , tables(other.tables)
  , observers(other.observers)
  , nodes(other.nodes)
  , output_ports(other.output_ports)
  , dated_messages(other.dated_messages)
  , sched(other.sched)
  , srcs(other.srcs)
  , limits(other.limits)
  , t(other.t.load(std::memory_order_acquire))
{}

inline simulation::simulation(simulation&& other) noexcept
  : immediate_models(std::move(other.immediate_models))
  , transitions(std::move(other.transitions))
  , zero_ta_models(std::move(other.zero_ta_models))
  , active_output_ports(std::move(other.active_output_ports))
  , active_output_messages(std::move(other.active_output_messages))
  , message_buffer(std::move(other.message_buffer))
  , deliveries(std::move(other.deliveries))
  , parameters(std::move(other.parameters))
  , immediate_observers(std::move(other.immediate_observers))
  , sum_inputs(std::move(other.sum_inputs))
  , sum_ports(std::move(other.sum_ports))
  , sum_destinations(std::move(other.sum_destinations))
  , active_sum_ports(std::move(other.active_sum_ports))
  , models(std::move(other.models))
  , hsms(std::move(other.hsms))
  , sims(std::move(other.sims))
  , memories(std::move(other.memories))
  , tables(std::move(other.tables))
  , observers(std::move(other.observers))
  , nodes(std::move(other.nodes))
  , output_ports(std::move(other.output_ports))
  , dated_messages(std::move(other.dated_messages))
  , sched(std::move(other.sched))
  , srcs(std::move(other.srcs))
  , limits(other.limits)
  , t(other.t.load(std::memory_order_acquire))
  , last_valid_t(other.last_valid_t)
{}

inline simulation& simulation::operator=(simulation&& other) noexcept
{
    if (this == &other)
        return *this;

    destroy();

    immediate_models       = std::move(other.immediate_models);
    transitions            = std::move(other.transitions);
    zero_ta_models         = std::move(other.zero_ta_models);
    active_output_ports    = std::move(other.active_output_ports);
    active_output_messages = std::move(other.active_output_messages);
    message_buffer         = std::move(other.message_buffer);
    deliveries             = std::move(other.deliveries);
    parameters             = std::move(other.parameters);
    immediate_observers    = std::move(other.immediate_observers);
    sum_inputs             = std::move(other.sum_inputs);
    sum_ports              = std::move(other.sum_ports);
    sum_destinations       = std::move(other.sum_destinations);
    active_sum_ports       = std::move(other.active_sum_ports);
    models                 = std::move(other.models);
    hsms                   = std::move(other.hsms);
    sims                   = std::move(other.sims);
    memories               = std::move(other.memories);
    tables                 = std::move(other.tables);
    observers              = std::move(other.observers);
    nodes                  = std::move(other.nodes);
    output_ports           = std::move(other.output_ports);
    dated_messages         = std::move(other.dated_messages);
    sched                  = std::move(other.sched);
    srcs                   = std::move(other.srcs);
    limits                 = other.limits;
    t                      = other.t.load(std::memory_order_acquire);
    last_valid_t           = other.last_valid_t;

    return *this;
}

inline simulation& simulation::operator=(const simulation& other) noexcept
{
    if (this == &other)
        return *this;

    immediate_models    = other.immediate_models;
    zero_ta_models      = other.zero_ta_models;
    active_output_ports = other.active_output_ports;
    active_output_messages = other.active_output_messages;
    message_buffer      = other.message_buffer;
    deliveries.clear();
    transitions         = other.transitions;
    parameters          = other.parameters;
    immediate_observers = other.immediate_observers;
    sum_inputs          = other.sum_inputs;
    sum_ports           = other.sum_ports;
    sum_destinations    = other.sum_destinations;
    active_sum_ports.clear();
    models              = other.models;
    hsms                = other.hsms;
    sims                = other.sims;
    memories               = other.memories;
    tables                 = other.tables;
    observers           = other.observers;
    nodes               = other.nodes;
    output_ports        = other.output_ports;
    dated_messages      = other.dated_messages;
    sched               = other.sched;
    srcs                = other.srcs;
    limits              = other.limits;
    t                   = other.t.load(std::memory_order_acquire);

    return *this;
}

template<int Num, int Denum>
bool simulation::grow_models() noexcept
{
    static_assert(Num > 0 and Denum > 0 and Num > Denum);

    const auto nb  = models.capacity() * Num / Denum;
    const auto req = std::cmp_equal(nb, models.capacity())
                       ? models.capacity() + 8
                       : nb;

    return models.reserve(req) and immediate_models.resize(req) and
           zero_ta_models.reserve(req) and parameters.resize(req) and observers.reserve(req) and
           sched.reserve(req) and immediate_observers.resize(req);
}

inline bool simulation::grow_models_to(std::integral auto capacity) noexcept
{
    if (std::cmp_less(capacity, models.capacity()))
        return true;

    return models.reserve(capacity) and immediate_models.resize(capacity) and
           zero_ta_models.reserve(capacity) and parameters.resize(capacity) and observers.reserve(capacity) and
           sched.reserve(capacity) and immediate_observers.reserve(capacity);
}

template<int Num, int Denum>
bool simulation::grow_connections() noexcept
{
    static_assert(Num > 0 and Denum > 0 and Num > Denum);

    const auto nb  = nodes.capacity() * Num / Denum;
    const auto req = std::cmp_equal(nb, nodes.capacity()) ? nodes.capacity() + 8
                                                          : nb;

    return nodes.reserve(req) and output_ports.reserve(req);
}

inline bool simulation::grow_connections_to(
  std::integral auto capacity) noexcept
{
    if (std::cmp_less(capacity, nodes.capacity()))
        return true;

    return nodes.reserve(capacity) and output_ports.reserve(capacity);
}

inline void simulation::destroy() noexcept
{
    immediate_models.destroy();
    zero_ta_models.destroy();
    active_output_ports.destroy();
    active_output_messages.destroy();
    message_buffer.destroy();
    deliveries.destroy();
    transitions.destroy();
    parameters.destroy();
    immediate_observers.destroy();
    sum_inputs.destroy();
    sum_ports.destroy();
    sum_destinations.destroy();
    active_sum_ports.destroy();

    models.destroy();
    hsms.destroy();
    memories.destroy();
    tables.destroy();
    observers.destroy();
    nodes.destroy();
    output_ports.destroy();

    dated_messages.destroy();
    sched.destroy();
    srcs.destroy();
}

inline simulation::~simulation() noexcept { destroy(); }

inline model_id simulation::get_id(const model& mdl) const
{
    return models.get_id(mdl);
}

template<typename Dynamics>
model_id simulation::get_id(const Dynamics& dyn) const
{
    return models.get_id(get_model(dyn));
}

inline void simulation::clean() noexcept
{
    sched.clear();

    immediate_models.clear();
    zero_ta_models.clear();
    active_output_ports.clear();
    active_output_messages.clear();
    message_buffer.clear();
    deliveries.clear();
    transitions.clear();
    immediate_observers.clear();

    for (const auto p : active_sum_ports)
        sum_ports[p].active = false;
    active_sum_ports.clear();

    dated_messages.clear();

    t = limits.begin();
}

//! @brief cleanup simulation and destroy all models and
//! connections
inline void simulation::clear() noexcept
{
    clean();

    models.clear();
    hsms.clear();
    memories.clear();
    tables.clear();
    observers.clear();
    nodes.clear();
    output_ports.clear();
    dated_messages.clear();
    sum_inputs.clear();
    sum_ports.clear();
    sum_destinations.clear();
}

constexpr inline auto get_interpolate_type(const dynamics_type type) noexcept
  -> interpolate_type
{
    switch (type) {
    case dynamics_type::qss1_integrator:
    case dynamics_type::qss1_multiplier:
    case dynamics_type::qss1_cross:
    case dynamics_type::qss1_max_hold:
    case dynamics_type::qss1_min_hold:
    case dynamics_type::qss1_flipflop:
    case dynamics_type::qss1_power:
    case dynamics_type::qss1_square:
    case dynamics_type::qss1_sum_2:
    case dynamics_type::qss1_sum_3:
    case dynamics_type::qss1_sum_4:
    case dynamics_type::qss1_wsum_2:
    case dynamics_type::qss1_wsum_3:
    case dynamics_type::qss1_wsum_4:
    case dynamics_type::qss1_inverse:
    case dynamics_type::qss1_compare:
    case dynamics_type::qss1_gain:
    case dynamics_type::qss1_sin:
    case dynamics_type::qss1_cos:
    case dynamics_type::qss1_log:
    case dynamics_type::qss1_exp:
    case dynamics_type::qss1_sample_hold:
    case dynamics_type::qss1_quantizer:
    case dynamics_type::qss1_integrate_and_fire:
    case dynamics_type::qss1_threshold_crossing:
    case dynamics_type::qss1_pwm:
    case dynamics_type::qss1_abs:
    case dynamics_type::qss1_atan:
    case dynamics_type::qss1_atan2:
    case dynamics_type::qss1_dead_zone:
    case dynamics_type::qss1_division:
    case dynamics_type::qss1_hysteresis:
    case dynamics_type::qss1_maximum:
    case dynamics_type::qss1_minimum:
    case dynamics_type::qss1_priority_2:
    case dynamics_type::qss1_priority_3:
    case dynamics_type::qss1_priority_4:
    case dynamics_type::qss1_saturation:
    case dynamics_type::qss1_sigmoid:
    case dynamics_type::qss1_sign:
    case dynamics_type::qss1_sqrt:
    case dynamics_type::qss1_tan:
    case dynamics_type::qss1_tanh:
    case dynamics_type::qss1_wrap:
    case dynamics_type::qss1_bounded_integrator:
    case dynamics_type::qss1_table:
        return interpolate_type::qss1;

    case dynamics_type::qss2_integrator:
    case dynamics_type::qss2_multiplier:
    case dynamics_type::qss2_cross:
    case dynamics_type::qss2_max_hold:
    case dynamics_type::qss2_min_hold:
    case dynamics_type::qss2_flipflop:
    case dynamics_type::qss2_power:
    case dynamics_type::qss2_square:
    case dynamics_type::qss2_sum_2:
    case dynamics_type::qss2_sum_3:
    case dynamics_type::qss2_sum_4:
    case dynamics_type::qss2_wsum_2:
    case dynamics_type::qss2_wsum_3:
    case dynamics_type::qss2_wsum_4:
    case dynamics_type::qss2_inverse:
    case dynamics_type::qss2_compare:
    case dynamics_type::qss2_gain:
    case dynamics_type::qss2_sin:
    case dynamics_type::qss2_cos:
    case dynamics_type::qss2_log:
    case dynamics_type::qss2_exp:
    case dynamics_type::qss2_sample_hold:
    case dynamics_type::qss2_quantizer:
    case dynamics_type::qss2_integrate_and_fire:
    case dynamics_type::qss2_threshold_crossing:
    case dynamics_type::qss2_pwm:
    case dynamics_type::qss2_abs:
    case dynamics_type::qss2_atan:
    case dynamics_type::qss2_atan2:
    case dynamics_type::qss2_dead_zone:
    case dynamics_type::qss2_division:
    case dynamics_type::qss2_hysteresis:
    case dynamics_type::qss2_maximum:
    case dynamics_type::qss2_minimum:
    case dynamics_type::qss2_priority_2:
    case dynamics_type::qss2_priority_3:
    case dynamics_type::qss2_priority_4:
    case dynamics_type::qss2_saturation:
    case dynamics_type::qss2_sigmoid:
    case dynamics_type::qss2_sign:
    case dynamics_type::qss2_sqrt:
    case dynamics_type::qss2_tan:
    case dynamics_type::qss2_tanh:
    case dynamics_type::qss2_wrap:
    case dynamics_type::qss2_bounded_integrator:
    case dynamics_type::qss2_table:
        return interpolate_type::qss2;

    case dynamics_type::qss3_integrator:
    case dynamics_type::qss3_multiplier:
    case dynamics_type::qss3_cross:
    case dynamics_type::qss3_max_hold:
    case dynamics_type::qss3_min_hold:
    case dynamics_type::qss3_flipflop:
    case dynamics_type::qss3_power:
    case dynamics_type::qss3_square:
    case dynamics_type::qss3_sum_2:
    case dynamics_type::qss3_sum_3:
    case dynamics_type::qss3_sum_4:
    case dynamics_type::qss3_wsum_2:
    case dynamics_type::qss3_wsum_3:
    case dynamics_type::qss3_wsum_4:
    case dynamics_type::qss3_inverse:
    case dynamics_type::qss3_compare:
    case dynamics_type::qss3_gain:
    case dynamics_type::qss3_sin:
    case dynamics_type::qss3_cos:
    case dynamics_type::qss3_log:
    case dynamics_type::qss3_exp:
    case dynamics_type::qss3_sample_hold:
    case dynamics_type::qss3_quantizer:
    case dynamics_type::qss3_integrate_and_fire:
    case dynamics_type::qss3_threshold_crossing:
    case dynamics_type::qss3_pwm:
    case dynamics_type::qss3_abs:
    case dynamics_type::qss3_atan:
    case dynamics_type::qss3_atan2:
    case dynamics_type::qss3_dead_zone:
    case dynamics_type::qss3_division:
    case dynamics_type::qss3_hysteresis:
    case dynamics_type::qss3_maximum:
    case dynamics_type::qss3_minimum:
    case dynamics_type::qss3_priority_2:
    case dynamics_type::qss3_priority_3:
    case dynamics_type::qss3_priority_4:
    case dynamics_type::qss3_saturation:
    case dynamics_type::qss3_sigmoid:
    case dynamics_type::qss3_sign:
    case dynamics_type::qss3_sqrt:
    case dynamics_type::qss3_tan:
    case dynamics_type::qss3_tanh:
    case dynamics_type::qss3_wrap:
    case dynamics_type::qss3_bounded_integrator:
    case dynamics_type::qss3_table:
        return interpolate_type::qss3;

    default:
        return interpolate_type::none;
    }

    unreachable();
}

inline status simulation::observe(model& mdl) noexcept
{
    if (not observers.exists(mdl.obs_id)) {
        if (not observers.can_alloc(1) and not observers.grow<2, 1>(1))
            return make_error(simulation_errc::observers_container_full);

        auto&      obs    = observers.alloc(models.get_id(mdl));
        const auto obs_id = observers.get_id(obs);

        observers.get<resampler>(obs_id) = resampler{
            time_domain::from_real(default_observation_time_step),
            get_interpolate_type(mdl.type)
        };
        observers.get<observer_name>(obs_id).clear();

        mdl.obs_id = obs_id;
    }

    return success();
}

inline status simulation::observe(model& mdl, const time dt) noexcept
{
    if (not observers.exists(mdl.obs_id)) {
        if (not observers.can_alloc(1) and not observers.grow<2, 1>(1))
            return make_error(simulation_errc::observers_container_full);

        auto& obs = observers.alloc(models.get_id(mdl));

        const auto obs_id = observers.get_id(obs);

        observers.get<resampler>(
          obs_id) = resampler{ dt, get_interpolate_type(mdl.type) };
        observers.get<observer_name>(obs_id).clear();

        mdl.obs_id = obs_id;
    }

    return success();
}

inline time simulation::next_time() const noexcept
{
    if (not zero_ta_models.empty())
        return t.load(std::memory_order_relaxed);

    return sched.empty() ? time_domain::infinity : sched.tn();
}

inline void simulation::wake_up(model& mdl, const time t) noexcept
{
    // A model with a null time advance already runs at the current date.
    if (mdl.handle != invalid_heap_handle and not sched.is_in_tree(mdl.handle) and
        mdl.tn == this->t)
        return;

    if (mdl.handle == invalid_heap_handle)
        sched.alloc(mdl, models.get_id(mdl), t);
    else if (sched.is_in_tree(mdl.handle))
        sched.update(mdl, t);
    else
        sched.reintegrate(mdl, t);

    mdl.tn = t;
}

inline status simulation::send_value(const model_id id,
                                     const real     value) noexcept
{
    auto* mdl = models.try_to_get(id);

    if (not mdl or mdl->type != dynamics_type::constant)
        return make_error(simulation_errc::command_model_error);

    if (not std::isfinite(value))
        return make_error(simulation_errc::constant_value_error);

    get_dyn<constant>(*mdl).value = value;

    // The clock is infinite when no event waits (all the constants are
    // done): the value is sent at the date of the last event.
    wake_up(*mdl, time_domain::is_infinity(current_time()) ? last_time()
                                                           : current_time());

    return success();
}

inline bool simulation::is_watched_index(const u32 index) const noexcept
{
    const auto word = index >> 6;

    return std::cmp_less(word, m_watched.size()) and
           (m_watched[word] & (u64{ 1 } << (index & 63u))) != 0u;
}

inline bool simulation::is_watched(const model_id id) const noexcept
{
    return models.try_to_get(id) and is_watched_index(get_index(id));
}

inline void simulation::unwatch(const model_id id) noexcept
{
    const auto index = get_index(id);
    const auto word  = index >> 6;
    const auto bit   = u64{ 1 } << (index & 63u);

    if (std::cmp_less(word, m_watched.size()) and
        (m_watched[word] & bit) != 0u) {
        m_watched[word] &= ~bit;
        --m_watched_count;
    }
}

inline void simulation::unwatch_all() noexcept
{
    m_watched.clear();
    m_watched_count = 0;
    m_watched_events.clear();
}

inline status simulation::push_watched_event(const model_id id,
                                             const i32      port,
                                             const real     value) noexcept
{
    if (not m_watched_events.can_alloc(1) and not m_watched_events.grow<3, 2>())
        return make_error(simulation_errc::watched_events_full);

    m_watched_events.push_back(
      watched_event{ .t = t, .mdl = id, .port = port, .value = value });

    return success();
}

inline void simulation::unobserve(model& mdl) noexcept
{
    if (observers.exists(mdl.obs_id))
        observers.free(mdl.obs_id);

    mdl.obs_id = undefined<observer_id>();
}

template<typename Dynamics>
void simulation::do_deallocate(Dynamics& dyn) noexcept
{
    if constexpr (has_output_port<Dynamics>) {
        for (const auto y_id : dyn.y) {
            if (auto* y = output_ports.try_to_get(y_id)) {
                block_node* prev = nullptr;
                for (auto* block = nodes.try_to_get(y->next); block;
                     block       = nodes.try_to_get(block->next)) {
                    if (prev != nullptr)
                        nodes.free(*prev);
                    prev = block;
                }

                if (prev != nullptr)
                    nodes.free(*prev);

                output_ports.free(*y);
            }
        }
    }

    if constexpr (has_input_port<Dynamics>) {
        for (auto& elem : dyn.x) {
            elem.reset();
        }
    }

    if constexpr (std::is_same_v<Dynamics, logical_memory>) {
        if (auto* bank = memories.try_to_get(dyn.id))
            memories.free(*bank);
    }

    std::destroy_at(&dyn);
}

inline bool simulation::can_connect(int number) const noexcept
{
    return nodes.can_alloc(number);
}

inline status simulation::connect(output_port& port,
                                  model_id     dst,
                                  int          port_dst) noexcept
{
    return connect_node(port, node(dst, static_cast<i8>(port_dst)));
}

inline status simulation::connect_node(output_port& port,
                                       const node&  n) noexcept
{
    // First, we try to add the node into the static node vector.

    if (port.connections.can_alloc(1)) {
        port.connections.push_back(n);
        return success();
    }

    // If the linked list is empty, we create the first block_node and
    // push the node.

    auto* block = nodes.try_to_get(port.next);

    if (not block) {
        if (not nodes.can_alloc(1) and not nodes.grow<2, 1>())
            return make_error(simulation_errc::connection_container_full);

        auto& new_block = nodes.alloc();
        new_block.nodes.push_back(n);
        port.next = nodes.get_id(new_block);
        return success();
    }

    // Otherwise, we try to found a @c block_node in the linked list
    // with a place for a new node.

    block_node* prev = nullptr;
    for (auto* current = block; current;
         current       = nodes.try_to_get(current->next)) {

        if (current->nodes.can_alloc(1)) {
            current->nodes.push_back(n);
            return success();
        }

        prev = current;
    }

    // Finally, if the all the node vectors of the linked list are full,
    // we add a new @c block_node to the linked list.

    debug::ensure(prev != nullptr);

    if (not nodes.can_alloc(1) and not nodes.grow<2, 1>())
        return make_error(simulation_errc::connection_container_full);

    auto& new_block = nodes.alloc();
    new_block.nodes.push_back(n);
    prev->next = nodes.get_id(new_block);
    return success();
}

inline status simulation::connect(output_port_id& port,
                                  model_id        dst,
                                  int             port_dst) noexcept
{
    auto* y = output_ports.try_to_get(port);

    if (not y) {
        if (not output_ports.can_alloc(1) and not output_ports.grow<2, 1>())
            return make_error(simulation_errc::output_ports_container_full);

        auto& new_y = output_ports.alloc();
        port        = output_ports.get_id(new_y);
        y           = &new_y;
    }

    return connect(*y, dst, port_dst);
}

inline status simulation::connect(output_port_id& port, const node& n) noexcept
{
    auto* y = output_ports.try_to_get(port);

    if (not y) {
        if (not output_ports.can_alloc(1) and not output_ports.grow<2, 1>())
            return make_error(simulation_errc::output_ports_container_full);

        auto& new_y = output_ports.alloc();
        port        = output_ports.get_id(new_y);
        y           = &new_y;
    }

    return connect_node(*y, n);
}

template<typename DynamicsSrc, typename DynamicsDst>
status simulation::connect_dynamics(DynamicsSrc& src,
                                    int          port_src,
                                    DynamicsDst& dst,
                                    int          port_dst) noexcept
{
    return connect(get_model(src), port_src, get_model(dst), port_dst);
}

template<typename Dynamics>
status simulation::make_initialize(model& mdl, Dynamics& dyn, time t) noexcept
{
    // @attention Copy parameters to model before using the initialize
    // function. Be sure to not owerrite the parameters in the @c
    // dynamics::initialize function.
    parameters[models.get_id(mdl)].copy_to(mdl);

    if constexpr (has_initialize_function<Dynamics>)
        irt_check(dyn.initialize(*this));

    if constexpr (has_input_port<Dynamics>) {
        for (int i = 0, e = length(dyn.x); i != e; ++i)
            dyn.x[i].reset();
    }

    // A NaN breaks the order of the scheduler and a negative time advance
    // moves the time backward.
    if (not(dyn.sigma >= time_domain::zero))
        return make_error(simulation_errc::ta_abnormal);

    mdl.tl     = t;
    mdl.tn     = t + dyn.sigma;
    mdl.handle = invalid_heap_handle;

    // A passive model stays out of the scheduler: a message or a wake up
    // brings it back. A model with a null time advance runs at the next step
    // without going through the scheduler.
    sched.alloc(mdl, models.get_id(mdl), mdl.tn);
    if (time_domain::is_infinity(mdl.tn)) {
        sched.remove(mdl);
    } else if (time_domain::is_zero(dyn.sigma)) {
        sched.remove(mdl);
        zero_ta_models.emplace_back(models.get_id(mdl));
    }

    return success();
}

template<typename Dynamics>
status simulation::make_transition(model& mdl, Dynamics& dyn, time t) noexcept
{
    if constexpr (has_observation_function<Dynamics>) {
        if (mdl.obs_id != undefined<observer_id>()) {
            if (auto* obs = observers.try_to_get(mdl.obs_id)) {
                const auto st = obs->observe(dyn.observation(t, t - mdl.tl));

                switch (st) {
                case buffer_status::near_full:
                    immediate_observers.push_back(mdl.obs_id);
                    break;

                case buffer_status::overflow:
                    debug::log(
                      log_level::warning,
                      { "simulation transition: observer is overflow" });

                    immediate_observers.push_back(mdl.obs_id);
                    break;

                default:
                    break;
                };
            }
        } else {
            mdl.obs_id = static_cast<observer_id>(0);
        }
    }

    [[maybe_unused]] bool watched = false;
    [[maybe_unused]] real before  = zero;
    if constexpr (has_watched_value_function<Dynamics>) {
        watched = m_watched_count > 0 and
                  is_watched_index(get_index(models.get_id(mdl)));
        if (watched)
            before = dyn.watched_value();
    }

    if constexpr (has_transition_function<Dynamics>)
        irt_check(dyn.transition(*this, t, t - mdl.tl, mdl.tn - t));

    if constexpr (has_watched_value_function<Dynamics>) {
        if (watched and dyn.watched_value() != before)
            irt_check(
              push_watched_event(models.get_id(mdl), -1, dyn.watched_value()));
    }

    if constexpr (has_input_port<Dynamics>) {
        for (auto& elem : dyn.x)
            elem.reset();
    }

    if (not(dyn.sigma >= time_domain::zero))
        return make_error(simulation_errc::ta_abnormal);

    mdl.tl = t;
    mdl.tn = t + dyn.sigma;
    if (not time_domain::is_zero(dyn.sigma) && mdl.tn == t)
        mdl.tn = time_domain::next_after(t);

    // The imminent models are out of the scheduler, the receivers are still
    // in it with their previous date.
    const bool in_tree = sched.is_in_tree(mdl.handle);
    if (time_domain::is_zero(dyn.sigma)) {
        if (in_tree)
            sched.remove(mdl);
        zero_ta_models.emplace_back(models.get_id(mdl));
    } else if (time_domain::is_infinity(mdl.tn)) {
        if (in_tree)
            sched.remove(mdl);
    } else if (in_tree) {
        sched.reschedule(mdl, mdl.tn);
    } else {
        sched.reintegrate(mdl, mdl.tn);
    }

    return success();
}

template<typename Dynamics>
status simulation::make_finalize(Dynamics& dyn, observer* obs, time t) noexcept
{
    if constexpr (has_observation_function<Dynamics>) {
        if (obs) {
            switch (obs->observe(dyn.observation(t, t - get_model(dyn).tl))) {
            case buffer_status::near_full:
                immediate_observers.push_back(observers.get_id(*obs));
                break;

            case buffer_status::overflow:
                debug::log(log_level::warning,
                           { "simulation finalize: oberser isoverflow" });

                immediate_observers.push_back(observers.get_id(*obs));
                break;

            default:
                break;
            };
        }
    }

    if constexpr (has_finalize_function<Dynamics>) {
        irt_check(dyn.finalize(*this));
    }

    return success();
}

namespace detail {

// The total order of IEEE 754: the bits of a negative value, except the sign,
// are flipped so that the integer order is the order of the reals, with -0 <
// +0 and the NaN at both ends. std::strong_order on floating points is not
// available in the libstdc++ of gcc 11.
inline auto total_order_key(const real x) noexcept
{
    static_assert(sizeof(real) == sizeof(i64) and
                  std::numeric_limits<real>::is_iec559);

    const auto bits = std::bit_cast<i64>(x);

    return bits ^ ((bits >> 63) & std::numeric_limits<i64>::max());
}

inline bool message_less(const message& a, const message& b) noexcept
{
    for (sz i = 0; i != a.size(); ++i) {
        const auto ka = total_order_key(a[i]);
        const auto kb = total_order_key(b[i]);
        if (ka != kb)
            return ka < kb;
    }

    return false;
}

// A bag is a multiset: the order of the messages, which comes from the order of
// the emitters and of the connections, must not reach the transitions.
inline void sort_bag(std::span<message> bag) noexcept
{
    if (bag.size() > 1u)
        std::ranges::sort(bag, message_less);
}

} // namespace detail

//
// class HSM
//

inline hsm_wrapper::hsm_wrapper() noexcept = default;

inline hsm_wrapper::hsm_wrapper(const hsm_wrapper& other) noexcept
  : exec{ other.exec }
  , sigma{ other.sigma }
  , id{ other.id }
{}

inline status hsm_wrapper::initialize(simulation& sim) noexcept
{
    exec.clear();

    if (auto machine = get_hierarchical_state_machine(sim, id);
        machine.has_value()) {
        irt_check((*machine)->check());

        // A wrapper with a source reads it: the project refuses a machine
        // which reads a source without one.
        if (exec.source_value.is_defined())
            irt_check(sim.srcs.initialize_source(*this, exec.source_value,
                                                 exec.src_data));

        irt_check((*machine)->start(exec, sim.srcs));

        // The initial state is the state after its completion: the messages
        // of the enter actions and of the completion leave in the first bag.
        irt_check((*machine)->run_to_completion(exec, false, sim.srcs));

        sigma = exec.messages > 0 ? time_domain::zero : exec.next_timer();

        return success();
    } else {
        return machine.error();
    }
}

inline status hsm_wrapper::transition(simulation& sim,
                                      time /*t*/,
                                      time /*e*/,
                                      time r) noexcept
{
    if (auto machine = get_hierarchical_state_machine(sim, id);
        machine.has_value()) {
        exec.messages = 0;

        // sigma - r is exact for the internal events (r is null): the timer
        // which defines sigma expires exactly.
        if (not time_domain::is_infinity(sigma))
            exec.advance_timers(sigma - r);

        // The output of the messages is not an event: a transition which only
        // flushes them must not evaluate the completion condition again. Only
        // an expired timer runs the machine before the bag. The bag is written
        // after this run, as the confluent transition of Parallel DEVS: a wake
        // up does not read the new bag.
        if (exec.next_timer() <= time_domain::zero)
            irt_check((*machine)->run_to_completion(exec, false, sim.srcs));

        auto input_received = false;

        for (int i = 0, e = length(x); i != e; ++i) {
            const auto lst = get_message(sim, x[i]);
            if (not lst.empty()) {
                input_received = true;
                exec.values.set(e - 1 - i, true);

                // The order of the messages in the bag is not defined by the
                // model: the maximum, commutative and idempotent, does not
                // depend on it.
                exec.ports[e - 1 - i] = get_qss_message<1>(lst)[0];
            }
        }

        if (input_received)
            irt_check((*machine)->run_to_completion(exec, true, sim.srcs));

        sigma = exec.messages > 0 ? time_domain::zero : exec.next_timer();

        return success();
    } else {
        return machine.error();
    }
}

inline status hsm_wrapper::lambda(simulation& sim) noexcept
{
    for (auto i = 0; i < exec.messages; ++i)
        irt_check(
          send_message(sim, y[exec.message_ports[i]], exec.message_values[i]));

    return success();
}

inline status hsm_wrapper::finalize(simulation& sim) noexcept
{
    if (auto machine = get_hierarchical_state_machine(sim, id);
        machine.has_value()) {
        if (exec.source_value.is_defined())
            irt_check(
              sim.srcs.finalize_source(exec.source_value, exec.src_data));

        return success();
    } else {
        return machine.error();
    }
}

inline raw_sample hsm_wrapper::observation(time t, time /*e*/) const noexcept
{
    return { t, static_cast<real>(exec.current_state), exec.r1, exec.r2 };
}

inline bool simulation::can_alloc(std::integral auto place) const noexcept
{
    return models.can_alloc(place);
}

template<typename Dynamics>
Dynamics& simulation::alloc() noexcept
{
    fatal::ensure(models.can_alloc(1));

    auto& mdl  = models.alloc(dynamics_typeof<Dynamics>());
    mdl.handle = invalid_heap_handle;

    parameters[models.get_id(mdl)].init_from(mdl.type);

    auto& dyn = construct_dyn<Dynamics>(mdl);

    if constexpr (has_input_port<Dynamics>)
        for (int i = 0, e = length(dyn.x); i != e; ++i)
            dyn.x[i].reset();

    if constexpr (has_output_port<Dynamics>)
        for (int i = 0, e = length(dyn.y); i != e; ++i)
            dyn.y[i] = undefined<output_port_id>();

    if constexpr (std::is_same_v<Dynamics, hsm_wrapper>)
        dyn.id = undefined<hsm_id>();

    return dyn;
}

inline bool is_ports_compatible(const model& mdl_src,
                                const int    o_port_index,
                                const model& mdl_dst,
                                const int    i_port_index) noexcept
{
    if (&mdl_src == &mdl_dst)
        return false;

    return is_ports_compatible(mdl_src.type, o_port_index, mdl_dst.type,
                               i_port_index);
}

// inline expected<message_id> get_input_port(model& src, int port_src)
// noexcept
//{
//     return dispatch(
//       src, [&]<typename Dynamics>(Dynamics& dyn) ->
//       expected<message_id> {
//           if constexpr (has_input_port<Dynamics>) {
//               if (port_src >= 0 && port_src < length(dyn.x)) {
//                   return dyn.x[port_src];
//               }
//           }
//
//           return make_error(simulation_errc::input_port_error);
//       });
// }
//
// inline status get_input_port(model& src, int port_src, message_id*&
// p) noexcept
//{
//     return dispatch(src,
//                     [port_src, &p]<typename Dynamics>(Dynamics& dyn)
//                     -> status {
//                         if constexpr (has_input_port<Dynamics>) {
//                             if (port_src >= 0 && port_src <
//                             length(dyn.x)) {
//                                 p = &dyn.x[port_src];
//                                 return success();
//                             }
//                         }
//
//                         return
//                         make_error(simulation_errc::input_port_error);
//                     });
// }
//
// inline expected<block_node_id> get_output_port(model& dst,
//                                                int    port_dst)
//                                                noexcept
//{
//     return dispatch(
//       dst, [&]<typename Dynamics>(Dynamics& dyn) ->
//       expected<block_node_id> {
//           if constexpr (has_output_port<Dynamics>) {
//               if (port_dst >= 0 && port_dst < length(dyn.y))
//                   return dyn.y[port_dst];
//           }
//
//           return make_error(simulation_errc::output_port_error);
//       });
// }
//
// inline status get_output_port(model&          dst,
//                               int             port_dst,
//                               block_node_id*& p) noexcept
//{
//     return dispatch(dst,
//                     [port_dst, &p]<typename Dynamics>(Dynamics& dyn)
//                     -> status {
//                         if constexpr (has_output_port<Dynamics>) {
//                             if (port_dst >= 0 && port_dst <
//                             length(dyn.y)) {
//                                 p = &dyn.y[port_dst];
//                                 return success();
//                             }
//                         }
//
//                         return
//                         make_error(simulation_errc::output_port_error);
//                     });
// }

/////////////////////////////////////////////////////////////////////
///
/// Model implementation

/// Gets the @c fifo of a queue with room for a new message: allocates it if it
/// does not exist and applies the @a overflow policy if it is full.
/// @return The fifo, or nullptr when the new message is forgotten.
inline expected<ring_buffer<dated_message>*> get_queue_fifo(
  simulation&         sim,
  dated_message_id&   fifo,
  const fifo_overflow overflow,
  const i32           capacity) noexcept
{
    auto* ar = sim.dated_messages.try_to_get(fifo);

    if (not ar) {
        if (not sim.dated_messages.can_alloc(1) and
            not sim.dated_messages.grow<2, 1>())
            return make_error(simulation_errc::dated_messages_container_full);

        // A ring buffer keeps one empty slot.
        ar   = &sim.dated_messages.alloc(capacity + 1);
        fifo = sim.dated_messages.get_id(*ar);
    }

    if (not ar->full())
        return ar;

    switch (overflow) {
    case fifo_overflow::grow:
        if (not ar->reserve(ar->capacity() * 2))
            return make_error(simulation_errc::dated_messages_container_full);
        return ar;

    case fifo_overflow::error:
        return make_error(simulation_errc::queue_full);

    case fifo_overflow::replace_first:
        ar->pop_head();
        return ar;

    case fifo_overflow::replace_last:
        ar->pop_tail();
        return ar;

    case fifo_overflow::forget:
        return nullptr;
    }

    unreachable();
}

/// Removes the message sent by the @c lambda: the head of the @c fifo if its
/// date is lower or equal to @a t.
inline void queue_remove_sent_message(simulation&            sim,
                                      const dated_message_id fifo,
                                      const time             t) noexcept
{
    if (auto* ar = sim.dated_messages.try_to_get(fifo))
        if (not ar->empty() and ar->front().date <= t)
            ar->pop_head();
}

/// @return The time advance to the date of the head of the @c fifo.
inline time queue_time_advance(simulation&            sim,
                               const dated_message_id fifo,
                               const time             t) noexcept
{
    if (auto* ar = sim.dated_messages.try_to_get(fifo);
        ar and not ar->empty()) {
        const auto next = ar->front().date - t;
        return next <= time_domain::zero ? time_domain::zero : next;
    }

    return time_domain::infinity;
}

/// Sends the head of the @c fifo. An output port stores one message: the
/// messages with the same date leave one by one with a time advance of zero.
inline status queue_send_head_message(simulation&            sim,
                                      const dated_message_id fifo,
                                      const output_port_id   port) noexcept
{
    if (auto* ar = sim.dated_messages.try_to_get(fifo);
        ar and not ar->empty()) {
        const auto& msg = ar->front().msg;
        return send_message(sim, port, msg[0], msg[1], msg[2]);
    }

    return success();
}

/// Reads the next delay of a queue in its source.
inline expected<time> queue_next_ta(simulation&  sim,
                                    source&      src,
                                    source_data& data) noexcept
{
    if (src.is_empty())
        irt_check(sim.srcs.update_source(src, data));

    const auto ta = time_domain::from_real(src.next());
    if (time_domain::is_abnormal_duration(ta))
        return make_error(simulation_errc::ta_abnormal);

    return ta;
}

inline status queue::lambda(simulation& sim) noexcept
{
    return queue_send_head_message(sim, fifo, y[0]);
}

inline status queue::transition(simulation& sim,
                                time        t,
                                time /*e*/,
                                time /*r*/) noexcept
{
    queue_remove_sent_message(sim, fifo, t);

    // The time advance is constant: the dates of the fifo are sorted.
    for (const auto& msg : get_message(sim, x[0])) {
        auto ar = get_queue_fifo(sim, fifo, overflow, capacity);
        if (not ar)
            return ar.error();

        if (*ar)
            (*ar)->push_tail({ .date = t + ta, .msg = msg });
    }

    sigma = queue_time_advance(sim, fifo, t);

    return success();
}

inline status dynamic_queue::lambda(simulation& sim) noexcept
{
    return queue_send_head_message(sim, fifo, y[0]);
}

inline status dynamic_queue::transition(simulation& sim,
                                        time        t,
                                        time /*e*/,
                                        time /*r*/) noexcept
{
    queue_remove_sent_message(sim, fifo, t);

    const auto lst = get_message(sim, x[0]);

    for (const auto& msg : lst) {
        auto fifo_ar = get_queue_fifo(sim, fifo, overflow, capacity);
        if (not fifo_ar)
            return fifo_ar.error();

        auto* ar = *fifo_ar;
        if (not ar)
            continue;

        auto ta = queue_next_ta(sim, source_ta, src_data);
        if (not ta)
            return ta.error();

        // FIFO: a message never leaves before the previous one.
        const auto date = ar->empty() ? t + *ta
                                      : std::max(t + *ta, ar->back().date);

        ar->push_tail({ .date = date, .msg = msg });
    }

    sigma = queue_time_advance(sim, fifo, t);

    return success();
}

inline status priority_queue::lambda(simulation& sim) noexcept
{
    return queue_send_head_message(sim, fifo, y[0]);
}

inline status priority_queue::transition(simulation& sim,
                                         time        t,
                                         time /*e*/,
                                         time /*r*/) noexcept
{
    queue_remove_sent_message(sim, fifo, t);

    const auto lst = get_message(sim, x[0]);

    for (const auto& msg : lst) {
        auto fifo_ar = get_queue_fifo(sim, fifo, overflow, capacity);
        if (not fifo_ar)
            return fifo_ar.error();

        auto* ar = *fifo_ar;
        if (not ar)
            continue;

        auto ta = queue_next_ta(sim, source_ta, src_data);
        if (not ta)
            return ta.error();

        ar->push_tail({ .date = t + *ta, .msg = msg });

        // Keeps the fifo sorted by date: the new message moves before the
        // messages with a greater date only (the order of arrival is kept
        // for the same date).
        const auto head = ar->head();
        auto       it   = ar->tail();
        while (it != head) {
            auto prev = it;
            --prev;

            if (not((*it).date < (*prev).date))
                break;

            using std::swap;
            swap(*it, *prev);
            it = prev;
        }
    }

    sigma = queue_time_advance(sim, fifo, t);

    return success();
}

inline status single_server_queue::lambda(simulation& sim) noexcept
{
    return queue_send_head_message(sim, fifo, y[0]);
}

inline status single_server_queue::transition(simulation& sim,
                                              time        t,
                                              time /*e*/,
                                              time /*r*/) noexcept
{
    queue_remove_sent_message(sim, fifo, t);

    if (const auto rates = get_message(sim, x[x_rate]); not rates.empty()) {
        auto new_rate = rates.front()[0];
        for (const auto& msg : rates)
            new_rate = std::max(new_rate, msg[0]);

        if (not std::isfinite(new_rate) or new_rate <= zero)
            return make_error(simulation_errc::queue_ta_error);

        // A waiting client starts at the departure of the previous one: its
        // service is the gap between their dates.
        if (auto* ar = sim.dated_messages.try_to_get(fifo);
            ar and ar->ssize() > 1 and new_rate != rate) {
            const auto scale = rate / new_rate;

            auto it       = ar->begin();
            auto prev_old = (*it).date;
            auto prev_new = prev_old;

            for (++it; it != ar->end(); ++it) {
                const auto service = (*it).date - prev_old;
                prev_old           = (*it).date;
                prev_new += service * scale;
                (*it).date = prev_new;
            }
        }

        rate = new_rate;
    }

    const auto arrive = [&](const real v0, const real v1,
                            const real v2) -> status {
        auto fifo_ar = get_queue_fifo(sim, fifo, overflow, capacity);
        if (not fifo_ar)
            return fifo_ar.error();

        auto* ar = *fifo_ar;
        if (not ar)
            return success();

        auto ta = queue_next_ta(sim, source_ta, src_data);
        if (not ta)
            return ta.error();

        // The model wakes up at the date of the head: no date is lower than t
        // and an empty fifo means a free server.
        const auto start = ar->empty() ? t : std::max(t, ar->back().date);

        ar->push_tail({ .date = start + *ta / rate, .msg = { v0, v1, v2 } });
        return success();
    };

    for (const auto& msg : get_message(sim, x[x_batch])) {
        if (not std::isfinite(msg[0]) or msg[0] < zero)
            return make_error(simulation_errc::queue_batch_error);

        for (auto n = std::llround(msg[0]); n > 0; --n)
            irt_check(arrive(zero, zero, zero));
    }

    for (const auto& msg : get_message(sim, x[x_in]))
        irt_check(arrive(msg[0], msg[1], msg[2]));

    const auto* ar = sim.dated_messages.try_to_get(fifo);
    size           = ar ? ar->ssize() : 0;
    sigma          = queue_time_advance(sim, fifo, t);

    return success();
}

// source implementation

inline source::source(const constant_source_id id_) noexcept
  : id{ id_ }
  , type{ source_type::constant }
{}

inline source::source(const binary_file_source_id id_) noexcept
  : id{ id_ }
  , type{ source_type::binary_file }
{}

inline source::source(const text_file_source_id id_) noexcept
  : id{ id_ }
  , type{ source_type::text_file }
{}

inline source::source(const random_source_id id_) noexcept
  : id{ id_ }
  , type{ source_type::random }
{}

inline source::source(const source_type type_, const source_any_id id_) noexcept
  : id(id_)
  , type(type_)
{}

inline source::source(const source& src) noexcept
  : buffer(src.buffer)
  , id(src.id)
  , index(src.index)
  , type(src.type)
{}

inline source::source(source&& src) noexcept
  : buffer(src.buffer)
  , id(src.id)
  , index(src.index)
  , type(src.type)
{
    src.buffer = std::span<double>();
    src.index  = 0;
    src.type   = source_type::constant;
    src.id     = undefined<constant_source_id>();
}

inline source& source::operator=(const source& src) noexcept
{
    if (&src != this) {
        clear();
        type = src.type;
        id   = src.id;
    }

    return *this;
}

inline source& source::operator=(source&& src) noexcept
{
    if (&src != this) {
        buffer = std::exchange(src.buffer, std::span<double>());
        type  = std::exchange(src.type, source_type::constant);
        index = std::exchange(src.index, 0);
        id    = std::exchange(src.id, undefined<constant_source_id>());
    }

    return *this;
}

inline void source::reset(const source_type   type_,
                          const source_any_id id_) noexcept
{
    reset();

    type = type_;
    id   = id_;
}

inline void source::reset(const i64 param) noexcept
{
    reset();

    const auto p_type = left(static_cast<u64>(param));
    const auto p_id   = right(static_cast<u64>(param));

    type = p_type <= ordinal(source_type::random)
             ? enum_cast<source_type>(p_type)
             : source_type::constant;

    switch (type) {
    case source_type::constant:
        id.constant_id = enum_cast<constant_source_id>(p_id);
        break;

    case source_type::text_file:
        id.text_file_id = enum_cast<text_file_source_id>(p_id);
        break;

    case source_type::binary_file:
        id.binary_file_id = enum_cast<binary_file_source_id>(p_id);
        break;

    case source_type::random:
        id.random_id = enum_cast<random_source_id>(p_id);
        break;
    }
}

inline void source::reset() noexcept { index = 0; }

inline bool source::is_defined() const noexcept
{
    switch (type) {
    case source_type::binary_file:
        return irt::is_defined(id.binary_file_id);
    case source_type::constant:
        return irt::is_defined(id.constant_id);
    case source_type::random:
        return irt::is_defined(id.random_id);
    case source_type::text_file:
        return irt::is_defined(id.text_file_id);
    }

    unreachable();
}

inline void source::clear() noexcept
{
    buffer = std::span<double>();
    id     = undefined<constant_source_id>();
    type   = source_type::constant;
    index  = 0;
}

inline bool source::is_empty() const noexcept
{
    return std::cmp_greater_equal(index, buffer.size());
}

inline double source::next() noexcept
{
    debug::ensure(not is_empty());

    if (std::cmp_greater_equal(index, buffer.size()))
        return 0.0;

    const auto old_index = index++;
    return buffer[static_cast<sz>(old_index)];
}

// node implementation

constexpr node::node(const model_id id, const i8 port) noexcept
  : model{ id }
  , port_index{ port }
{}

constexpr node::node(const model_id id, const i8 port, const u32 sum_) noexcept
  : model{ id }
  , port_index{ port }
  , sum{ sum_ }
{}

// input-port implementation

inline constexpr void input_port::reset() noexcept
{
    position = 0;
    size     = 0;
    capacity = 0;
}

// output-port implementation

template<typename Function, typename... Args>
void output_port::for_each(model_store&                           models,
                           data_array<block_node, block_node_id>& nodes,
                           Function&&                             fn,
                           Args&&... args) noexcept
{
    for (auto it = connections.begin(); it != connections.end();) {
        if (it->sum != node::no_sum) {
            std::invoke(fn, nullptr, *it, args...);
            ++it;
        } else if (model* mdl = models.try_to_get(it->model)) {
            std::invoke(fn, mdl, *it, args...);
            ++it;
        } else {
            connections.swap_pop_back(it);
        }
    }

    block_node* prev = nullptr;

    for (auto* block = nodes.try_to_get(next); block;
         block       = nodes.try_to_get(block->next)) {

        for (auto it = block->nodes.begin(); it != block->nodes.end();) {
            if (it->sum != node::no_sum) {
                std::invoke(fn, nullptr, *it, args...);
                ++it;
            } else if (model* mdl = models.try_to_get(it->model)) {
                std::invoke(fn, mdl, *it, args...);
                ++it;
            } else {
                block->nodes.swap_pop_back(it);
            }
        }

        while (not block->nodes.empty() and connections.available() > 0) {
            connections.push_back(block->nodes.back());
            block->nodes.pop_back();
        }

        if (block->nodes.empty()) {
            if (prev == nullptr)
                next = block->next;
            else
                prev->next = block->next;

            nodes.free(*block);
        } else {
            prev = block;
        }
    }
}

} // namespace irt

#endif
