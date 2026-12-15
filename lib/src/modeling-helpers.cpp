// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/modeling-helpers.hpp>

#include <cstdio>
#include <filesystem>

namespace irt {

// file_access::create_directories() fails on an existing directory: an
// output directory can be written again.
static bool is_directory(const path& p) noexcept
{
    std::error_code ec;
    return std::filesystem::is_directory(p.to_std_path(), ec);
}

int register_recorded_paths(file_access&          fs,
                            const recorded_paths& paths) noexcept
{
    const auto& dirs       = paths.recs.get<path>();
    const auto& names      = paths.recs.get<recorded_paths::name_str>();
    const auto& priorities = paths.recs.get<i8>();

    int registered = 0;
    for (const auto id : paths.recs) {
        const auto reg_id = fs.alloc_registred(names[id].sv(), priorities[id]);

        if (auto* reg = fs.registred_paths.try_to_get(reg_id)) {
            reg->path = dirs[id].sv();
            ++registered;
        }
    }

    return registered;
}

file_path_id assign_dot_file(file_access&       fs,
                             component_access&  ids,
                             const component_id id) noexcept
{
    if (not ids.exists(id) or ids.components[id].type != component_type::graph)
        return undefined<file_path_id>();

    auto* gc = ids.graph_components.try_to_get(ids.components[id].id.graph_id);
    if (not gc)
        return undefined<file_path_id>();

    auto* g = ids.graph_of(*gc);
    if (not g)
        return undefined<file_path_id>();

    if (fs.file_paths.try_to_get(g->file))
        return g->file;

    const auto* compo_file = fs.file_paths.try_to_get(
      ids.component_file_paths[id].file);
    if (not compo_file)
        return undefined<file_path_id>();

    auto name = compo_file->path.sv();
    if (const auto dot = name.rfind('.'); dot != std::string_view::npos)
        name = name.substr(0, dot);

    const auto filename = format_n<file_path_str::capacity()>("{}.dot", name);
    auto file = fs.find_file_in_directory(compo_file->parent, filename.sv(),
                                          file_type::dot_file);
    if (not is_defined(file))
        file = fs.alloc_file(compo_file->parent, filename.sv(),
                             file_type::dot_file);

    if (not is_defined(file))
        return undefined<file_path_id>();

    // The graph replaces the one read from this file: the components that
    // share the file read the new graph, as they will from the disk.
    if (auto* cached = ids.find_graph(file); cached and cached != g) {
        *cached      = std::move(*g);
        cached->file = file;
        ids.graphs.free(gc->g_id);
        gc->g_id = ids.graphs.get_id(*cached);
    } else {
        g->file = file;
    }

    return file;
}

expected<registred_path_id> make_registred_dir(
  modeling&              mod,
  const std::string_view name,
  const std::string_view dir) noexcept
{
    return mod.write([&](auto& fs, auto&) -> expected<registred_path_id> {
        const auto id = fs.alloc_registred(name, 0);
        if (is_undefined(id))
            return make_error(modeling_errc::memory_error);

        fs.registred_paths.get(id).path = dir;
        if (not fs.create_directories(id) and
            not is_directory(path(fs.registred_paths.get(id).path.sv())))
            return make_error(modeling_errc::recorded_directory_error);

        return id;
    });
}

expected<dir_path_id> make_dir(modeling&               mod,
                               const registred_path_id reg,
                               const std::string_view  name) noexcept
{
    return mod.write([&](auto& fs, auto&) -> expected<dir_path_id> {
        const auto id = fs.alloc_dir(reg, name);
        if (is_undefined(id))
            return make_error(modeling_errc::memory_error);

        if (not fs.create_directories(id)) {
            auto dir = path(fs.registred_paths.get(reg).path.sv());
            dir /= name;
            if (not is_directory(dir))
                return make_error(modeling_errc::directory_error);
        }

        return id;
    });
}

color component_color(const std::string_view name) noexcept
{
    // FNV-1a: stable across platforms and runs, unlike std::hash.
    u64 hash = 14695981039346656037u;
    for (const auto c : name) {
        hash ^= static_cast<u8>(c);
        hash *= 1099511628211u;
    }

    constexpr float saturation = 0.45f;
    constexpr float value      = 0.9f;

    const auto h = static_cast<float>(hash % 3600u) / 600.f;
    const auto i = static_cast<int>(h);
    const auto f = h - static_cast<float>(i);
    const auto p = value * (1.f - saturation);
    const auto q = value * (1.f - saturation * f);
    const auto t = value * (1.f - saturation * (1.f - f));

    switch (i) {
    case 0:
        return { value, t, p, 1.f };
    case 1:
        return { q, value, p, 1.f };
    case 2:
        return { p, value, t, 1.f };
    case 3:
        return { p, q, value, 1.f };
    case 4:
        return { t, p, value, 1.f };
    default:
        return { value, p, q, 1.f };
    }
}

expected<file_path_id> save_component(modeling&              mod,
                                      const dir_path_id      dir,
                                      const component_id     id,
                                      const std::string_view file) noexcept
{
    return mod.write([&](auto& fs, auto& ids) -> expected<file_path_id> {
        const auto file_id = fs.alloc_file(dir, file,
                                           file_type::component_file);
        if (is_undefined(file_id))
            return make_error(modeling_errc::file_error);

        ids.component_file_paths[id].file = file_id;

        constexpr color white = { 1.f, 1.f, 1.f, 1.f };
        if (ids.component_colors[id] == white)
            ids.component_colors[id] = component_color(
              file.substr(0, file.rfind('.')));

        if (ids.components[id].type == component_type::graph and
            is_undefined(assign_dot_file(fs, ids, id)))
            return make_error(modeling_errc::file_error);

        irt_check(mod.save(ids, fs, id));

        return file_id;
    });
}

status write_file(modeling&                 mod,
                  const file_path_id        id,
                  const std::span<const u8> bytes) noexcept
{
    const auto filename = mod.read(
      [&](const auto& fs, const auto&) { return make_file(fs, id); });

    if (not filename)
        return make_error(modeling_errc::file_error);

    auto f = file::open(*filename, file_mode(file_open_options::write));
    if (not f)
        return f.error();

    const auto written = std::fwrite(bytes.data(), 1, bytes.size(),
                                     f->to_file());
    if (written != bytes.size() or not f->close())
        return make_error(modeling_errc::file_error);

    return success();
}

} // namespace irt
