// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#ifndef ORG_VLEPROJECT_IRRITATOR_APP_COMPONENT_LIST_2026
#define ORG_VLEPROJECT_IRRITATOR_APP_COMPONENT_LIST_2026

#include <irritator/modeling.hpp>

#include <limits>
#include <span>
#include <string_view>

namespace irt {

/// A component as the selectors show it: its name and where it is saved.
struct component_entry {
    component_id       id   = undefined<component_id>();
    component_type     type = component_type::none;
    name_str           name;
    name_str           registry; ///< Empty for a component never saved.
    directory_path_str dir;
    file_path_str      file;

    bool is_saved() const noexcept { return not file.empty(); }
};

/// @return True if @a word is empty or in @a text, case ignored.
bool contains_nocase(std::string_view text, std::string_view word) noexcept;

/// @return @a name if no component has it, or @a name followed by the first
/// free number from 2: `cell-2`.
name_str make_unique_name(const component_access& ids,
                          std::string_view        name) noexcept;

/// @return True if every word of @a filter is in the name, the registry, the
/// directory or the file of @a e, case ignored.
bool matches(const component_entry& e, std::string_view filter) noexcept;

/**
 * The components sorted by name then by place, saved or not, rebuilt when the
 * modeling changes. It also knows the components that would contain
 * themselves if they were used in a parent.
 */
class component_list
{
public:
    /// Rebuilds the entries if the version of the modeling changed.
    void update(const modeling& mod) noexcept;

    void build(const file_access& fs, const component_access& ids) noexcept;

    std::span<const component_entry> entries() const noexcept
    {
        return std::span(m_entries.data(), m_entries.size());
    }

    /// @return True if @a child is @a parent or contains it: using @a child in
    /// @a parent would make an infinite tree.
    bool makes_loop(const component_access& ids,
                    const component_id      parent,
                    const component_id      child) noexcept;

private:
    vector<component_entry> m_entries;
    u64                     m_version = std::numeric_limits<u64>::max();

    // The answers of makes_loop() for one parent, valid until a rebuild.
    enum class loop : u8 { unknown, visiting, yes, no };
    vector<loop> m_loops;
    component_id m_loop_parent = undefined<component_id>();
    u64          m_builds      = 0;
    u64          m_loop_builds = std::numeric_limits<u64>::max();

    bool contains(const component_access& ids, const component_id id) noexcept;
};

/// A component or another file, as the library shows it.
struct library_entry {
    component_entry info; ///< Without id, type and name for another file.
    dir_path_id     dir_id  = undefined<dir_path_id>();
    file_path_id    file_id = undefined<file_path_id>();
    file_type       kind    = file_type::component_file;

    /// The name is in the file: an unreadable component may have none.
    std::string_view label() const noexcept
    {
        return info.name.empty() ? info.file.sv() : info.name.sv();
    }
};

/// The components, readable or not, and the files of every directory, rebuilt
/// when the modeling changes.
class library_list
{
public:
    /// Rebuilds the entries if the version of the modeling changed.
    void update(const modeling& mod) noexcept;

    void build(const file_access& fs, const component_access& ids) noexcept;

    /// The entries of a directory sorted by kind then by label. An undefined
    /// @a id gives the components without file.
    std::span<const library_entry> in_directory(dir_path_id id) const noexcept;

private:
    vector<library_entry> m_entries;
    u64                   m_version = std::numeric_limits<u64>::max();
};

/// @return The first component of @a uses that contains @a parent, or is
/// @a parent: an undefined id if none would make an infinite tree.
component_id find_recursive_use(const component_access&        ids,
                                component_id                   parent,
                                std::span<const component_use> uses) noexcept;

/// Tells the user that @a parent refuses @a child, which contains it.
void log_recursive_use(const component_access& ids,
                       component_id            parent,
                       component_id            child) noexcept;

/// A component used by the children of a tree node, as the model selector
/// shows it: a grid cell or a graph node.
struct cell_entry {
    tree_node_id   tn   = undefined<tree_node_id>(); ///< Its first child.
    component_id   id   = undefined<component_id>();
    component_type type = component_type::none;
    name_str       name;
    int            count = 0; ///< The children that use this component.
};

/// The components of the children of @a parent, sorted by name. A @a parent
/// unknown gives an empty list.
void build_cell_entries(const project&          pj,
                        const component_access& ids,
                        const tree_node_id      parent,
                        vector<cell_entry>&     out) noexcept;

} // namespace irt

#endif
