// Copyright (c) 2020 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/archiver.hpp>
#include <irritator/core.hpp>
#include <irritator/dot-parser.hpp>
#include <irritator/format.hpp>
#include <irritator/helpers.hpp>
#include <irritator/io.hpp>
#include <irritator/modeling-helpers.hpp>
#include <irritator/modeling.hpp>

#include <algorithm>
#include <filesystem>
#include <optional>

#include <cstdint>

namespace irt {

component::component(const component& other) noexcept
  : x{ other.x }
  , y{ other.y }
  , input_connection_pack{ other.input_connection_pack }
  , output_connection_pack{ other.output_connection_pack }
  , name{ other.name }
  , id{ other.id }
  , type{ other.type }
  , file_status{ other.file_status }
  , srcs{ other.srcs }
{}

component::component(component&& other) noexcept
  : x{ std::exchange(other.x, port_type{}) }
  , y{ std::exchange(other.y, port_type{}) }
  , input_connection_pack{ std::exchange(other.input_connection_pack,
                                         vector<connection_pack>{}) }
  , output_connection_pack{ std::exchange(other.output_connection_pack,
                                          vector<connection_pack>{}) }
  , name{ other.name }
  , id{ other.id }
  , type{ other.type }
  , file_status{ other.file_status }
  , srcs{ std::exchange(other.srcs, external_source_definition{}) }
{}

component& component::operator=(const component& other) noexcept
{
    if (this != &other) {
        x                      = other.x;
        y                      = other.y;
        input_connection_pack  = other.input_connection_pack;
        output_connection_pack = other.output_connection_pack;
        name                   = other.name;
        id                     = other.id;
        type                   = other.type;
        file_status            = other.file_status;
        srcs                   = other.srcs;
    }

    return *this;
}

component& component::operator=(component&& other) noexcept
{
    if (this != &other) {
        x                      = std::exchange(other.x, port_type{});
        y                      = std::exchange(other.y, port_type{});
        input_connection_pack  = std::exchange(other.input_connection_pack,
                                               vector<connection_pack>{});
        output_connection_pack = std::exchange(other.output_connection_pack,
                                               vector<connection_pack>{});
        name                   = other.name;
        id                     = other.id;
        type                   = other.type;
        file_status            = other.file_status;
        srcs = std::exchange(other.srcs, external_source_definition{});
    }

    return *this;
}

port_id component::get_x(std::string_view str) const noexcept
{
    const auto& vec_name = x.get<port_str>();
    for (const auto elem : x)
        if (str == vec_name[elem].sv())
            return elem;

    return undefined<port_id>();
}

port_id component::get_y(std::string_view str) const noexcept
{
    const auto& vec_name = y.get<port_str>();
    for (const auto elem : y)
        if (str == vec_name[elem].sv())
            return elem;

    return undefined<port_id>();
}

port_id component::get_or_add_x(std::string_view str) noexcept
{
    auto port_id = get_x(str);

    if (is_undefined(port_id)) {
        if (x.can_alloc(1)) {
            port_id                  = x.alloc_id();
            x.get<port_str>(port_id) = str;
            x.get<position>(port_id).reset();
        }
    }

    return port_id;
}

port_id component::get_or_add_y(std::string_view str) noexcept
{
    auto port_id = get_y(str);

    if (is_undefined(port_id)) {
        if (y.can_alloc(1)) {
            port_id                  = y.alloc_id();
            y.get<port_str>(port_id) = str;
            y.get<position>(port_id).reset();
        }
    }

    return port_id;
}

component_access::component_access(
  const modeling_reserve_definition& res) noexcept
  : ids(res.components.value())
  , components(res.components.value())
  , component_file_paths(res.components.value())
  , component_descriptions(res.components.value())
  , generic_components(res.generic_compos.value())
  , grid_components(res.grid_compos.value())
  , graph_components(res.graph_compos.value())
  , hsm_components(res.hsm_compos.value())
  , hsms(res.hsm_compos.value())
  , graphs(res.graph_compos.value())
{}

static thread_local int modeling_reads = 0;

modeling::reader_guard::reader_guard() noexcept
{
    debug::ensure(modeling_reads == 0);
    ++modeling_reads;
}

modeling::reader_guard::~reader_guard() noexcept { --modeling_reads; }

modeling::modeling(const modeling_reserve_definition& res) noexcept
  : m_files(res.regs.value(), res.dirs.value(), res.files.value())
  , m_ids(res)
{}

static status browse_directory(file_access&          fs,
                               registred_path&       reg_dir,
                               dir_path&             dir,
                               std::filesystem::path path) noexcept
{
    try {
        std::error_code ec;

        auto it = std::filesystem::directory_iterator{ path, ec };
        auto et = std::filesystem::directory_iterator{};

        dir.flags.set(fs_flag::access_error, static_cast<bool>(ec));

        for (; it != et; it = it.increment(ec)) {
            if (not it->is_regular_file())
                continue;

            const auto type = get_extension(it->path().filename().string());
            if (type == file_type::undefined_file)
                continue;

            const auto  u8str = it->path().filename().u8string();
            const auto* cstr  = reinterpret_cast<const char*>(u8str.c_str());
            const file_path_str name(cstr);

            if (is_defined(fs.find_file_in_directory(fs.dir_paths.get_id(dir),
                                                     name.sv(), type)))
                continue;

            if (not(fs.file_paths.can_alloc(1) or fs.file_paths.grow<3, 2>()))
                return make_error(modeling_errc::memory_error);

            if (not(dir.children.can_alloc(1) or dir.children.grow<3, 2>()))
                return make_error(modeling_errc::memory_error);

            auto& file    = fs.file_paths.alloc();
            auto  file_id = fs.file_paths.get_id(file);
            file.path     = name;
            file.parent   = fs.dir_paths.get_id(dir);
            file.type     = type;
            dir.children.emplace_back(file_id);
        }
        return success();
    } catch (...) {
        log(log_level::error, [&](auto& m) noexcept {
            format(m, "modeling: fail to register path {}", reg_dir.path.sv());
        });
    }

    return make_error(modeling_errc::memory_error);
}

static status browse_dirs_registred(file_access&                 fs,
                                    registred_path&              reg_dir,
                                    const std::filesystem::path& path) noexcept
{
    try {
        std::error_code ec;

        if (std::filesystem::is_directory(path, ec)) {
            auto it = std::filesystem::directory_iterator{ path, ec };
            auto et = std::filesystem::directory_iterator{};

            while (it != et) {
                if (it->is_directory() and
                    not it->path().filename().string().starts_with('.')) {
                    const auto  u8str = it->path().filename().u8string();
                    const auto* cstr  = reinterpret_cast<const char*>(
                      u8str.c_str());
                    const directory_path_str name(cstr);
                    const auto reg_id = fs.registred_paths.get_id(reg_dir);

                    auto dir_id = fs.find_directory_in_registry(reg_id,
                                                                name.sv());
                    if (is_undefined(dir_id)) {
                        if (not(reg_dir.children.can_alloc(1) or
                                reg_dir.children.grow<3, 2>()))
                            return make_error(modeling_errc::memory_error);

                        dir_id = fs.alloc_dir(reg_id, name.sv());
                        if (is_undefined(dir_id))
                            return make_error(modeling_errc::memory_error);
                    }

                    auto& dir = fs.dir_paths.get(dir_id);
                    if (auto ret = browse_directory(fs, reg_dir, dir,
                                                    it->path());
                        ret.has_error()) {
                        log(log_level::error, [&](auto& m) noexcept {
                            format(m,
                                   "modeling: too many file in application for "
                                   "registred path {} "
                                   "directory {} (size={}, capacityr={})",
                                   reg_dir.name.sv(), dir.path.sv(),
                                   fs.file_paths.size(),
                                   fs.file_paths.capacity());
                        });
                    }
                }

                it = it.increment(ec);
            }
        }
    } catch (...) {
        log(log_level::error, [&](auto& m) noexcept {
            format(m, "modeling: file system error in paths {}\n",
                   reg_dir.path.sv());
        });
    }

    return success();
}

int file_access::browse_registred(const registred_path_id id) noexcept
{
    const auto old = file_paths.ssize();

    if (auto* r = registred_paths.try_to_get(id)) {
        r->flags.reset(fs_flag::access_error);

        try {
            std::filesystem::path p(r->path.sv());
            std::error_code       ec;

            // Opening the directory also finds a file or a directory without
            // the right to read it.
            const std::filesystem::directory_iterator readable{ p, ec };

            if (not ec) {
                if (browse_dirs_registred(*this, *r, p).has_error())
                    r->flags.set(fs_flag::access_error);
            } else {
                r->flags.set(fs_flag::access_error);

                log(log_level::error, [&](auto& m) noexcept {
                    format(m,
                           "modeling: registred path {} with value `{}' can "
                           "not be read",
                           r->name.sv(), r->path.sv());
                });
            }
        } catch (...) {
            r->flags.set(fs_flag::access_error);

            log(log_level::error, [&](auto& m) noexcept {
                format(m,
                       "modelig: file system error registred patg {} with "
                       "value `{}'\n",
                       r->name.sv(), r->path.sv());
            });
        }
    }

    return file_paths.ssize() - old;
}

int file_access::browse_registreds() noexcept
{
    const auto old = file_paths.ssize();

    const auto to_del = std::ranges::remove_if(
      recorded_paths, [&](const auto id) noexcept -> bool {
          if (registred_paths.try_to_get(id)) {
              (void)browse_registred(id);
              return false;
          }
          return true;
      });

    recorded_paths.erase(to_del.begin(), to_del.end());

    return file_paths.ssize() - old;
}

static auto load_component(const file_access& files,
                           component_access&  ids,
                           const path&        filename,
                           const component_id compo_id,
                           component_id*      waited_for) noexcept -> status
{
    if (not ids.exists(compo_id))
        return make_error(modeling_errc::component_not_found);

    auto& compo = ids.components[compo_id];

    try {
        auto f = file::open(filename, file_mode{ file_open_options::read });

        if (f.has_value()) {
            if (not load_component(files, ids, compo_id, *f, filename.sv(),
                                   waited_for)) {
                return error_code(modeling_errc::component_load_error);
            }

            auto desc_filename = filename;
            desc_filename.replace_extension(file_type::txt_file);

            auto d = file::try_open(desc_filename,
                                    file_mode{ file_open_options::read });

            if (d.has_value()) {
                auto& desc     = ids.component_descriptions[compo_id];
                auto  view     = std::span<char>(desc.data(), desc.capacity());
                auto  fileview = d->read_entire_file(view);
                desc.resize(fileview.size());
            }
        } else {
            compo.file_status = component_file_status::unreadable;
            log(log_level::error, [&](auto& m) noexcept {
                format(m, "modeling: fail to open {}", filename.sv());
            });
            return f.error();
        }
    } catch (const std::bad_alloc& /*e*/) {
        compo.file_status = component_file_status::unreadable;
        return make_error(modeling_errc::memory_error);
    } catch (...) {
        compo.file_status = component_file_status::unreadable;
        return make_error(modeling_errc::memory_error);
    }

    return success();
}

status modeling::fill_components() noexcept
{
    // Short writes: a reader, the GUI first, gets the modeling between two of
    // them and sees the components arrive one by one.
    vector<graph_id> new_graphs;

    if (auto
          ret = write(
            [&](auto& fs, auto& ids) noexcept -> status {
                const auto nb_new = fs.browse_registreds();

                // The files already read by a previous call.
                vector<file_path_id> known(ids.ssize() + ids.graphs.ssize(),
                                           reserve_tag);
                for (const auto id : ids)
                    if (is_defined(ids.component_file_paths[id].file))
                        known.emplace_back(ids.component_file_paths[id].file);
                for (const auto& g : ids.graphs)
                    if (is_defined(g.file))
                        known.emplace_back(g.file);
                std::ranges::sort(known);

                const auto is_new = [&](const auto& f) noexcept {
                    return not std::ranges::binary_search(
                      known, fs.file_paths.get_id(f));
                };

                // A new file may be the missing dependency of a component.
                if (nb_new > 0)
                    for (const auto id : ids)
                        if (ids.components[id].file_status ==
                              component_file_status::unreadable and
                            fs.file_paths.try_to_get(
                              ids.component_file_paths[id].file))
                            ids.components[id]
                              .file_status = component_file_status::pending;

                for (auto& f : fs.file_paths) {
                    if (f.type == file_type::dot_file and is_new(f)) {
                        if (not(ids.graphs.can_alloc(1) or
                                ids.graphs.template grow<3, 2>()))
                            return make_error(modeling_errc::memory_error);

                        auto& g = ids.graphs.alloc();
                        g.file  = fs.file_paths.get_id(f);
                        new_graphs.emplace_back(ids.graphs.get_id(g));
                    }
                }

                for (auto& f : fs.file_paths) {
                    if (f.type == file_type::component_file and is_new(f)) {
                        if (not ids.can_alloc_component(1))
                            return make_error(modeling_errc::memory_error);

                        const auto compo_id = ids.alloc_component();
                        ids.component_file_paths[compo_id].file = fs.file_paths
                                                                    .get_id(f);
                        ids.components[compo_id]
                          .file_status = component_file_status::pending;
                    }
                }

                return success();
            });
        ret.has_error())
        return ret.error();

    fill_graphs(new_graphs);
    fill_pending_components();

    return success();
}

// A graph is parsed under a read, the longest part, then stored by a short
// write.
void modeling::fill_graphs(const std::span<const graph_id> graph_ids) noexcept
{
    for (const auto g_id : graph_ids) {
        auto file_id = undefined<file_path_id>();
        path file_name;

        auto parsed = read(
          [&](const auto& fs,
              const auto& ids) noexcept -> std::optional<expected<graph>> {
              const auto* g = ids.graphs.try_to_get(g_id);
              if (not g)
                  return std::nullopt;

              file_id         = g->file;
              const auto file = fs.get_fs_path(file_id);
              if (not file.has_value())
                  return std::nullopt;

              file_name = *file;
              return parse_dot_file(fs, ids, *file, fs.registry_of(file_id));
          });

        if (not parsed.has_value())
            continue;

        if (parsed->has_value()) {
            write([&](auto&, auto& ids) noexcept {
                if (auto* g = ids.graphs.try_to_get(g_id)) {
                    *g      = std::move(**parsed);
                    g->file = file_id;
                }
            });
        } else {
            log(log_level::warning, [&](auto& m) noexcept {
                format(m, "modeling: fail to read dot graph `{}' ({}:{})",
                       file_name.sv(), ordinal(parsed->error().cat()),
                       parsed->error().value());
            });
        }
    }
}

static void set_wait(vector<std::pair<component_id, component_id>>& waits,
                     const component_id                             id,
                     const component_id waited) noexcept
{
    for (auto& w : waits) {
        if (w.first == id) {
            w.second = waited;
            return;
        }
    }

    waits.emplace_back(id, waited);
}

static component_id waited_by(
  const vector<std::pair<component_id, component_id>>& waits,
  const component_id                                   id) noexcept
{
    for (const auto& w : waits)
        if (w.first == id)
            return w.second;

    return undefined<component_id>();
}

static bool is_waiting_for_itself(
  const vector<std::pair<component_id, component_id>>& waits,
  const component_id                                   id) noexcept
{
    auto cur = waited_by(waits, id);
    for (auto steps = waits.ssize(); steps > 0 and is_defined(cur); --steps) {
        if (cur == id)
            return true;
        cur = waited_by(waits, cur);
    }

    return false;
}

static small_string<254> wait_chain(
  const file_access&                                   fs,
  const component_access&                              ids,
  const vector<std::pair<component_id, component_id>>& waits,
  const component_id                                   id) noexcept
{
    small_string<254> ret;

    for (auto cur = waited_by(waits, id); cur != id;
         cur      = waited_by(waits, cur)) {
        if (not ret.empty())
            ret.append(", ");

        if (const auto* f = fs.file_paths.try_to_get(
              ids.component_file_paths[cur].file))
            ret.append(f->path.sv());
    }

    return ret;
}

// A component is read once all the components it depends on are read: loop
// until a pass reads nothing new. One write by component.
void modeling::fill_pending_components() noexcept
{
    const auto pending_ids = [this]() noexcept {
        return read([](const auto&, const auto& ids) noexcept {
            vector<component_id> ret(ids.ssize(), reserve_tag);
            for (const auto id : ids)
                if (ids.components[id].file_status ==
                    component_file_status::pending)
                    ret.emplace_back(id);
            return ret;
        });
    };

    // The component each pending component waits for: a chain that comes
    // back to its start is a loop of files.
    vector<std::pair<component_id, component_id>> waits;

    for (auto have_read = true; have_read;) {
        have_read = false;

        for (const auto id : pending_ids()) {
            const auto read = write([&](const auto& fs, auto& ids) noexcept {
                if (not ids.exists(id) or ids.components[id].file_status !=
                                            component_file_status::pending)
                    return false;

                const auto f = make_file(fs, ids.component_file_paths[id]);
                if (not f.has_value()) {
                    ids.components[id]
                      .file_status = component_file_status::unreadable;
                    return false;
                }

                auto waited = undefined<component_id>();
                if (load_component(fs, ids, *f, id, &waited).has_value())
                    return true;

                if (is_defined(waited))
                    set_wait(waits, id, waited);

                return false;
            });

            if (read)
                have_read = true;
        }
    }

    write([&](const auto& fs, auto& ids) noexcept {
        for (const auto id : ids) {
            auto& compo = ids.components[id];
            if (compo.file_status != component_file_status::pending)
                continue;

            compo.file_status = component_file_status::unreadable;

            const auto f = make_file(fs, ids.component_file_paths[id]);
            if (is_waiting_for_itself(waits, id)) {
                const auto chain = wait_chain(fs, ids, waits, id);
                log(log_level::error, [&](auto& m) noexcept {
                    if (chain.empty())
                        format(m, "modeling: {} contains itself",
                               f.has_value() ? f->sv() : compo.name.sv());
                    else
                        format(m, "modeling: {} contains itself, through {}",
                               f.has_value() ? f->sv() : compo.name.sv(),
                               chain.sv());
                });
            } else {
                log(log_level::error, [&](auto& m) noexcept {
                    format(m, "modeling: {} depends on an unreadable component",
                           f.has_value() ? f->sv() : compo.name.sv());
                });
            }
        }

        // A dot file names its nodes' components without waiting for them:
        // its loops are only seen once every component is read. They are all
        // found before any is cleared, which would hide the others.
        vector<component_id> in_loop;
        for (const auto id : ids) {
            if (not is_loaded(ids.components[id].file_status))
                continue;

            if (const auto child = ids.find_recursive_child(id);
                is_defined(child)) {
                in_loop.emplace_back(id);
                log(log_level::error, [&](auto& m) noexcept {
                    if (child == id)
                        format(m, "modeling: {} contains itself",
                               ids.components[id].name.sv());
                    else
                        format(m, "modeling: {} contains itself, through {}",
                               ids.components[id].name.sv(),
                               ids.components[child].name.sv());
                });
            }
        }

        for (const auto id : in_loop) {
            ids.clear(id);
            ids.components[id].file_status = component_file_status::unreadable;
        }
    });
}

auto file_access::find_file_in_directory(const dir_path_id      id,
                                         const std::string_view filename,
                                         const file_type type) const noexcept
  -> file_path_id
{
    if (const auto* dir = dir_paths.try_to_get(id))
        for (const auto f_id : dir->children)
            if (const auto* file = file_paths.try_to_get(f_id))
                if (filename == file->path.sv() and
                    (type == file->type or type == file_type::undefined_file))
                    return f_id;

    return undefined<file_path_id>();
}

auto file_access::find_file(const std::string_view  reg,
                            const std::string_view  dir,
                            const std::string_view  file,
                            const registred_path_id from) const noexcept
  -> file_path_id
{
    const auto find_in = [&](const registred_path_id r_id) noexcept {
        return find_file_in_directory(find_directory_in_registry(r_id, dir),
                                      file);
    };

    // A named registry without the file falls back to the other registries:
    // the directory may have moved to another registry.
    const auto named = find_registred_path_by_name(reg);
    if (is_defined(named)) {
        if (const auto id = find_in(named); is_defined(id))
            return id;

        log(log_level::warning, [&](auto& m) noexcept {
            format(m,
                   "modeling: {}/{} is not in the registry {}, searched in "
                   "the others",
                   dir, file, reg);
        });
    }

    if (from != named)
        if (const auto id = find_in(from); is_defined(id))
            return id;

    for (const auto r_id : recorded_paths)
        if (r_id != from and r_id != named)
            if (const auto id = find_in(r_id); is_defined(id))
                return id;

    return undefined<file_path_id>();
}

auto file_access::registry_of(const file_path_id id) const noexcept
  -> registred_path_id
{
    if (const auto* f = file_paths.try_to_get(id))
        if (const auto* d = dir_paths.try_to_get(f->parent))
            if (registred_paths.try_to_get(d->parent))
                return d->parent;

    return undefined<registred_path_id>();
}

auto file_access::find_directory(std::string_view name) const noexcept
  -> dir_path_id
{
    for (const auto r_id : recorded_paths)
        if (const auto* reg = registred_paths.try_to_get(r_id))
            for (const auto d_id : reg->children)
                if (const auto* dir = dir_paths.try_to_get(d_id))
                    if (dir->path.sv() == name)
                        return d_id;

    return undefined<dir_path_id>();
}

auto file_access::find_registred_path_by_name(
  const std::string_view name) const noexcept -> registred_path_id
{
    for (const auto r_id : recorded_paths)
        if (const auto* reg = registred_paths.try_to_get(r_id))
            if (reg->name.sv() == name)
                return r_id;

    return undefined<registred_path_id>();
}

auto file_access::find_directory_in_registry(
  const registred_path_id id,
  std::string_view        name) const noexcept -> dir_path_id
{
    if (const auto* reg = registred_paths.try_to_get(id))
        for (const auto d_id : reg->children)
            if (const auto* dir = dir_paths.try_to_get(d_id))
                if (dir->path.sv() == name)
                    return d_id;

    return undefined<dir_path_id>();
}

file_path_id file_access::alloc_file(const dir_path_id      id,
                                     const std::string_view name,
                                     const file_type        type) noexcept
{
    if (auto* d = dir_paths.try_to_get(id)) {
        if (file_paths.can_alloc(1) or file_paths.grow<3, 2>()) {
            auto& file  = file_paths.alloc();
            auto  fid   = file_paths.get_id(file);
            file.path   = name;
            file.parent = id;
            file.type   = type;
            d->children.push_back(fid);
            return fid;
        }
    }

    return undefined<file_path_id>();
}

dir_path_id file_access::alloc_dir(const registred_path_id id,
                                   const std::string_view  path) noexcept
{
    if (auto* r = registred_paths.try_to_get(id)) {
        if (dir_paths.can_alloc(1) or dir_paths.grow<3, 2>()) {
            auto& dir    = dir_paths.alloc();
            auto  dir_id = dir_paths.get_id(dir);
            dir.path     = path;
            dir.parent   = id;
            r->children.push_back(dir_id);
            return dir_id;
        }
    }

    return undefined<dir_path_id>();
}

registred_path_id file_access::alloc_registred(const std::string_view name,
                                               const int priority) noexcept
{
    if (registred_paths.can_alloc(1) or registred_paths.grow<3, 2>()) {
        auto& reg    = registred_paths.alloc();
        auto  reg_id = registred_paths.get_id(reg);

        reg.name     = name;
        reg.priority = static_cast<i8>(
          std::clamp<int>(priority, INT8_MIN, INT8_MAX));
        recorded_paths.emplace_back(reg_id);

        auto to_erase = std::ranges::remove_if(
          recorded_paths, [&](const auto id) {
              const auto* r = registred_paths.try_to_get(id);
              return r == nullptr;
          });

        if (to_erase.begin() != to_erase.end())
            recorded_paths.erase(to_erase.begin(), to_erase.end());

        // Stable: the paths of the same priority keep the order of their
        // registration.
        std::ranges::stable_sort(
          recorded_paths, [&](const auto a, const auto b) {
              const auto* ra = registred_paths.try_to_get(a);
              const auto* rb = registred_paths.try_to_get(b);
              if (ra and rb)
                  return ra->priority > rb->priority;
              return false;
          });

        return reg_id;
    }

    return undefined<registred_path_id>();
}

bool file_access::create_directories(const registred_path_id id) const noexcept
{
    if (auto* reg = registred_paths.try_to_get(id)) {
        try {
            std::error_code       ec;
            std::filesystem::path p{ reg->path.sv() };
            if (std::filesystem::exists(p, ec))
                return false;

            return std::filesystem::create_directories(p, ec);
        } catch (...) {
        }
    }

    return false;
}

bool file_access::create_directories(const dir_path_id id) const noexcept
{
    if (const auto* d = dir_paths.try_to_get(id)) {
        if (const auto* r = registred_paths.try_to_get(d->parent)) {
            try {
                std::error_code       ec;
                std::filesystem::path p{ r->path.sv() };
                p /= d->path.sv();
                if (std::filesystem::exists(p, ec))
                    return false;

                return std::filesystem::create_directories(p, ec);
            } catch (...) {
            }
        }
    }

    return false;
}

void file_access::remove_directory(const dir_path_id id) noexcept
{
    if (auto* d = dir_paths.try_to_get(id)) {
        debug::ensure(not d->path.empty());
        if (d->path.empty())
            return;

        for (const auto f_id : d->children)
            file_paths.free(f_id);

        if (const auto* r = registred_paths.try_to_get(d->parent)) {
            try {
                std::filesystem::path p(r->path.sv());
                p /= d->path.sv();

                std::error_code ec;
                if (std::filesystem::exists(p, ec))
                    std::filesystem::remove_all(p, ec);
            } catch (...) {
            }
        }

        dir_paths.free(id);
    }
}

static bool remove_from_disk(const path& file) noexcept
{
    std::error_code ec;
    std::filesystem::remove(file.to_std_path(), ec);

    if (ec)
        log(log_level::error, [&](auto& m) noexcept {
            format(m, "modeling: fail to remove {} ({})", file.sv(),
                   ec.message());
        });

    return not ec;
}

bool file_access::remove_file(const file_path_id id) noexcept
{
    const auto* f = file_paths.try_to_get(id);
    if (not f)
        return false;

    auto* d = dir_paths.try_to_get(f->parent);
    if (not d)
        return false;

    const auto* r = registred_paths.try_to_get(d->parent);
    if (not r)
        return false;

    debug::ensure(not f->path.empty());
    debug::ensure(not d->path.empty());
    debug::ensure(not r->path.empty());

    // An empty part would make the path relative to the current directory and
    // remove another file.
    if (f->path.empty() or d->path.empty() or r->path.empty())
        return false;

    const auto file = make_file(*r, *d, *f);
    if (not file.has_value() or not remove_from_disk(*file))
        return false;

    const auto to_del = std::ranges::remove(d->children, id);
    if (to_del.begin() != to_del.end())
        d->children.erase(to_del.begin(), to_del.end());

    file_paths.free(id);
    return true;
}

bool file_access::remove_component_files(const file_path_id id) noexcept
{
    const auto* f = file_paths.try_to_get(id);
    if (not f or f->type != file_type::component_file)
        return false;

    path name(f->path.sv());
    name.replace_extension(file_type::txt_file);

    const auto desc_id = find_file_in_directory(f->parent, name.sv(),
                                                file_type::txt_file);
    auto       desc    = make_file(*this, id);

    if (not remove_file(id))
        return false;

    // A description saved since the last reading of the directories has no
    // identifier.
    if (is_defined(desc_id)) {
        (void)remove_file(desc_id);
    } else if (desc.has_value()) {
        desc->replace_extension(file_type::txt_file);
        (void)remove_from_disk(*desc);
    }

    return true;
}

expected<path> file_access::get_fs_path(const file_path_id id) const noexcept
{
    try {
        if (auto* file = file_paths.try_to_get(id)) {
            if (auto* dir = dir_paths.try_to_get(file->parent)) {
                if (auto* reg = registred_paths.try_to_get(dir->parent)) {
                    path p{ reg->path.sv() };
                    p /= dir->path.sv();
                    p /= file->path.sv();
                    return p;
                }
                return make_error(modeling_errc::recorded_directory_error);
            }
            return make_error(modeling_errc::directory_error);
        }
        return make_error(modeling_errc::file_error);
    } catch (...) {
        return make_error(modeling_errc::file_error);
    }
}

struct full_file_definition {
    registred_path_id reg_id;
    dir_path_id       dir_id;
    file_path_id      file_id;
};

file_access::full_file_access_result file_access::get_full_access(
  const file_path_id id) const noexcept
{
    if (const auto* f = file_paths.try_to_get(id))
        if (const auto* d = dir_paths.try_to_get(f->parent))
            if (const auto* r = registred_paths.try_to_get(d->parent))
                return full_file_access_result{
                    .reg_id  = registred_paths.get_id(*r),
                    .dir_id  = dir_paths.get_id(*d),
                    .file_id = file_paths.get_id(*f)
                };

    return full_file_access_result{};
}

expected<component_id> component_access::copy(
  const component_id src_id) noexcept
{
    if (not ids.exists(src_id))
        return make_error(modeling_errc::component_not_found);

    if (not can_alloc_component(1))
        return make_error(modeling_errc::component_container_full);

    const auto& src    = components[src_id];
    auto        dst_id = undefined<component_id>();

    switch (src.type) {
    case component_type::none:
        if (not can_alloc_component(1))
            return make_error(modeling_errc::component_container_full);

        dst_id = alloc_component();
        break;

    case component_type::generic: {
        if (not can_alloc_generic_component(1))
            return make_error(modeling_errc::component_container_full);

        dst_id           = alloc_generic_component();
        auto  sub_dst_id = components[dst_id].id.generic_id;
        auto& sub_dst    = generic_components.get(sub_dst_id);

        sub_dst = generic_components.get(components[src_id].id.generic_id);
    } break;

    case component_type::grid: {
        if (not can_alloc_grid_component(1))
            return make_error(modeling_errc::component_container_full);

        dst_id           = alloc_grid_component();
        auto  sub_dst_id = components[dst_id].id.grid_id;
        auto& sub_dst    = grid_components.get(sub_dst_id);

        sub_dst = grid_components.get(components[src_id].id.grid_id);
    } break;

    case component_type::graph: {
        if (not can_alloc_graph_component(1))
            return make_error(modeling_errc::component_container_full);

        dst_id           = alloc_graph_component();
        auto  sub_dst_id = components[dst_id].id.graph_id;
        auto& sub_dst    = graph_components.get(sub_dst_id);
        const auto& src = graph_components.get(components[src_id].id.graph_id);
        const auto  own = sub_dst.g_id;

        sub_dst = src;

        // The copy shares the graph of a dot file, it copies a graph without
        // file: the editor would change the graph of both components.
        auto* src_graph = graph_of(src);
        auto* own_graph = graphs.try_to_get(own);
        if (src_graph and own_graph and is_undefined(src_graph->file)) {
            *own_graph   = *src_graph;
            sub_dst.g_id = own;
        } else if (own_graph) {
            graphs.free(own);
        }
    } break;

    case component_type::hsm: {
        if (not can_alloc_hsm_component(1))
            return make_error(modeling_errc::component_container_full);

        dst_id           = alloc_hsm_component();
        auto  sub_dst_id = components[dst_id].id.hsm_id;
        auto& sub_dst    = hsm_components.get(sub_dst_id);

        sub_dst = hsm_components.get(components[src_id].id.hsm_id);
    } break;

    case component_type::simulation: {
        if (not can_alloc_sim_component(1))
            return make_error(modeling_errc::component_container_full);

        dst_id           = alloc_sim_component();
        auto  sub_dst_id = components[dst_id].id.sim_id;
        auto& sub_dst    = sim_components.get(sub_dst_id);

        sub_dst = sim_components.get(components[src_id].id.sim_id);
    } break;
    }

    // The ports keep their identifiers: the connections of the copy use them.
    auto&      dst         = components[dst_id];
    const auto type_dst_id = dst.id;

    dst             = src;
    dst.id          = type_dst_id;
    dst.file_status = component_file_status::modified;

    component_colors[dst_id]       = component_colors[src_id];
    component_descriptions[dst_id] = component_descriptions[src_id];

    return dst_id;
}

bool component_access::can_alloc_component(int count) noexcept
{
    return (ids.can_alloc(count) or ids.grow<3, 2>()) and
           components.resize(ids.capacity()) and
           component_colors.resize(ids.capacity()) and
           component_file_paths.resize(ids.capacity()) and
           component_descriptions.resize(ids.capacity());
}

bool component_access::can_alloc_grid_component(int count) noexcept
{
    return can_alloc_component(count) and
           (grid_components.can_alloc(count) or grid_components.grow<3, 2>());
}

bool component_access::can_alloc_graph_component(int count) noexcept
{
    return can_alloc_component(count) and
           (graph_components.can_alloc(count) or
            graph_components.grow<3, 2>()) and
           (graphs.can_alloc(count) or graphs.grow<3, 2>());
}

bool component_access::can_alloc_generic_component(int count) noexcept
{
    return can_alloc_component(count) and
           (generic_components.can_alloc(count) or
            generic_components.grow<3, 2>());
}

bool component_access::can_alloc_hsm_component(int count) noexcept
{
    return can_alloc_component(count) and
           (hsm_components.can_alloc(count) or hsm_components.grow<3, 2>());
}

bool component_access::can_alloc_sim_component(int count) noexcept
{
    return can_alloc_component(count) and
           (sim_components.can_alloc(count) or sim_components.grow<3, 2>());
}

component_id component_access::alloc_component() noexcept
{
    if (not can_alloc_component(1))
        return undefined<component_id>();

    auto new_compo_id                    = ids.alloc();
    component_colors[new_compo_id]       = { 1.f, 1.f, 1.f, 1.f };
    component_file_paths[new_compo_id]   = {};
    component_descriptions[new_compo_id] = {};

    auto& new_compo = components[new_compo_id];
    format(new_compo.name, "component-{}", get_index(new_compo_id));
    new_compo.type  = component_type::none;
    new_compo.file_status = component_file_status::modified;
    new_compo.x.clear();
    new_compo.y.clear();

    return new_compo_id;
}

component_id component_access::alloc_grid_component() noexcept
{
    if (not can_alloc_grid_component(1))
        return undefined<component_id>();

    const auto new_compo_id = alloc_component();
    auto&      new_compo    = components[new_compo_id];
    format(new_compo.name, "grid {}", get_index(new_compo_id));
    new_compo.type = component_type::grid;

    auto& grid = grid_components.alloc();
    grid.resize(4, 4, undefined<component_id>());
    new_compo.id.grid_id = grid_components.get_id(grid);

    return new_compo_id;
}

component_id component_access::alloc_generic_component() noexcept
{
    if (not can_alloc_generic_component(1))
        return undefined<component_id>();

    const auto new_compo_id = alloc_component();
    auto&      new_compo    = components[new_compo_id];
    format(new_compo.name, "simple {}", get_index(new_compo_id));
    new_compo.type = component_type::generic;

    auto& new_s_compo       = generic_components.alloc();
    new_compo.id.generic_id = generic_components.get_id(new_s_compo);

    return new_compo_id;
}

component_id component_access::alloc_graph_component() noexcept
{
    if (not can_alloc_graph_component(1))
        return undefined<component_id>();

    const auto new_compo_id = alloc_component();
    auto&      new_compo    = components[new_compo_id];
    format(new_compo.name, "graph {}", get_index(new_compo_id));
    new_compo.type = component_type::graph;

    auto& graph           = graph_components.alloc();
    new_compo.id.graph_id = graph_components.get_id(graph);
    graph.g_id            = graphs.get_id(graphs.alloc());

    return new_compo_id;
}

graph* component_access::graph_of(const graph_component& g) noexcept
{
    return graphs.try_to_get(g.g_id);
}

const graph* component_access::graph_of(const graph_component& g) const noexcept
{
    return graphs.try_to_get(g.g_id);
}

graph* component_access::find_graph(const file_path_id file) noexcept
{
    if (is_undefined(file))
        return nullptr;

    for (auto& g : graphs)
        if (g.file == file)
            return &g;

    return nullptr;
}

component_id component_access::alloc_hsm_component() noexcept
{
    if (not can_alloc_hsm_component(1))
        return undefined<component_id>();

    const auto new_compo_id = alloc_component();
    auto&      new_compo    = components[new_compo_id];
    format(new_compo.name, "hsm {}", get_index(new_compo_id));
    new_compo.type = component_type::hsm;

    auto& h             = hsm_components.alloc();
    new_compo.id.hsm_id = hsm_components.get_id(h);
    h.clear();
    h.machine.states[0].super_id = hierarchical_state_machine::invalid_state_id;
    h.machine.top_state          = 0;

    return new_compo_id;
}

component_id component_access::alloc_sim_component() noexcept
{
    if (not can_alloc_sim_component(1))
        return undefined<component_id>();

    const auto new_compo_id = alloc_component();
    auto&      new_compo    = components[new_compo_id];
    format(new_compo.name, "sim {}", get_index(new_compo_id));
    new_compo.type = component_type::simulation;

    auto& h             = sim_components.alloc();
    new_compo.id.sim_id = sim_components.get_id(h);

    return new_compo_id;
}

static bool can_add_component(const component_access& ids,
                              const component_id      c,
                              vector<component_id>&   out,
                              component_id            search) noexcept
{
    if (c == search)
        return false;

    if (ids.exists(c))
        out.emplace_back(c);

    return true;
}

static bool can_add_component(const component_access& ids,
                              const component&        compo,
                              vector<component_id>&   out,
                              component_id            search) noexcept
{
    switch (compo.type) {
    case component_type::grid: {
        auto id = compo.id.grid_id;
        if (auto* g = ids.grid_components.try_to_get(id); g) {
            for (const auto& use : g->uses())
                if (not can_add_component(ids, use.id, out, search))
                    return false;
        }
    } break;

    case component_type::graph: {
        auto id = compo.id.graph_id;
        if (auto* gc = ids.graph_components.try_to_get(id); gc) {
            if (const auto* g = ids.graph_of(*gc)) {
                for (const auto& use : g->component_uses)
                    if (not can_add_component(ids, use.id, out, search))
                        return false;
            }
        }
    } break;

    case component_type::generic: {
        auto id = compo.id.generic_id;
        if (auto* s = ids.generic_components.try_to_get(id); s) {
            for (const auto& ch : s->children)
                if (ch.type == child_type::component)
                    if (not can_add_component(ids, ch.id.compo_id, out, search))
                        return false;
        }
        break;
    }

    default:
        break;
    }

    return true;
}

component_id component_access::find_recursive_child(
  const component_id id) const noexcept
{
    if (not exists(id))
        return undefined<component_id>();

    const auto contains_parent = [&](const component_id child) noexcept {
        return exists(child) and not can_add(id, child);
    };

    const auto& c = components[id];
    switch (c.type) {
    case component_type::generic:
        if (const auto* g = generic_components.try_to_get(c.id.generic_id))
            for (const auto& ch : g->children)
                if (ch.type == child_type::component and
                    contains_parent(ch.id.compo_id))
                    return ch.id.compo_id;
        break;

    case component_type::grid:
        if (const auto* g = grid_components.try_to_get(c.id.grid_id))
            for (const auto& use : g->uses())
                if (contains_parent(use.id))
                    return use.id;
        break;

    case component_type::graph:
        if (const auto* gc = graph_components.try_to_get(c.id.graph_id))
            if (const auto* g = graph_of(*gc))
                for (const auto& use : g->component_uses)
                    if (contains_parent(use.id))
                        return use.id;
        break;

    default:
        break;
    }

    return undefined<component_id>();
}

static bool is_used_by(const component_access& ids,
                       const component&        user,
                       const component_id      id) noexcept
{
    const auto is_id = [id](const auto& use) noexcept { return use.id == id; };

    switch (user.type) {
    case component_type::generic: {
        const auto* g = ids.generic_components.try_to_get(user.id.generic_id);
        if (not g)
            return false;

        for (const auto& ch : g->children) {
            if (ch.type == child_type::component) {
                if (ch.id.compo_id == id)
                    return true;
                continue;
            }

            const auto& p = g->children_parameters[g->children.get_id(ch)];
            if (ch.id.mdl_type == dynamics_type::hsm_wrapper and
                p.integers[hsm_wrapper_tag::id] == ordinal(id))
                return true;

            if (ch.id.mdl_type == dynamics_type::simulation_wrapper and
                p.integers[simulation_wrapper_tag::id] == ordinal(id))
                return true;
        }
        return false;
    }

    case component_type::grid: {
        const auto* g = ids.grid_components.try_to_get(user.id.grid_id);
        return g and std::ranges::any_of(g->uses(), is_id);
    }

    case component_type::graph: {
        const auto* gc = ids.graph_components.try_to_get(user.id.graph_id);
        const auto* g  = gc ? ids.graph_of(*gc) : nullptr;
        return g and std::ranges::any_of(g->component_uses, is_id);
    }

    case component_type::simulation: {
        const auto* sim = ids.sim_components.try_to_get(user.id.sim_id);
        return sim and std::ranges::any_of(sim->pj.tree_nodes, is_id);
    }

    case component_type::none:
    case component_type::hsm:
        break;
    }

    return false;
}

component_id component_access::find_user(const component_id id) const noexcept
{
    if (exists(id))
        for (const auto user : ids)
            if (user != id and is_used_by(*this, components[user], id))
                return user;

    return undefined<component_id>();
}

static bool is_file_used_by(const component_access& ids,
                            const component&        user,
                            const file_path_id      id) noexcept
{
    const auto& sources = user.srcs.data;

    for (const auto src_id : sources) {
        const auto&
          src = sources.get<external_source_definition::source_element>(src_id);

        if ((src.type == source_type::binary_file and src.bin.file == id) or
            (src.type == source_type::text_file and src.txt.file == id))
            return true;
    }

    if (user.type == component_type::graph) {
        const auto* gc = ids.graph_components.try_to_get(user.id.graph_id);
        const auto* g  = gc ? ids.graph_of(*gc) : nullptr;
        return g and g->file == id;
    }

    if (user.type == component_type::simulation) {
        const auto* sim = ids.sim_components.try_to_get(user.id.sim_id);
        return sim and sim->file_id == id;
    }

    return false;
}

component_id component_access::find_file_user(
  const file_path_id id) const noexcept
{
    if (is_defined(id))
        for (const auto user : ids)
            if (is_file_used_by(*this, components[user], id))
                return user;

    return undefined<component_id>();
}

bool component_access::can_add(const component_id parent_id,
                               const component_id other_id) const noexcept
{
    vector<component_id> stack;

    if (parent_id == other_id)
        return false;

    if (not can_add_component(*this, other_id, stack, parent_id))
        return false;

    while (!stack.empty()) {
        auto id = stack.back();
        stack.pop_back();

        if (exists(id)) {
            if (not can_add_component(*this, components[id], stack, parent_id))
                return false;
        }
    }

    return true;
}

void component_access::clear(const component_id compo_id) noexcept
{
    if (not ids.exists(compo_id))
        return;

    auto& compo = components[compo_id];

    switch (compo.type) {
    case component_type::none:
        break;

    case component_type::generic:
        generic_components.free(compo.id.generic_id);
        break;

    case component_type::grid:
        grid_components.free(compo.id.grid_id);
        break;

    case component_type::graph:
        if (auto* gc = graph_components.try_to_get(compo.id.graph_id)) {
            // The graph of a dot file stays in the cache of the dot files.
            if (const auto* g = graph_of(*gc); g and is_undefined(g->file))
                graphs.free(gc->g_id);
            graph_components.free(compo.id.graph_id);
        }
        break;

    case component_type::hsm:
        hsm_components.free(compo.id.hsm_id);
        break;

    case component_type::simulation:
        sim_components.free(compo.id.sim_id);
        break;
    }

    compo.type  = component_type::none;
    compo.file_status = component_file_status::modified;
}

void component_access::free(const component_id compo_id) noexcept
{
    if (not ids.exists(compo_id))
        return;

    clear(compo_id);
    ids.free(compo_id);
}

status modeling::save(const component_access& ids,
                      const file_access&      fs,
                      const component_id      id) noexcept
{
    if (not ids.exists(id))
        return make_error(modeling_errc::component_not_found);

    const auto filenames = make_component_files(fs, ids, id);

    if (not filenames.has_value())
        return make_error(modeling_errc::file_error);

    auto cfile = file::open(filenames->component,
                            file_mode{ file_open_options::write });
    if (cfile.has_error()) [[unlikely]]
        return cfile.error();

    if (auto ret = save_component(fs, ids, id, *cfile); ret.has_error())
        return ret.error();

    auto dfile = file::open(filenames->description,
                            file_mode{ file_open_options::write });

    if (dfile.has_value()) [[likely]] {
        const auto& str = ids.component_descriptions[id];
        if (not str.empty()) {
            std::fwrite(str.data(), 1, str.size(), dfile->to_file());
        }
    }

    return success();
}

} // namespace irt
