// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#ifndef IRRITATOR_TEST_UTILS_HPP
#define IRRITATOR_TEST_UTILS_HPP

#include <irritator/core.hpp>
#include <irritator/file.hpp>

#include <concepts>
#include <ostream>

namespace irt {

/// Prints a date in the messages of boost::ut when time is not a real.
template<typename T>
    requires(std::same_as<T, time> and not std::floating_point<T>)
std::ostream& operator<<(std::ostream& os, const T& t)
{
    return os << time_domain::to_real(t);
}

} // namespace irt

/// A date or a duration of the tests: @c 10_t, @c 0.5_t.
constexpr irt::time operator""_t(const unsigned long long value) noexcept
{
    return irt::time_domain::from_real(static_cast<irt::real>(value));
}

constexpr irt::time operator""_t(const long double value) noexcept
{
    return irt::time_domain::from_real(static_cast<irt::real>(value));
}

#endif