// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "dama.hpp"

#include <irritator/format.hpp>

#include <cstdio>
#include <optional>
#include <string_view>

namespace {

constexpr std::string_view
  usage = "usage:\n"
          "  irritator-dama components directory\n"
          "      Writes the components of the experiments in "
          "directory/dama-*.\n"
          "  irritator-dama reliability file.csv\n"
          "      The reliability of the decisions of the supervisor.\n"
          "  irritator-dama closed-loop file.csv [--grid grid.csv]\n"
          "      The experiments of the review: the grid of thresholds, the\n"
          "      configurations of the closed loop, the paired comparisons.\n";

std::optional<irt::file> open_csv(const std::string_view name) noexcept
{
    auto f = irt::file::open(irt::path(name),
                             irt::file_mode(irt::file_open_options::write));
    if (not f) {
        fmt::print(stderr, "irritator-dama: fail to open {}\n", name);
        return std::nullopt;
    }

    return std::move(*f);
}

int report(const irt::status& st, const std::string_view what) noexcept
{
    if (st)
        return 0;

    fmt::print(stderr, "irritator-dama: {} fails: {}\n", what, st.error());
    return 1;
}

} // namespace

int main(int argc, const char* argv[])
{
    const auto args = std::span<const char*>(argv,
                                             static_cast<std::size_t>(argc));

    if (args.size() == 3 and std::string_view(args[1]) == "components")
        return report(irt::dama::generate(args[2]), "components");

    if (args.size() == 3 and std::string_view(args[1]) == "reliability") {
        auto csv = open_csv(args[2]);
        return csv ? report(irt::dama::run_reliability(*csv, stdout),
                            "reliability")
                   : 1;
    }

    if ((args.size() == 3 or
         (args.size() == 5 and std::string_view(args[3]) == "--grid")) and
        std::string_view(args[1]) == "closed-loop") {
        auto csv  = open_csv(args[2]);
        auto grid = args.size() == 5 ? open_csv(args[4]) : std::nullopt;
        if (not csv or (args.size() == 5 and not grid))
            return 1;

        return report(
          irt::dama::run_review(*csv, grid ? &*grid : nullptr, stdout),
          "closed-loop");
    }

    fmt::print(stderr, "{}", usage);
    return 1;
}
