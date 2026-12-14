// Copyright (c) 2024 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#ifndef ORG_VLEPROJECT_IRRITATOR_GLOBAL_HPP
#define ORG_VLEPROJECT_IRRITATOR_GLOBAL_HPP

#include <irritator/core.hpp>

#include <span>

namespace irt {

enum class recorded_path_id : u32 {};

constexpr static const char* themes[] = {
    "Modern",          "Dark",         "Light",     "Bess Dark",
    "Catpuccin Mocha", "Material You", "Fluent UI", "Fluent UI - Light"
};

enum class style_color : u8 {
    background, /** Background of generic, grid, graph, hsm components. */
    background_selection,
    inner_border,
    outer_border,
    component_undefined, /**< Color of undefined object in components. */
    edge,
    edge_hovered,
    edge_active,
    node,
    node_hovered,
    node_active,
    node_2,
    node_2_hovered,
    node_2_active,
    COUNT,
};

struct theme_colors {
    using color_type = std::array<float, 4>;

    static constexpr auto color_size = static_cast<int>(style_color::COUNT);

    static constexpr int color_of(const style_color elem) noexcept
    {
        fatal::ensure(elem != style_color::COUNT);

        return static_cast<int>(elem);
    }

    std::span<const float, 4> operator[](const style_color c) const noexcept
    {
        return std::span(colors[color_of(c)]);
    }

    std::span<float, 4> operator[](const style_color c) noexcept
    {
        return std::span(colors[color_of(c)]);
    }

    std::array<color_type, color_size> colors;
};

struct recorded_paths {
    using name_str = small_string<63>;

    id_data_array<void,
                  recorded_path_id,
                  allocator<new_delete_memory_resource>,
                  path,
                  name_str,
                  i8>
      recs;
};

struct variables {
    recorded_paths                rec_paths;
    theme_colors                  colors;

    std::atomic<i64>       text_file_viewer_max_file_size = 1024 * 1024;
    std::atomic<int>       theme                          = 0;
    std::atomic<log_level> loglevel                       = log_level::info;
};

class config_manager
{
public:
    /** Build a @a variables object from static data. Useful in unit-tests.
     */
    config_manager() noexcept;

    /** Build a @a variables object from the file @a config_path. If it
       fail, the default object from static data is build. Priority is given
       to @a config_path data. */
    explicit config_manager(const path& config_path) noexcept;

    config_manager(config_manager&&) noexcept            = delete;
    config_manager& operator=(config_manager&&) noexcept = delete;

    /// The content of the configuration file.
    vector<char> to_text() const noexcept;

    /// Writes @a text, from @c to_text(), in the configuration file: a task
    /// saves a text built by the thread that changes the configuration.
    std::error_code save(std::span<const char> text) const noexcept;

    std::error_code save() const noexcept;

    variables vars;

private:
    /** Stores the configuration path (@a `$XDG_RUNTIME_DIR/irritator.ini` or
     * @a `%HOMEDIR%/%HOMEPATH&/irritator.ini`) directories. */
    const path m_path;
};

/** Retrieves the path of the file @a "irritator.ini" from the directoy @a
 * conf_dir/irritator-x.y/ where @a conf_dir equals:
 *
 *  - Unix/Linux: Try to the directories @a XDG_CONFIG_HOME, @a HOME or
 * current directory.
 *  - Win32: Use the local application data directory.
 */
path get_config_home(bool log = false) noexcept;

/** Retrives the home directory of the current user:
 * - unix/linux : Get the user home directory from the @a $HOME environment
 *   variable or operating system file entry using @a getpwuid_r otherwise
 *   use the current directory.
 * - win32: Use the @a SHGetKnownFolderPath to retrieves the path of the
 * user directory otherwise use the current directory.
 */
expected<path> get_home_directory() noexcept;

/** Retrieves the path of the application binary (the gui, the CLI or unit
 * test) running this code if it exists. */
expected<path> get_executable_directory() noexcept;

/** Retrieves the path `get_executable_directory/irritator-0.1/components`
 * if it exists. */
expected<path> get_system_component_dir() noexcept;

/** Retrieves the path
 * `CMAKE_INSTALL_FULL_DATAROOTDIR/irritator-0.1/components` if it exists.
 * @TODO Win32 need to use the windows executable or registry to
 * found the correct system folder. On Unix/Linux the path ise install
 * directory but, we can use also the executable path to determine the
 * install directory.
 */
expected<path> get_system_prefix_component_dir() noexcept;

/** Retrieves the path `$HOME/irritator-0.1/components` if it exists. */
expected<path> get_default_user_component_dir() noexcept;

/** Retrieves the path `$HOME/irritator-0.1/settings.ini` if it exists. */
expected<path> get_settings_filename() noexcept;

} // namespace irt

#endif // ORG_VLEPROJECT_IRRITATOR_GLOBAL_HPP
