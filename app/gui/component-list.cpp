// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "component-list.hpp"

#include <algorithm>
#include <cctype>

#include <irritator/format.hpp>

namespace irt {

bool contains_nocase(const std::string_view text,
                     const std::string_view word) noexcept
{
    return std::ranges::search(
             text, word,
             [](const char a, const char b) {
                 return std::tolower(static_cast<unsigned char>(a)) ==
                        std::tolower(static_cast<unsigned char>(b));
             }).begin() != text.end() or
           word.empty();
}

name_str make_unique_name(const component_access& ids,
                          const std::string_view  name) noexcept
{
    const auto is_used = [&](const std::string_view str) noexcept {
        for (const auto id : ids)
            if (ids.components[id].name.sv() == str)
                return true;
        return false;
    };

    auto ret = name_str(name);

    for (auto i = 2; is_used(ret.sv()); ++i) {
        const auto suffix = format_n<16>("-{}", i);
        auto       len    = std::min(name.size(),
                                     name_str::capacity() - 1 - suffix.size());

        // Do not cut a UTF-8 character.
        while (len > 0 and len < name.size() and
               (static_cast<unsigned char>(name[len]) & 0xC0) == 0x80)
            --len;

        format(ret, "{}{}", name.substr(0, len), suffix.sv());
    }

    return ret;
}

bool matches(const component_entry& e, const std::string_view filter) noexcept
{
    std::string_view rest = filter;

    while (not rest.empty()) {
        const auto start = rest.find_first_not_of(' ');
        if (start == std::string_view::npos)
            break;

        rest            = rest.substr(start);
        const auto end  = rest.find(' ');
        const auto word = rest.substr(0, end);
        rest            = end == std::string_view::npos ? std::string_view{}
                                                        : rest.substr(end);

        if (not(contains_nocase(e.name.sv(), word) or
                contains_nocase(e.registry.sv(), word) or
                contains_nocase(e.dir.sv(), word) or
                contains_nocase(e.file.sv(), word)))
            return false;
    }

    return true;
}

static void fill_place(const file_access& fs,
                       const file_path&   f,
                       component_entry&   e) noexcept
{
    e.file = f.path.sv();

    if (const auto* d = fs.dir_paths.try_to_get(f.parent)) {
        e.dir = d->path.sv();

        if (const auto* r = fs.registred_paths.try_to_get(d->parent))
            e.registry = r->name.sv();
    }
}

void component_list::update(const modeling& mod) noexcept
{
    const auto version = mod.version();
    if (version == m_version)
        return;

    m_version = version;
    mod.read([&](const auto& fs, const auto& ids) noexcept { build(fs, ids); });
}

void component_list::build(const file_access&      fs,
                           const component_access& ids) noexcept
{
    m_entries.clear();
    ++m_builds;

    for (const auto id : ids) {
        const auto& c = ids.components[id];
        if (c.type == component_type::none)
            continue;

        auto* e = m_entries.emplace_back();
        if (not e)
            break;

        e->id   = id;
        e->type = c.type;
        e->name = c.name.sv();

        if (const auto* f = fs.file_paths.try_to_get(
              ids.component_file_paths[id].file))
            fill_place(fs, *f, *e);
    }

    std::ranges::sort(m_entries, [](const auto& a, const auto& b) noexcept {
        if (a.name.sv() != b.name.sv())
            return a.name.sv() < b.name.sv();
        if (a.registry.sv() != b.registry.sv())
            return a.registry.sv() < b.registry.sv();
        if (a.dir.sv() != b.dir.sv())
            return a.dir.sv() < b.dir.sv();
        return a.file.sv() < b.file.sv();
    });
}

void library_list::update(const modeling& mod) noexcept
{
    const auto version = mod.version();
    if (version == m_version)
        return;

    m_version = version;
    mod.read([&](const auto& fs, const auto& ids) noexcept { build(fs, ids); });
}

void library_list::build(const file_access&      fs,
                         const component_access& ids) noexcept
{
    m_entries.clear();

    for (const auto id : ids) {
        auto* e = m_entries.emplace_back();
        if (not e)
            break;

        e->info.id   = id;
        e->info.type = ids.components[id].type;
        e->info.name = ids.components[id].name.sv();

        const auto file_id = ids.component_file_paths[id].file;
        if (const auto* f = fs.file_paths.try_to_get(file_id)) {
            e->file_id = file_id;
            e->dir_id  = f->parent;
            fill_place(fs, *f, e->info);
        }
    }

    for (const auto& f : fs.file_paths) {
        if (f.type == file_type::component_file)
            continue;

        auto* e = m_entries.emplace_back();
        if (not e)
            break;

        e->kind    = f.type;
        e->file_id = fs.file_paths.get_id(f);
        e->dir_id  = f.parent;
        fill_place(fs, f, e->info);
    }

    std::ranges::sort(m_entries, [](const auto& a, const auto& b) noexcept {
        if (a.dir_id != b.dir_id)
            return ordinal(a.dir_id) < ordinal(b.dir_id);
        if (a.kind != b.kind)
            return ordinal(a.kind) < ordinal(b.kind);
        if (a.label() != b.label())
            return a.label() < b.label();
        return a.info.file.sv() < b.info.file.sv();
    });
}

std::span<const library_entry> library_list::in_directory(
  const dir_path_id id) const noexcept
{
    const auto r = std::ranges::equal_range(
      std::span(m_entries.data(), m_entries.size()), ordinal(id),
      std::ranges::less{},
      [](const auto& e) noexcept { return ordinal(e.dir_id); });

    return std::span(r.begin(), r.end());
}

/// Calls @a fn once for each component used directly by @a c.
template<typename Function>
static void for_each_child_component(const component_access& ids,
                                     const component&        c,
                                     Function&&              fn) noexcept
{
    switch (c.type) {
    case component_type::generic:
        if (const auto* g = ids.generic_components.try_to_get(c.id.generic_id))
            for (const auto& ch : g->children)
                if (ch.type == child_type::component)
                    fn(ch.id.compo_id);
        break;

    case component_type::grid:
        if (const auto* g = ids.grid_components.try_to_get(c.id.grid_id))
            for (const auto& use : g->uses())
                fn(use.id);
        break;

    case component_type::graph:
        if (const auto* gc = ids.graph_components.try_to_get(c.id.graph_id))
            if (const auto* g = ids.graph_of(*gc))
                for (const auto& use : g->component_uses)
                    fn(use.id);
        break;

    default:
        break;
    }
}

bool component_list::contains(const component_access& ids,
                              const component_id      id) noexcept
{
    if (id == m_loop_parent)
        return true;

    if (not ids.exists(id))
        return false;

    const auto index = get_index(id);
    if (index >= m_loops.size() and
        not m_loops.resize(index + 1, loop::unknown))
        return false;

    switch (m_loops[index]) {
    case loop::yes:
        return true;
    case loop::no:
    case loop::visiting: // A loop that already exists elsewhere.
        return false;
    case loop::unknown:
        break;
    }

    m_loops[index] = loop::visiting;

    auto found = false;
    for_each_child_component(ids, ids.components[id],
                             [&](const component_id ch) noexcept {
                                 found = found or contains(ids, ch);
                             });

    m_loops[get_index(id)] = found ? loop::yes : loop::no;
    return found;
}

bool component_list::makes_loop(const component_access& ids,
                                const component_id      parent,
                                const component_id      child) noexcept
{
    if (is_undefined(parent) or is_undefined(child))
        return false;

    if (parent != m_loop_parent or m_builds != m_loop_builds) {
        m_loops.clear();
        m_loop_parent = parent;
        m_loop_builds = m_builds;
    }

    return contains(ids, child);
}

component_id find_recursive_use(
  const component_access&              ids,
  const component_id                   parent,
  const std::span<const component_use> uses) noexcept
{
    for (const auto& use : uses)
        if (ids.exists(use.id) and not ids.can_add(parent, use.id))
            return use.id;

    return undefined<component_id>();
}

void log_recursive_use(const component_access& ids,
                       const component_id      parent,
                       const component_id      child) noexcept
{
    log(log_level::error, [&](auto& m) noexcept {
        format(m, "modeling: {} is not changed, {} contains it",
               ids.components[parent].name.sv(),
               ids.components[child].name.sv());
    });
}

void build_cell_entries(const project&          pj,
                        const component_access& ids,
                        const tree_node_id      parent,
                        vector<cell_entry>&     out) noexcept
{
    out.clear();

    const auto* tn = pj.tree_nodes.try_to_get(parent);
    if (not tn)
        return;

    for (auto* ch = tn->tree.get_child(); ch; ch = ch->tree.get_sibling()) {
        if (not ids.exists(ch->id))
            continue;

        auto it = std::ranges::find_if(
          out, [&](const auto& e) noexcept { return e.id == ch->id; });

        if (it != out.end()) {
            ++it->count;
            continue;
        }

        if (auto* e = out.emplace_back()) {
            e->tn    = pj.tree_nodes.get_id(*ch);
            e->id    = ch->id;
            e->type  = ids.components[ch->id].type;
            e->name  = ids.components[ch->id].name.sv();
            e->count = 1;
        }
    }

    std::ranges::sort(out, [](const auto& a, const auto& b) noexcept {
        return a.name.sv() < b.name.sv();
    });
}

} // namespace irt
