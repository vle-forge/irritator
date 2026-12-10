// Copyright (c) 2020-2021 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/core.hpp>
#include <irritator/error.hpp>
#include <irritator/ext.hpp>
#include <irritator/format.hpp>
#include <irritator/random.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <random>
#include <utility>

namespace irt {

external_source_definition::constant_source&
external_source_definition::alloc_constant_source(
  std::string_view name) noexcept
{
    debug::ensure(data.can_alloc(1));

    const auto id = data.alloc_id();
    data.get<external_source_definition::source_element>(id)
      .type                = source_type::constant;
    data.get<name_str>(id) = name;
    data.get<external_source_definition::source_element>(id)
      .cst = constant_source{};

    return data.get<external_source_definition::source_element>(id).cst;
}

external_source_definition::binary_source&
external_source_definition::alloc_binary_source(std::string_view name) noexcept
{
    debug::ensure(data.can_alloc(1));

    const auto id = data.alloc_id();
    data.get<external_source_definition::source_element>(id)
      .type                = source_type::binary_file;
    data.get<name_str>(id) = name;
    data.get<external_source_definition::source_element>(id)
      .bin = binary_source{};

    return data.get<external_source_definition::source_element>(id).bin;
}

external_source_definition::text_source&
external_source_definition::alloc_text_source(std::string_view name) noexcept
{
    debug::ensure(data.can_alloc(1));

    const auto id = data.alloc_id();
    data.get<external_source_definition::source_element>(id)
      .type                = source_type::text_file;
    data.get<name_str>(id) = name;
    data.get<external_source_definition::source_element>(id)
      .txt = text_source{};

    return data.get<external_source_definition::source_element>(id).txt;
}

external_source_definition::random_source&
external_source_definition::alloc_random_source(std::string_view name) noexcept
{
    debug::ensure(data.can_alloc(1));

    const auto id = data.alloc_id();
    data.get<external_source_definition::source_element>(id)
      .type                = source_type::random;
    data.get<name_str>(id) = name;
    data.get<external_source_definition::source_element>(id)
      .rnd = random_source{};

    return data.get<external_source_definition::source_element>(id).rnd;
}

constant_source::constant_source(const constant_source& other) noexcept
  : name(other.name)
  , length(other.length)
{
    std::copy_n(std::data(other.buffer), std::size(other.buffer),
                std::data(buffer));
}

constant_source::constant_source(std::span<const real> src) noexcept
{
    const auto len = std::min(src.size(),
                              static_cast<size_t>(external_source_chunk_size));

    std::copy_n(src.data(), len, std::data(buffer));
    length = static_cast<u32>(len);
}

constant_source& constant_source::operator=(
  const constant_source& other) noexcept
{
    if (this != &other) {
        name   = other.name;
        buffer = other.buffer;
        length = other.length;
    }

    return *this;
}

status constant_source::init() noexcept { return success(); }

status constant_source::init(source& src, source_data&) noexcept
{
    if (length == 0u or length > buffer.size())
        return make_error(simulation_errc::external_source_constant_size_error);

    src.buffer = std::span(buffer.data(), length);
    src.index  = 0;

    return success();
}

status constant_source::update(source& src, source_data&) noexcept
{
    src.index = 0;

    return success();
}

status constant_source::restore(source& /*src*/, source_data&) noexcept
{
    return success();
}

status constant_source::finalize(source& src, source_data&) noexcept
{
    src.clear();

    return success();
}

binary_file_source::binary_file_source(const path& p) noexcept
  : file_path(p)
{}

binary_file_source::binary_file_source(const binary_file_source& other) noexcept
  : name(other.name)
  , buffers(other.buffers)
  , offsets(other.offsets)
  , max_clients(other.max_clients)
  , max_reals(other.max_reals)
  , bytes(other.bytes)
  , file_path(other.file_path)
  , next_client(other.next_client)
  , next_offset(other.next_offset)
{}

binary_file_source& binary_file_source::operator=(
  const binary_file_source& other) noexcept
{
    if (this != &other) {
        binary_file_source tmp{ other };
        swap(tmp);
    }

    return *this;
}

void binary_file_source::swap(binary_file_source& other) noexcept
{
    std::swap(name, other.name);
    std::swap(buffers, other.buffers);
    std::swap(offsets, other.offsets);
    std::swap(max_clients, other.max_clients);
    std::swap(max_reals, other.max_reals);
    std::swap(bytes, other.bytes);
    std::swap(file_path, other.file_path);
    std::swap(next_client, other.next_client);
    std::swap(next_offset, other.next_offset);
}

status binary_file_source::init() noexcept
{
    next_client = 0;
    next_offset = 0;

    if (ifs.is_open())
        ifs.close();

    try {
        std::error_code ec;

        const auto std_path = file_path.to_std_path();

        const auto size = std::filesystem::file_size(std_path, ec);
        if (ec)
            return make_error(
              simulation_errc::external_source_binary_file_access_error);

        bytes = file_path.has_extension() == file_type::binary_file;

        const auto number = static_cast<u64>(bytes ? size
                                                   : size / sizeof(double));
        const auto chunks = bytes ? (number + external_source_chunk_size - 1) /
                                      external_source_chunk_size
                                  : number / external_source_chunk_size;

        // A client reads at least one complete chunk.
        if (chunks == 0u)
            return make_error(
              simulation_errc::external_source_binary_file_size_error);

        if (max_clients == 0u)
            max_clients = static_cast<u32>(std::min<u64>(
              chunks, static_cast<u64>(default_max_client_number)));

        if (chunks < max_clients)
            return make_error(
              simulation_errc::external_source_binary_file_size_error);

        max_reals = number;
        ifs.open(std_path, std::ios::in | std::ios::binary);
    } catch (const std::exception& /*e*/) {
        return make_error(
          simulation_errc::external_source_binary_file_access_error);
    }

    if (not ifs)
        return make_error(
          simulation_errc::external_source_binary_file_access_error);

    buffers.resize(static_cast<int>(max_clients));
    offsets.resize(static_cast<int>(max_clients));

    return success();
}

bool binary_file_source::seekg(const long to_seek) noexcept
{
    ifs.clear(); // a previous read can reach the end of file.
    return ifs.seekg(to_seek).good();
}

bool binary_file_source::read(source& src, const int length) noexcept
{
    if (bytes) {
        std::array<u8, external_source_chunk_size> raw;
        if (not ifs.read(reinterpret_cast<char*>(raw.data()), length).good())
            return false;

        std::copy_n(raw.data(), length, src.buffer.data());
        return true;
    }

    return ifs
      .read(reinterpret_cast<char*>(src.buffer.data()),
            static_cast<std::streamsize>(length) *
              static_cast<std::streamsize>(sizeof(double)))
      .good();
}

int binary_file_source::tellg() noexcept
{
    return static_cast<int>(ifs.tellg());
}

/// A chunk starts at the position @c pos (in real) of the file: a file of
/// reals only holds complete chunks.
static bool binary_file_source_has_chunk(const binary_file_source& ext,
                                         const u64                 pos) noexcept
{
    return ext.bytes ? pos < ext.max_reals
                     : pos + external_source_chunk_size <= ext.max_reals;
}

/// The buffer of the chunk of the client at the position @c pos: the last
/// chunk of a file of bytes is shorter.
static std::span<double> binary_file_source_chunk(binary_file_source& ext,
                                                  const u64           client,
                                                  const u64 pos) noexcept
{
    const auto length = std::min<u64>(external_source_chunk_size,
                                      ext.max_reals - pos);

    return std::span(ext.buffers[static_cast<int>(client)])
      .first(static_cast<std::size_t>(length));
}

/// Reads the chunk at the position @c data.chunk_id[1] (in real) into the
/// buffer of the client @c data.chunk_id[0].
static status binary_file_source_fill_buffer(binary_file_source& ext,
                                             source&             src,
                                             source_data&        data) noexcept
{
    const auto client = data.chunk_id[0];
    const auto pos    = data.chunk_id[1];

    if (client >= ext.max_clients or not binary_file_source_has_chunk(ext, pos))
        return make_error(
          simulation_errc::external_source_binary_file_eof_error);

    src.buffer = binary_file_source_chunk(ext, client, pos);

    const auto offset = pos * (ext.bytes ? 1u : sizeof(double));
    if (not is_numeric_castable<long>(offset) or
        not ext.seekg(static_cast<long>(offset)))
        return make_error(
          simulation_errc::external_source_binary_file_eof_error);

    if (not ext.read(src, static_cast<int>(src.buffer.size())))
        return make_error(
          simulation_errc::external_source_binary_file_eof_error);

    ext.offsets[static_cast<int>(client)] = pos;

    return success();
}

status binary_file_source::init(source& src, source_data& data) noexcept
{
    if (next_client >= max_clients)
        return make_error(
          simulation_errc::external_source_binary_file_size_error);

    src.index        = 0;
    data.chunk_id[0] = next_client;
    data.chunk_id[1] = next_offset;

    next_client += 1;
    next_offset += external_source_chunk_size;

    return binary_file_source_fill_buffer(*this, src, data);
}

status binary_file_source::update(source& src, source_data& data) noexcept
{
    const auto distance = static_cast<u64>(external_source_chunk_size) *
                          max_clients;
    const auto next = data.chunk_id[1] + distance;

    if (not binary_file_source_has_chunk(*this, next))
        return make_error(
          simulation_errc::external_source_binary_file_eof_error);

    data.chunk_id[1] = next;
    src.index        = 0;

    return binary_file_source_fill_buffer(*this, src, data);
}

status binary_file_source::restore(source& src, source_data& data) noexcept
{
    if (data.chunk_id[0] >= max_clients)
        return make_error(
          simulation_errc::external_source_binary_file_eof_error);

    if (offsets[static_cast<int>(data.chunk_id[0])] != data.chunk_id[1])
        return binary_file_source_fill_buffer(*this, src, data);

    src.buffer = binary_file_source_chunk(*this, data.chunk_id[0],
                                          data.chunk_id[1]);

    return success();
}

status binary_file_source::finalize(source& src, source_data&) noexcept
{
    src.clear();

    return success();
}

text_file_source::text_file_source(const path& p) noexcept
  : file_path(p)
{}

text_file_source::text_file_source(const text_file_source& other) noexcept
  : name(other.name)
  , buffer(other.buffer)
  , offset(other.offset)
  , length(other.length)
  , in_use(other.in_use)
  , file_path(other.file_path)
{}

void text_file_source::swap(text_file_source& other) noexcept
{
    std::swap(name, other.name);
    std::swap(buffer, other.buffer);
    std::swap(offset, other.offset);
    std::swap(length, other.length);
    std::swap(in_use, other.in_use);
    std::swap(file_path, other.file_path);
}

status text_file_source::init() noexcept
{
    if (ifs.is_open())
        ifs.close();

    const auto std_path = file_path.to_std_path();

    ifs.clear();
    ifs.open(std_path);
    if (!ifs)
        return make_error(
          simulation_errc::external_source_text_file_access_error);

    offset = no_chunk;
    length = 0;
    in_use = false;

    return success();
}

u32 text_file_source::read_chunk() noexcept
{
    u32 i = 0;

    while (i < external_source_chunk_size and (ifs >> buffer[i]))
        ++i;

    return i;
}

/// Reads the chunk at the current position of the stream: the last chunk of
/// the file can be incomplete.
static status text_file_source_fill_buffer(text_file_source& ext,
                                           source&           src,
                                           source_data&      data) noexcept
{
    const auto tellg = ext.ifs.tellg();
    if (tellg < 0)
        return make_error(simulation_errc::external_source_text_file_eof_error);

    const auto position = static_cast<u64>(tellg);
    const auto length   = ext.read_chunk();
    if (length == 0u)
        return make_error(simulation_errc::external_source_text_file_eof_error);

    data.chunk_id[0] = position;
    ext.offset       = position;
    ext.length       = length;
    src.buffer       = std::span(ext.buffer.data(), length);
    src.index        = 0;

    return success();
}

text_file_source& text_file_source::operator=(
  const text_file_source& other) noexcept
{
    if (this != &other) {
        text_file_source tmp{ other };
        swap(tmp);
    }

    return *this;
}

status text_file_source::init(source& src, source_data& data) noexcept
{
    // A text file is read sequentially: it can not be shared between sources.
    if (in_use)
        return make_error(
          simulation_errc::external_source_text_file_already_used);

    irt_check(text_file_source_fill_buffer(*this, src, data));
    in_use = true;

    return success();
}

status text_file_source::update(source& src, source_data& data) noexcept
{
    return text_file_source_fill_buffer(*this, src, data);
}

status text_file_source::restore(source& src, source_data& data) noexcept
{
    if (offset != data.chunk_id[0]) {
        if (!(is_numeric_castable<std::ifstream::off_type>(data.chunk_id[0])))
            return make_error(
              simulation_errc::external_source_text_file_eof_error);

        ifs.clear(); // a previous read can reach the end of file.
        if (!ifs.seekg(numeric_cast<std::ifstream::off_type>(data.chunk_id[0])))
            return make_error(
              simulation_errc::external_source_text_file_eof_error);

        // The fill function resets the position in the buffer.
        const auto index = src.index;
        irt_check(text_file_source_fill_buffer(*this, src, data));
        src.index = index;
    } else {
        src.buffer = std::span(buffer.data(), length);
    }

    in_use = true;

    return success();
}

status text_file_source::finalize(source& src, source_data&) noexcept
{
    src.clear();
    offset = no_chunk;
    length = 0;
    in_use = false;

    return success();
}

random_source::random_source(const distribution_type  type,
                             std::span<const real, 2> reals_,
                             std::span<const i32, 2>  ints_) noexcept
  : reals{ reals_[0], reals_[1] }
  , ints{ ints_[0], ints_[1] }
  , distribution{ type }
{}

random_source::random_source(const random_source& other) noexcept
  : name(other.name)
  , reals(other.reals)
  , ints(other.ints)
  , distribution(other.distribution)
{}

random_source& random_source::operator=(const random_source& other) noexcept
{
    if (this != &other) {
        random_source copy{ other };
        swap(copy);
    }

    return *this;
}

void random_source::swap(random_source& other) noexcept
{
    std::swap(name, other.name);
    std::swap(reals[0], other.reals[0]);
    std::swap(reals[1], other.reals[1]);
    std::swap(ints[0], other.ints[0]);
    std::swap(ints[1], other.ints[1]);
    std::swap(distribution, other.distribution);
}

status random_source::init() noexcept { return success(); }

status random_source::finalize(source& src, source_data& data) noexcept
{
    src.clear();
    data.chunk_id[2] = 0;

    return success();
}

status random_source::init(const u64      sim_seed,
                           const model_id mdl_id,
                           const u64      stream,
                           source&        src,
                           source_data&   data) noexcept
{
    // The key of the philox generator mixes the seed of the simulation and the
    // stream number: the sources of a model get independent sequences.
    data.chunk_id[0] = sim_seed ^ (stream * 0x9E3779B97F4A7C15ULL);
    // The dense index, not the whole identifier, which also holds the slot
    // of the model: the sequences do not depend on the storage. The constant
    // keeps the sequences of the former identifiers, a key 1 over the index.
    data.chunk_id[1] = (u64{ 1 } << 32) | static_cast<u64>(get_index(mdl_id));
    data.chunk_id[2] = 0u; // step
    data.chunk_id[3] = 0u; // index
    data.chunk_id[4] = 0u; // First random generator
    data.chunk_id[5] = 0u; // Second random generator

    // The buffer is filled now: the first values read are random values.
    src.buffer = std::span(data.chunk_real);

    return update(src, data);
}

// The distributions of the standard library are not portable: with the same
// generator, the STL of MSVC draws other numbers than libstdc++ and libc++.
// These functions follow the algorithm of libstdc++ and libc++.
static double canonical(philox_64_view& rng) noexcept
{
    const auto u = static_cast<double>(rng()) / 0x1p64;
    return u < 1.0 ? u : std::nextafter(1.0, 0.0);
}

static double uniform_real(philox_64_view& rng,
                           const double    a,
                           const double    b) noexcept
{
    return canonical(rng) * (b - a) + a;
}

static double exponential(philox_64_view& rng, const double lambda) noexcept
{
    return -std::log(1.0 - canonical(rng)) / lambda;
}

status random_source::update(source& src, source_data& data) noexcept
{
    philox_64_view rng{ data.chunk_id };
    src.index = 0;

    switch (distribution) {
    case distribution_type::uniform_int:
        data.chunk_real[0] = std::uniform_int_distribution(ints[0],
                                                           ints[1])(rng);
        data.chunk_real[1] = std::uniform_int_distribution(ints[0],
                                                           ints[1])(rng);
        break;

    case distribution_type::uniform_real:
        data.chunk_real[0] = uniform_real(rng, reals[0], reals[1]);
        data.chunk_real[1] = uniform_real(rng, reals[0], reals[1]);
        break;

    case distribution_type::bernouilli:
        data.chunk_real[0] = std::bernoulli_distribution(reals[0])(rng);
        data.chunk_real[1] = std::bernoulli_distribution(reals[0])(rng);
        break;

    case distribution_type::binomial:
        data.chunk_real[0] = std::binomial_distribution(ints[0], reals[0])(rng);
        data.chunk_real[1] = std::binomial_distribution(ints[0], reals[0])(rng);
        break;

    case distribution_type::negative_binomial:
        data.chunk_real[0] = std::negative_binomial_distribution(ints[0],
                                                                 reals[0])(rng);
        data.chunk_real[1] = std::negative_binomial_distribution(ints[0],
                                                                 reals[0])(rng);
        break;

    case distribution_type::geometric:
        data.chunk_real[0] = std::geometric_distribution(reals[0])(rng);
        data.chunk_real[1] = std::geometric_distribution(reals[0])(rng);
        break;

    case distribution_type::poisson:
        data.chunk_real[0] = std::poisson_distribution(reals[0])(rng);
        data.chunk_real[1] = std::poisson_distribution(reals[0])(rng);
        break;

    case distribution_type::exponential:
        data.chunk_real[0] = exponential(rng, reals[0]);
        data.chunk_real[1] = exponential(rng, reals[0]);
        break;

    case distribution_type::gamma:
        data.chunk_real[0] = std::gamma_distribution(reals[0], reals[1])(rng);
        data.chunk_real[1] = std::gamma_distribution(reals[0], reals[1])(rng);
        break;

    case distribution_type::weibull:
        data.chunk_real[0] = std::weibull_distribution(reals[0], reals[1])(rng);
        data.chunk_real[1] = std::weibull_distribution(reals[0], reals[1])(rng);
        break;

    case distribution_type::exterme_value:
        data.chunk_real[0] = std::extreme_value_distribution(reals[0],
                                                             reals[1])(rng);
        data.chunk_real[1] = std::extreme_value_distribution(reals[0],
                                                             reals[1])(rng);
        break;

    case distribution_type::normal:
        data.chunk_real[0] = std::normal_distribution(reals[0], reals[1])(rng);
        data.chunk_real[1] = std::normal_distribution(reals[0], reals[1])(rng);
        break;

    case distribution_type::lognormal:
        data.chunk_real[0] = std::lognormal_distribution(reals[0],
                                                         reals[1])(rng);
        data.chunk_real[1] = std::lognormal_distribution(reals[0],
                                                         reals[1])(rng);
        break;

    case distribution_type::chi_squared:
        data.chunk_real[0] = std::chi_squared_distribution(reals[0])(rng);
        data.chunk_real[1] = std::chi_squared_distribution(reals[0])(rng);
        break;

    case distribution_type::cauchy:
        data.chunk_real[0] = std::cauchy_distribution(reals[0], reals[1])(rng);
        data.chunk_real[1] = std::cauchy_distribution(reals[0], reals[1])(rng);
        break;

    case distribution_type::fisher_f:
        data.chunk_real[0] = std::fisher_f_distribution(reals[0],
                                                        reals[1])(rng);
        data.chunk_real[1] = std::fisher_f_distribution(reals[0],
                                                        reals[1])(rng);
        break;

    case distribution_type::student_t:
        data.chunk_real[0] = std::student_t_distribution(reals[0])(rng);
        data.chunk_real[1] = std::student_t_distribution(reals[0])(rng);
        break;
    }

    return success();
}

void random_source::fill(std::span<real>    buffer,
                         const source&      src,
                         const source_data& data) noexcept
{
    source      source_copy{ src };
    source_data source_data{ data };

    for (sz i = 0u; i < buffer.size(); i += 2u) {
        if (const auto ret = update(source_copy, source_data);
            ret.has_error()) {
            log(log_level::error, [&](auto& m) {
                format(m, "Error while updating random source: {}",
                       ret.error());
            });

            break;
        }

        buffer[i] = source_data.chunk_real[0];
        if (i + 1u < buffer.size())
            buffer[i + 1] = source_data.chunk_real[1];
    }
}

status random_source::restore(source& /*src*/, source_data& /*data*/) noexcept
{
    return success();
}

status external_source::prepare() noexcept
{
    for (auto& src : constant_sources)
        irt_check(src.init());

    for (auto& src : binary_file_sources)
        irt_check(src.init());

    for (auto& src : text_file_sources)
        irt_check(src.init());

    for (auto& src : random_sources)
        irt_check(src.init());

    return success();
}

external_source::external_source(
  const external_source_reserve_definition& res) noexcept
  : constant_sources{ res.constant_nb.value() }
  , binary_file_sources{ res.binary_file_nb.value() }
  , text_file_sources{ res.text_file_nb.value() }
  , random_sources{ res.random_nb.value() }
  , binary_file_max_client{ res.binary_file_max_client.value() }
  , random_max_client{ res.random_max_client.value() }
{}

void external_source::clear() noexcept
{
    constant_sources.clear();
    binary_file_sources.clear();
    text_file_sources.clear();
    random_sources.clear();
}

void external_source::destroy() noexcept
{
    constant_sources.destroy();
    binary_file_sources.destroy();
    text_file_sources.destroy();
    random_sources.destroy();
}

static std::span<real> random_fill(const random_factor& f,
                                   std::span<u64, 6>    key,
                                   std::span<real>      values) noexcept
{
    philox_64_view rng{ key };

    switch (f.dist) {
    case distribution_type::uniform_int:
        for (sz i = 0, e = values.size(); i != e; ++i)
            values[i] = std::uniform_int_distribution(f.ints[0],
                                                      f.ints[1])(rng);

        break;
    case distribution_type::uniform_real:
        for (sz i = 0, e = values.size(); i != e; ++i)
            values[i] = std::uniform_real_distribution(f.reals[0],
                                                       f.reals[1])(rng);

        break;
    case distribution_type::bernouilli:
        for (sz i = 0, e = values.size(); i != e; ++i)

            values[i] = std::bernoulli_distribution(f.reals[0])(rng);

        break;
    case distribution_type::binomial:
        for (sz i = 0, e = values.size(); i != e; ++i)
            values[i] = std::binomial_distribution(f.ints[0], f.reals[0])(rng);

        break;
    case distribution_type::negative_binomial:
        for (sz i = 0, e = values.size(); i != e; ++i)
            values[i] = std::negative_binomial_distribution(f.ints[0],
                                                            f.reals[0])(rng);

        break;
    case distribution_type::geometric:
        for (sz i = 0, e = values.size(); i != e; ++i)
            values[i] = std::geometric_distribution(f.reals[0])(rng);

        break;
    case distribution_type::poisson:
        for (sz i = 0, e = values.size(); i != e; ++i)
            values[i] = std::poisson_distribution(f.reals[0])(rng);

        break;
    case distribution_type::exponential:
        for (sz i = 0, e = values.size(); i != e; ++i)
            values[i] = std::exponential_distribution(f.reals[0])(rng);

        break;
    case distribution_type::gamma:
        for (sz i = 0, e = values.size(); i != e; ++i)
            values[i] = std::gamma_distribution(f.reals[0], f.reals[1])(rng);

        break;
    case distribution_type::weibull:
        for (sz i = 0, e = values.size(); i != e; ++i)
            values[i] = std::weibull_distribution(f.reals[0], f.reals[1])(rng);

        break;
    case distribution_type::exterme_value:
        for (sz i = 0, e = values.size(); i != e; ++i)
            values[i] = std::extreme_value_distribution(f.reals[0],
                                                        f.reals[1])(rng);

        break;
    case distribution_type::normal:
        for (sz i = 0, e = values.size(); i != e; ++i)
            values[i] = std::normal_distribution(f.reals[0], f.reals[1])(rng);

        break;
    case distribution_type::lognormal:
        for (sz i = 0, e = values.size(); i != e; ++i)
            values[i] = std::lognormal_distribution(f.reals[0],
                                                    f.reals[1])(rng);

        break;
    case distribution_type::chi_squared:
        for (sz i = 0, e = values.size(); i != e; ++i)
            values[i] = std::chi_squared_distribution(f.reals[0])(rng);

        break;
    case distribution_type::cauchy:
        for (sz i = 0, e = values.size(); i != e; ++i)
            values[i] = std::cauchy_distribution(f.reals[0], f.reals[1])(rng);

        break;
    case distribution_type::fisher_f:
        for (sz i = 0, e = values.size(); i != e; ++i)
            values[i] = std::fisher_f_distribution(f.reals[0], f.reals[1])(rng);

        break;
    case distribution_type::student_t:
        for (sz i = 0, e = values.size(); i != e; ++i)
            values[i] = std::student_t_distribution(f.reals[0])(rng);
        break;

    default:
        unreachable();
    }

    return values;
}

vector<real> random_factor::gen(std::span<u64, 6> key) const noexcept
{
    debug::ensure(count > 0u);

    vector<real> ret(count == 0 ? 1 : count);

    (void)random_fill(*this, key, std::span<real>(ret.begin(), ret.end()));

    return ret;
}

} // namespace irt
