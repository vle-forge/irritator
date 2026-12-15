// Copyright (c) 2023 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#ifndef ORG_VLEPROJECT_IRRITATOR_2023_MODELING_HELPERS_HPP
#define ORG_VLEPROJECT_IRRITATOR_2023_MODELING_HELPERS_HPP

#include <irritator/core.hpp>
#include <irritator/file.hpp>
#include <irritator/format.hpp>
#include <irritator/global.hpp>
#include <irritator/helpers.hpp>
#include <irritator/modeling.hpp>

#include <fmt/format.h>

namespace irt {

constexpr inline auto split(const std::string_view str,
                            const char             delim = '_') noexcept
  -> std::pair<std::string_view, std::string_view>
{
    if (const auto pos = str.find_last_of(delim);
        pos != std::string_view::npos) {
        if (std::cmp_less(pos + 1, str.size())) {
            return std::make_pair(str.substr(0, pos),
                                  str.substr(pos + 1, std::string_view::npos));
        } else {
            return std::make_pair(str.substr(0, pos), std::string_view{});
        }
    } else {
        return std::make_pair(str, std::string_view{});
    }
}

static_assert(split("m_0", '_').first == std::string_view("m"));
static_assert(split("m_0", '_').second == std::string_view("0"));
static_assert(split("m_123", '_').first == std::string_view("m"));
static_assert(split("m_123", '_').second == std::string_view("123"));
static_assert(split("m", '_').first == std::string_view("m"));
static_assert(split("m", '_').second == std::string_view{});
static_assert(split("m_", '_').first == std::string_view("m"));
static_assert(split("m_", '_').second == std::string_view{});

inline file_path_id get_file_from_component(const component_access& ids,
                                            const file_access&      fs,
                                            const component_id      compo_id,
                                            const std::string_view str) noexcept
{
    if (ids.exists(compo_id)) {
        const auto& filepath = ids.component_file_paths[compo_id];

        if (const auto* f = fs.file_paths.try_to_get(filepath.file))
            if (const auto* d = fs.dir_paths.try_to_get(f->parent)) {
                for (const auto f_id : d->children) {
                    const auto* child = fs.file_paths.try_to_get(f_id);
                    if (child and child->path.sv() == str)
                        return f_id;
                }
            }
    }

    return undefined<file_path_id>();
}

/// Checks if the file path string has the corresponding @c type extension.
constexpr bool has_extension(
  const std::string_view filename,
  file_type              type = file_type::component_file) noexcept
{
    if (auto dot = filename.find_last_of('.'); dot != std::string_view::npos) {
        const auto ext = filename.substr(dot);
        return ext == file_type_names[ordinal(type)];
    }

    return false;
}

/// Detect the type of the file according to the file extension.
///
/// @param filename a string buffer where retrieve extension and compare with
/// irritator known extension.
/// @return The irritator file type known or @c file_type::undefined_file
/// otherwise.
///
constexpr file_type get_extension(const std::string_view filename) noexcept
{
    if (auto dot = filename.find_last_of('.'); dot != std::string_view::npos) {
        const auto ext = filename.substr(dot);

        for (sz i = 0; i < std::size(file_type_names); ++i)
            if (file_type_names[i] == ext)
                return enum_cast<file_type>(i);
    }

    return file_type::undefined_file;
}

inline std::optional<path> make_file(const registred_path& r,
                                     const dir_path&       d,
                                     const file_path&      f) noexcept
{
    debug::ensure(not r.path.empty());
    debug::ensure(not d.path.empty());
    debug::ensure(not f.path.empty());

    auto ret = path{ r.path.sv() };
    if (not ret.can_append(d.path.sv()))
        return std::nullopt;

    ret /= d.path.sv();
    if (not ret.can_append(f.path.sv()))
        return std::nullopt;

    ret /= f.path.sv();

    return ret;
}

struct component_filenames {
    path component;
    path description;
};

inline auto make_component_files(const file_access&      fs,
                                 const component_access& ids,
                                 const component_id      id) noexcept
  -> std::optional<component_filenames>
{
    const auto& file_path = ids.component_file_paths[id];

    if (const auto* fp = fs.file_paths.try_to_get(file_path.file)) {
        if (const auto* dir = fs.dir_paths.try_to_get(fp->parent)) {
            if (const auto* reg = fs.registred_paths.try_to_get(dir->parent)) {
                try {
                    path base(reg->path.sv());
                    base /= dir->path.sv();
                    base /= fp->path.sv();
                    base.replace_extension(file_type::component_file);

                    path desc(base);
                    desc.replace_extension(file_type::txt_file);

                    return component_filenames{ .component   = base,
                                                .description = desc };
                } catch (...) {
                }
            }
        }
    }

    return std::nullopt;
}

inline std::optional<path> make_file(const file_access&         fs,
                                     const component_file_path& c) noexcept
{
    if (const auto* fp = fs.file_paths.try_to_get(c.file)) {
        if (const auto* dir = fs.dir_paths.try_to_get(fp->parent)) {
            if (const auto* reg = fs.registred_paths.try_to_get(dir->parent)) {
                path file(reg->path.sv());
                file /= dir->path.sv();
                file /= fp->path.sv();
                return file;
            }
        }
    }

    return std::nullopt;
}

inline std::optional<path> make_file(const file_access& fs,
                                     const file_path_id f) noexcept
{
    if (auto* file = fs.file_paths.try_to_get(f))
        if (auto* dir = fs.dir_paths.try_to_get(file->parent))
            if (auto* reg = fs.registred_paths.try_to_get(dir->parent))
                return make_file(*reg, *dir, *file);

    return std::nullopt;
}

/// Checks the type of \c component pointed by the \c tree_node \c.
///
/// \return true in the underlying \c component in the \c tree_node \c is a
/// graph or a grid otherwise return false. If the component does not exists
/// this function returns false.
inline bool component_is_grid_or_graph(const component_access& ids,
                                       const tree_node&        tn) noexcept
{
    if (ids.exists(tn.id)) {
        return any_equal(ids.components[tn.id].type,
                         component_type::graph,
                         component_type::grid);
    }

    return false;
}

template<typename Function>
void for_each_model(const simulation& sim,
                    const tree_node&  tn,
                    Function&&        f) noexcept
{
    for (sz i = 0, e = tn.unique_id_to_model_id.data.size(); i < e; ++i) {
        const auto mdl_id = tn.unique_id_to_model_id.data[i].value.mdl_id;
        if (const auto* mdl = sim.models.try_to_get(mdl_id); mdl)
            std::invoke(std::forward<Function>(f),
                        tn.unique_id_to_model_id.data[i].id.sv(),
                        *mdl);
    }
}

/// Registers the recorded paths of the configuration in @a fs, sorted by
/// priority: the GUI and the command line search the components in the same
/// registries, in the same order.
/// @return The number of registered paths.
int register_recorded_paths(file_access&          fs,
                            const recorded_paths& paths) noexcept;

/// Gives the graph component @a id a dot file, next to its component file and
/// with the same name: a graph built in the editor is saved and read again
/// from this file. A graph component that has a file keeps it.
/// @return The dot file, or @c undefined<file_path_id>() if @a id is not a
/// graph component or has no component file.
file_path_id assign_dot_file(file_access&       fs,
                             component_access&  ids,
                             const component_id id) noexcept;

/// Registers the directory @a dir under the name @a name and creates it on
/// the disk.
expected<registred_path_id> make_registred_dir(modeling&        mod,
                                               std::string_view name,
                                               std::string_view dir) noexcept;

/// Allocates the sub-directory @a name of @a reg and creates it on the disk.
expected<dir_path_id> make_dir(modeling&         mod,
                               registred_path_id reg,
                               std::string_view  name) noexcept;

/// A light color of hue taken from a hash of @a name: the same name always gets
/// the same color, and two names rarely get close ones.
color component_color(std::string_view name) noexcept;

/// Saves the component @a id in a new file @a file of @a dir. A component still
/// in the default white gets the component_color() of its file name without
/// extension: the generated components often keep a default name.
expected<file_path_id> save_component(modeling&        mod,
                                      dir_path_id      dir,
                                      component_id     id,
                                      std::string_view file) noexcept;

/// Writes @a bytes in the file @a id, replaced if it exists.
status write_file(modeling&           mod,
                  file_path_id        id,
                  std::span<const u8> bytes) noexcept;

/// Saves the project of the component @a top in a new file @a file of @a dir:
/// a simulation over [0, @a end], whose observers are added by
/// @c observe(project&) -> status.
template<typename Observe>
expected<file_path_id> save_project(modeling&              mod,
                                    const dir_path_id      dir,
                                    const std::string_view file,
                                    const component_id     top,
                                    const time             end,
                                    Observe&&              observe) noexcept
{
    const auto file_id = mod.write([&](auto& fs, auto&) {
        return fs.alloc_file(dir, file, file_type::project_file);
    });

    if (is_undefined(file_id))
        return make_error(modeling_errc::file_error);

    return mod.read(
      [&](const auto& fs, const auto& ids) -> expected<file_path_id> {
          project pj;
          pj.project_file = file_id;
          pj.sim.limits.set_bound(time_domain::zero, end);
          irt_check(pj.set(ids, fs, top));
          irt_check(observe(pj));
          irt_check(pj.save(fs, ids));

          return file_id;
      });
}

} // namespace irt

#endif
