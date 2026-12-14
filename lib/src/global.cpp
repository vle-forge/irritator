// Copyright (c) 2024 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/file.hpp>
#include <irritator/format.hpp>
#include <irritator/global.hpp>

#include <charconv>

#include <fmt/format.h>

namespace irt {

static void do_build_default(variables& v) noexcept
{
    {
        auto& paths = v.rec_paths;

        paths.recs.grow<2, 1>(16);

        if (auto sys = get_system_component_dir(); sys.has_value()) {
            auto       ec       = std::error_code{};
            const auto std_path = sys->to_std_path();

            if (std::filesystem::exists(std_path, ec)) {
                const auto  id  = paths.recs.alloc_id();
                const auto  u8  = std_path.u8string();
                const auto* ptr = reinterpret_cast<const char*>(u8.c_str());
                const auto  len = u8.size();

                paths.recs.template get<path>(id) = std::string_view(ptr, len);
                paths.recs.template get<recorded_paths::name_str>(
                  id)                           = "system";
                paths.recs.template get<i8>(id) = 20;
            }
        }

        if (auto sys = get_system_prefix_component_dir(); sys.has_value()) {
            auto       ec       = std::error_code{};
            const auto std_path = sys->to_std_path();

            if (std::filesystem::exists(std_path, ec)) {
                const auto  id  = paths.recs.alloc_id();
                const auto  u8  = std_path.u8string();
                const auto* ptr = reinterpret_cast<const char*>(u8.c_str());
                const auto  len = u8.size();

                paths.recs.template get<path>(id) = std::string_view(ptr, len);
                paths.recs.template get<recorded_paths::name_str>(
                  id)                           = "p-system";
                paths.recs.template get<i8>(id) = 10;
            }
        }

        if (auto sys = get_default_user_component_dir(); sys.has_value()) {
            auto       ec       = std::error_code{};
            const auto std_path = sys->to_std_path();

            if (std::filesystem::exists(std_path, ec)) {
                const auto  id  = paths.recs.alloc_id();
                const auto  u8  = std_path.u8string();
                const auto* ptr = reinterpret_cast<const char*>(u8.c_str());
                const auto  len = u8.size();

                paths.recs.template get<path>(id) = std::string_view(ptr, len);
                paths.recs.template get<recorded_paths::name_str>(id) = "user";
                paths.recs.template get<i8>(id)                       = 0;
            }
        }
    }

    v.loglevel = log_level::info;
    v.theme    = 0;
}

static constexpr std::string_view spaces = " \t\r\f\v";

/// The name of a recorded path is quoted when it contains spaces: the
/// priority and the path follow the name on the line.
static bool need_quotes(const std::string_view name) noexcept
{
    return name.find_first_of(spaces) != std::string_view::npos or
           name.front() == '"';
}

static vector<char> do_format(const variables& vars) noexcept
{
    vector<char> text;
    auto         out = std::back_inserter(text);

    fmt::format_to(out, "# irritator 0.x\n");
    fmt::format_to(out, "[paths]\n");

    {
        const auto& conf = vars.rec_paths;

        const auto& paths = conf.recs.template get<path>();
        const auto& names = conf.recs.template get<recorded_paths::name_str>();
        const auto& priorities = conf.recs.template get<i8>();

        for (const auto id : conf.recs) {
            if (paths[id].empty() or names[id].empty())
                continue;

            const auto name     = names[id].sv();
            const auto priority = static_cast<int>(priorities[id]);

            if (need_quotes(name))
                fmt::format_to(out, "\"{}\" {} {}\n", name, priority,
                               paths[id].sv());
            else
                fmt::format_to(out, "{} {} {}\n", name, priority,
                               paths[id].sv());
        }
    }

    const auto theme = vars.theme.load();

    fmt::format_to(out, "[options]\n");
    fmt::format_to(out, "log-level={}\n",
                   log_level_names[ordinal(vars.loglevel.load())]);
    fmt::format_to(out, "text-file-viewer-max-file-size={}\n",
                   vars.text_file_viewer_max_file_size.load());

    fmt::format_to(out, "[themes]\n");
    fmt::format_to(out, "selected={}\n",
                   0 <= theme and theme < static_cast<int>(std::size(themes))
                     ? themes[theme]
                     : themes[0]);

    return text;
}

/// Written in a temporary file then renamed: a crash during the write keeps
/// the previous configuration.
static std::error_code do_save(const path&                 filename,
                               const std::span<const char> text) noexcept
{
    const auto std_path = filename.to_std_path();
    auto       std_tmp  = std_path;
    std_tmp += ".tmp";

    const auto u8  = std_tmp.u8string();
    const auto tmp = path{ std::string_view(
      reinterpret_cast<const char*>(u8.c_str()), u8.size()) };

    auto file = file::try_open(tmp, file_mode{ file_open_options::write });
    if (not file.has_value())
        return std::make_error_code(
          std::errc(std::errc::no_such_file_or_directory));

    if (std::fwrite(text.data(), 1, text.size(), file->to_file()) !=
        text.size())
        return std::make_error_code(std::errc(std::errc::io_error));

    if (not file->close())
        return std::make_error_code(std::errc(std::errc::io_error));

    auto ec = std::error_code{};
    std::filesystem::rename(std_tmp, std_path, ec);
    return ec;
}

enum class ini_section : u8 { none, options, paths, themes };

static constexpr std::string_view trim(const std::string_view str) noexcept
{
    const auto first = str.find_first_not_of(spaces);
    if (first == std::string_view::npos)
        return {};

    const auto last = str.find_last_not_of(spaces);
    return str.substr(first, last - first + 1u);
}

static ini_section read_section(const std::string_view name) noexcept
{
    if (name == "options")
        return ini_section::options;
    if (name == "paths")
        return ini_section::paths;
    if (name == "themes")
        return ini_section::themes;

    return ini_section::none;
}

static std::optional<i64> read_integer(const std::string_view value) noexcept
{
    i64        i   = 0;
    const auto end = value.data() + value.size();

    if (const auto ret = std::from_chars(value.data(), end, i);
        ret.ec == std::errc{} and ret.ptr == end)
        return i;

    return std::nullopt;
}

static void read_option(variables&             vars,
                        const std::string_view key,
                        const std::string_view value) noexcept
{
    if (key == "log-level") {
        for (sz i = 0; i < std::size(log_level_names); ++i)
            if (log_level_names[i] == value)
                vars.loglevel = static_cast<log_level>(i);
    } else if (key == "text-file-viewer-max-file-size") {
        if (const auto i = read_integer(value); i.has_value() and *i > 0)
            vars.text_file_viewer_max_file_size = *i;
    }
}

static void read_theme(variables&             vars,
                       const std::string_view key,
                       const std::string_view value) noexcept
{
    if (key != "selected")
        return;

    vars.theme = 0;
    for (int i = 0, e = static_cast<int>(std::size(themes)); i != e; ++i)
        if (value == themes[i])
            vars.theme = i;
}

static recorded_path_id find_name(const recorded_paths&  rec_paths,
                                  const recorded_path_id search) noexcept
{
    const auto& names = rec_paths.recs.get<recorded_paths::name_str>();

    for (const auto id : rec_paths.recs) {
        if (id != search) {
            if (names[id] == names[search])
                return id;
        }
    }

    return undefined<recorded_path_id>();
}

/// Reads a `name priority path` line: the path is the end of the line, it
/// can contain spaces and any character.
static void read_recorded_path(variables&             vars,
                               const std::string_view line) noexcept
{
    auto name = std::string_view{};
    auto rest = std::string_view{};

    if (line.front() == '"') {
        const auto end = line.find('"', 1u);
        if (end == std::string_view::npos)
            return;

        name = line.substr(1u, end - 1u);
        rest = line.substr(end + 1u);
    } else {
        const auto end = line.find_first_of(spaces);
        if (end == std::string_view::npos)
            return;

        name = line.substr(0, end);
        rest = line.substr(end);
    }

    rest           = trim(rest);
    const auto sep = rest.find_first_of(spaces);
    if (name.empty() or sep == std::string_view::npos)
        return;

    const auto priority = read_integer(rest.substr(0, sep));
    const auto dir      = trim(rest.substr(sep));
    if (dir.empty())
        return;

    {
        auto& rec_paths = vars.rec_paths;
        if (not(rec_paths.recs.can_alloc(1) or rec_paths.recs.grow<3, 2>(1)))
            return;

        const auto id  = rec_paths.recs.alloc_id();
        const auto idx = get_index(id);

        rec_paths.recs.get<recorded_paths::name_str>()[idx] = name;
        rec_paths.recs.get<path>()[idx]                     = dir;
        rec_paths.recs.get<i8>()[idx]                       = static_cast<i8>(
          std::clamp(priority.value_or(10), i64{ INT8_MIN }, i64{ INT8_MAX }));

        if (const auto f_id = find_name(rec_paths, id); is_defined(f_id))
            rec_paths.recs.free(f_id);
    }
}

/// One element per line, spaces around are ignored:
/// - `# comment` or `; comment`, only at the beginning of a line because a
///   path can contain these characters,
/// - `[section]`,
/// - `key = value` in the options and themes sections,
/// - `name priority path` in the paths section, `"name"` if it has spaces.
///
/// The unknown sections, keys and values are ignored: the file can come from
/// another version of irritator.
static void do_parse(variables& vars, std::string_view buffer) noexcept
{
    auto section = ini_section::none;

    while (not buffer.empty()) {
        const auto eol  = buffer.find('\n');
        const auto line = trim(buffer.substr(0, eol));
        buffer          = eol == std::string_view::npos ? std::string_view{}
                                                        : buffer.substr(eol + 1u);

        if (line.empty() or line.front() == '#' or line.front() == ';')
            continue;

        if (line.front() == '[') {
            section = line.size() >= 2u and line.back() == ']'
                        ? read_section(trim(line.substr(1u, line.size() - 2u)))
                        : ini_section::none;
            continue;
        }

        if (section == ini_section::paths) {
            read_recorded_path(vars, line);
        } else if (const auto eq = line.find('=');
                   eq != std::string_view::npos) {
            const auto key   = trim(line.substr(0, eq));
            const auto value = trim(line.substr(eq + 1u));

            if (section == ini_section::options)
                read_option(vars, key, value);
            else if (section == ini_section::themes)
                read_theme(vars, key, value);
        }
    }
}

static std::error_code do_load(const path& filename, variables& vars) noexcept
{
    auto file = file::try_open(filename, file_mode{ file_open_options::read });
    if (not file.has_value())
        return std::make_error_code(
          std::errc(std::errc::no_such_file_or_directory));

    const auto buffer = file->read_entire_file();
    do_parse(vars, std::string_view{ buffer.data(), buffer.size() });

    return std::error_code{};
}

config_manager::config_manager() noexcept { do_build_default(vars); }

config_manager::config_manager(const path& config_path) noexcept
  : m_path{ config_path }
{
    do_build_default(vars);

    if (do_load(config_path, vars)) {
        if (save()) {
            std::fprintf(stderr, "Fail to store configuration in %s\n",
                         config_path.c_str());
        }
    }
}

vector<char> config_manager::to_text() const noexcept
{
    return do_format(vars);
}

std::error_code config_manager::save(
  const std::span<const char> text) const noexcept
{
    return do_save(m_path, text);
}

std::error_code config_manager::save() const noexcept
{
    return save(to_text());
}

} // namespace irt
