// Copyright (c) 2024 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/dot-parser.hpp>
#include <irritator/format.hpp>
#include <irritator/random.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <istream>
#include <random>
#include <streambuf>
#include <string_view>

#include <fmt/color.h>
#include <fmt/format.h>
#include <fmt/ostream.h>

namespace irt {

//
// dot-parser
//

enum class msg_id : u8 {
    missing_token,
    missing_strict_or_graph,
    missing_graph_type,
    unknown_graph_type,
    missing_open_brace,
    unknown_attribute,
    missing_comma,
    parse_real,
    undefined_slash_symbol,
    missing_reg_path,
    missing_dir_path,
    missing_file_path,
};

static constexpr std::string_view msg_fmt[] = {
    "missing token at line {}\n",
    "missing strict or graph type at line {}\n",
    "missing graph type at line {}\n",
    "unknown graph type `{}' at line {}\n",
    "missing open brace at line {}\n",
    "unknwon attribute `{}' = `{}' at line {}\n",
    "missing comma character in `{}'\n",
    "fail to parse `{}' to read a float\n",
    "undefined `/{}' sequence at line {}\n",
    "missing registered path\n",
    "missing directory path\n",
    "missing file path\n"
};

enum class element_type : irt::u16 {
    none,

    digraph,
    edge,
    graph,
    node,
    strict,
    subgraph,

    id,
    integer,
    double_quote,

    opening_brace,   // {
    closing_brace,   // }
    colon,           // :
    comma,           // ,
    semicolon,       // ;
    equals,          // =
    opening_bracket, // [
    closing_bracket, // ]
    directed_edge,   // ->
    undirected_edge, // --
};

/**
   Return lower case of char @c c iff @c c is upper ascii character.

   @param c The character to convert iff @c c if upper ascii character.
   @return The lower car of the @c c parameter.
 */
inline static auto ascii_tolower(const char c) noexcept -> char
{
    return ((static_cast<unsigned>(c) - 65u) < 26) ? c + 'a' - 'A' : c;
}

/**
   Return true if the lower characters @c a and @c b are equals.

   @param a The character to convert iff @c c if upper ascii character.
   @param b The character to convert iff @c c if upper ascii character.
 */
inline static auto ichar_equals(char a, char b) noexcept -> bool
{
    return ascii_tolower(a) == ascii_tolower(b);
}

/**
   Returns @c true if two strings are equal, using a case-insensitive
   comparison. The case-comparison operation is defined only for low-ASCII
   characters.

   @param lhs The string on the left side of the equality
   @param rhs The string on the right side of the equality
 */
inline static auto iequals(std::string_view lhs, std::string_view rhs) noexcept
  -> bool
{
    auto n = lhs.size();
    if (rhs.size() != n)
        return false;

    auto p1 = lhs.data();
    auto p2 = rhs.data();
    char a, b;

    while (n--) {
        a = *p1++;
        b = *p2++;

        if (a != b)
            goto slow;
    }

    return true;

slow:
    do {
        if (ascii_tolower(a) != ascii_tolower(b))
            return false;
        a = *p1++;
        b = *p2++;
    } while (n--);

    return true;
}

enum class str_id : irt::u32;

struct token {
    element_type type = element_type::none;
    str_id       str  = irt::undefined<str_id>();

    constexpr token() noexcept = default;

    explicit constexpr token(const element_type t) noexcept
      : type{ t }
    {}

    constexpr token(const element_type t, const str_id s) noexcept
      : type{ t }
      , str{ s }
    {}

    constexpr bool is_string() const noexcept
    {
        return irt::any_equal(type, element_type::id, element_type::integer,
                              element_type::double_quote);
    }

    constexpr bool operator[](const element_type t) const noexcept
    {
        return type == t;
    }
};

static element_type convert_to_element_type(const std::string_view str) noexcept
{
    static constexpr std::string_view strs[] = {
        "digraph", "edge", "graph", "node", "strict", "subgraph",
    };

    static constexpr element_type types[] = {
        element_type::digraph, element_type::edge,   element_type::graph,
        element_type::node,    element_type::strict, element_type::subgraph,
    };

    const auto beg = std::begin(strs);
    const auto end = std::end(strs);
    const auto it  = irt::binary_find(
      beg, end, str, [](const auto l, const auto r) noexcept -> bool {
          for (sz i = 0, e = std::min(l.size(), r.size()); i != e; ++i)
              if (not ichar_equals(l[i], r[i]))
                  return l[i] < r[i];

          return l.size() < r.size();
      });

    return it != end ? types[std::distance(beg, it)] : element_type::id;
}

static constexpr bool starts_as_id(int c) noexcept
{
    return ('a' <= c and c <= 'z') or ('A' <= c and c <= 'Z') or
           ('\200' <= c and c <= '\377') or (c == '_');
}

static constexpr bool starts_as_number(int c) noexcept
{
    switch (c) {
    case '-':
    case '.':
    case '0':
    case '1':
    case '2':
    case '3':
    case '4':
    case '5':
    case '6':
    case '7':
    case '8':
    case '9':
        return true;

    default:
        return false;
    }
}

/// Open addressing hash table with linear probing. Node names are never
/// removed during the parsing, so no tombstone is required.
class node_name_index
{
    struct slot {
        std::string_view name;
        graph_node_id    id = undefined<graph_node_id>();
    };

    vector<slot> m_slots;
    std::size_t  m_size = 0;

    static constexpr std::size_t hash(const std::string_view str) noexcept
    {
        std::uint64_t h = 14695981039346656037ull; // FNV-1a
        for (const auto c : str) {
            h ^= static_cast<unsigned char>(c);
            h *= 1099511628211ull;
        }

        return static_cast<std::size_t>(h);
    }

    std::size_t find_slot(const std::string_view name) const noexcept
    {
        const auto mask = m_slots.size() - 1u;
        auto       i    = hash(name) & mask;

        while (is_defined(m_slots[i].id) and m_slots[i].name != name)
            i = (i + 1u) & mask;

        return i;
    }

    bool rehash(const std::size_t capacity) noexcept
    {
        vector<slot> old;
        std::swap(old, m_slots);

        if (not m_slots.resize(capacity, slot{}))
            return false;

        for (const auto& s : old)
            if (is_defined(s.id))
                m_slots[find_slot(s.name)] = s;

        return true;
    }

public:
    const graph_node_id* get(const std::string_view name) const noexcept
    {
        if (m_slots.empty())
            return nullptr;

        const auto& s = m_slots[find_slot(name)];
        return is_defined(s.id) ? &s.id : nullptr;
    }

    /// The @a name must outlive the index and must not be already inserted.
    bool insert(const std::string_view name, const graph_node_id id) noexcept
    {
        if ((m_size + 1u) * 2u > m_slots.size())
            if (not rehash(m_slots.empty() ? 1024u : m_slots.size() * 2u))
                return false;

        m_slots[find_slot(name)] = slot{ name, id };
        ++m_size;
        return true;
    }
};

class input_stream_buffer
{
private:
    small_string<512> warnings;

    template<msg_id Index, typename... Args>
    constexpr void warning(Args&&... args) noexcept
    {
        constexpr auto idx = static_cast<std::underlying_type_t<msg_id>>(Index);
        static_assert(0 <= idx and idx < std::size(msg_fmt));

        if (warnings.size() + 20 > warnings.capacity())
            return;

        const auto start     = warnings.size();
        const auto remaining = warnings.capacity() - start;
        const auto ret = fmt::vformat_to_n(warnings.data() + start, remaining,
                                           msg_fmt[idx],
                                           fmt::make_format_args(args...));

        warnings.resize(start + ret.size);

        if (warnings.size() + 20 > warnings.capacity())
            log(log_level::warning, [&](auto& msg) {
                format(msg, "dot-parser: {}", warnings.sv());
            });
    }

    template<msg_id Index, typename... Args>
    constexpr auto error(Args&&... args) noexcept -> bool
    {
        constexpr auto idx = static_cast<std::underlying_type_t<msg_id>>(Index);
        static_assert(0 <= idx and idx < std::size(msg_fmt));

        auto       title = small_string<256>{};
        const auto ret   = fmt::vformat_to_n(title.data(), title.capacity(),
                                             msg_fmt[idx],
                                             fmt::make_format_args(args...));
        title.resize(ret.size);

        log(log_level::error,
            [&](auto& msg) { format(msg, "dot-parser: {}", title.sv()); });

        return false;
    }

#if !defined(__APPLE__)
    auto to_float_str(const std::string_view sv) noexcept
      -> std::optional<std::pair<float, std::string_view>>
    {
        auto f = 0.f;

        if (auto ret = std::from_chars(sv.data(), sv.data() + sv.size(), f);
            ret.ec == std::errc{})
            return std::make_pair(f, sv.substr(ret.ptr - sv.data()));

        return std::nullopt;
    }

    auto to_float(const std::string_view sv) noexcept -> float
    {
        auto f = 0.f;

        if (auto ret = std::from_chars(sv.data(), sv.data() + sv.size(), f);
            ret.ec == std::errc{})
            return f;

        warning<msg_id::parse_real>(sv);

        return 0.f;
    }
#else
    auto to_float_str(const std::string_view sv) noexcept
      -> std::optional<std::pair<float, std::string_view>>
    {
        auto* str     = sv.data();
        auto* str_end = const_cast<char*>(sv.data()) + sv.size();

        const auto flt = std::strtof(str, &str_end);
        if (flt == 0.0 and str_end == str) {
            return std::nullopt;
        } else {
            return std::make_pair(flt, sv.substr(str_end - str));
        }
    }

    auto to_float(const std::string_view sv) noexcept -> float
    {
        auto* str     = sv.data();
        auto* str_end = const_cast<char*>(sv.data()) + sv.size();

        const auto ret = std::strtof(str, &str_end);
        if (ret == 0.f and errno != 0) {
            warning<msg_id::parse_real>(sv);
            return 0.f;
        }
        return ret;
    }
#endif

    /// Read two or three comma separated reals with or without the
    /// exclamation final character at last position.
    ///
    /// @param str The string buffer to parse.
    /// @return The float vector read.
    auto to_2_or_3_pos(const std::string_view str) noexcept
      -> std::array<float, 3>
    {
        if (const auto first = to_float_str(str); first.has_value()) {
            const auto& [float_1, s_str] = *first;

            if (not s_str.empty() and s_str[0] == ',') {
                const auto second_str = s_str.substr(1u,
                                                     std::string_view::npos);

                if (const auto second = to_float_str(second_str);
                    second.has_value()) {
                    const auto& [float_2, s_str2] = *second;

                    if (not s_str2.empty() and s_str2[0] == ',') {
                        const auto third_str = s_str2.substr(
                          1u, std::string_view::npos);

                        return std::array<float, 3>{ float_1, float_2,
                                                     to_float(third_str) };
                    }
                }

                return std::array<float, 3>{ float_1, to_float(second_str),
                                             0.f };
            } else {
                warning<msg_id::missing_comma>(s_str);
            }
        }

        return std::array<float, 3>{};
    }

public:
    static constexpr int ring_length = 32;

    using token_ring_type = irt::small_ring_buffer<token, ring_length>;

    using strings_type = irt::id_data_array<
      void,
      str_id,
      allocator<new_delete_memory_resource>,
      vector<char>>;

    const file_access&      fs;
    const component_access& ids;
    registred_path_id       from;

    strings_type strings;

    token_ring_type tokens;
    std::istream&   is;
    irt::i64        line = 0;

    graph g;

    node_name_index name_to_node_id;

    error_code ec;

    /** Default is to fill the token ring buffer from the @c std::istream.
     *
     *  @param mod To get component
     *  @param stream The default input stream.
     *  @param start_fill_tokens Start the parsing/tokenizing in constructor.
     */
    input_stream_buffer(const file_access&      fs_,
                        const component_access& ids_,
                        const registred_path_id from_,
                        std::istream&           stream,
                        bool start_fill_tokens = true) noexcept
      : fs{ fs_ }
      , ids{ ids_ }
      , from{ from_ }
      , strings{ 64 }
      , is{ stream }
    {
        if (start_fill_tokens) {
            if (const auto ret = fill_tokens(); ret.has_error()) {
                log(log_level::error, [&](auto& msg) {
                    format(msg, "dot-parser: {}", ret.error());
                });
            }
        }
    }

private:
    /**
     * Search the identifier of a node called @a name or add it. This function
     * returns a valid identifier or an @a error_code if the container can not
     * be grow to store more nodes.
     * @param name The string to search into node names.
     * @return A valid @a graph_node_id or a @a error_code.
     */
    auto find_or_add_node(std::string_view name) noexcept
      -> expected<graph_node_id>
    {
        if (auto* found = name_to_node_id.get(name); found)
            return *found;

        if (not g.nodes.can_alloc(1)) {
            if (not g.nodes.grow<2, 1>())
                return make_error(modeling_errc::dot_memory_insufficient);

            const auto c = g.nodes.capacity();

            if (not(g.nodes.reserve(c) and g.node_names.resize(c) and
                    g.node_labels.resize(c) and g.node_positions.resize(c) and
                    g.node_areas.resize(c) and g.node_components.resize(c)))
                return make_error(modeling_errc::dot_memory_insufficient);
        }

        const auto id  = g.nodes.alloc();
        const auto idx = irt::get_index(id);

        g.node_names[idx]     = g.buffer.append(name);
        g.node_labels[idx]    = std::string_view{};
        g.node_positions[idx] = { 0.f, 0.f, 0.f };
        g.node_areas[idx]     = 0.f;
        if (not name_to_node_id.insert(g.node_names[idx], id))
            return make_error(modeling_errc::dot_memory_insufficient);

        return id;
    }

    auto add_port(std::string_view name) noexcept
    {
        return g.buffer.append(name);
    }

    expected<void> can_alloc_or_grow_strings() noexcept
    {
        if (not strings.can_alloc(1) and not strings.grow<4, 1>(1))
            return make_error(modeling_errc::dot_memory_insufficient);

        return {};
    }

    expected<token> read_negative_integer() noexcept
    {
        if (auto ec = can_alloc_or_grow_strings(); not ec)
            return ec.error();

        const auto id  = strings.alloc_id();
        auto&      str = strings.get<vector<char>>(id);
        char       c;
        str.clear();
        str.push_back('-');

        while (is.get(c)) {
            if (c == '.' or c == '-' or ('0' <= c and c <= '9')) {
                str.push_back(c);
            } else {
                is.unget();
                break;
            }
        }

        return token{ element_type::integer, id };
    }

    expected<token> read_integer() noexcept
    {
        if (auto ec = can_alloc_or_grow_strings(); not ec)
            return ec.error();

        const auto id  = strings.alloc_id();
        auto&      str = strings.get<vector<char>>(id);
        char       c;
        str.clear();

        while (is.get(c)) {
            if (c == '.' or c == '-' or ('0' <= c and c <= '9')) {
                str.push_back(c);
            } else {
                is.unget();
                break;
            }
        }

        return token{ element_type::integer, id };
    }

    expected<token> read_id() noexcept
    {
        if (auto ec = can_alloc_or_grow_strings(); not ec)
            return ec.error();

        const auto id  = strings.alloc_id();
        auto&      str = strings.get<vector<char>>(id);
        char       c;
        str.clear();

        while (is.get(c)) {
            if (('a' <= c and c <= 'z') or ('A' <= c and c <= 'Z') or
                (static_cast<int>(c) <= '\377') or ('0' <= c and c <= '9') or
                (c == '_')) {
                str.push_back(static_cast<char>(c));
            } else {
                is.unget();
                break;
            }
        }

        return token{ element_type::id, id };
    }

    expected<token> read_double_quote() noexcept
    {
        if (auto ec = can_alloc_or_grow_strings(); not ec)
            return ec.error();

        const auto id  = strings.alloc_id();
        auto&      str = strings.get<vector<char>>(id);
        char       c;
        str.clear();

        while (is.get(c)) {
            if (c != '\"') {
                str.push_back(static_cast<char>(c));
            } else {
                break;
            }
        }

        return token{ element_type::double_quote, id };
    }

    /** Continue to read characters from input stream until the string \*\/ is
     * found. */
    void forget_c_comment() noexcept
    {
        char c;

        while (is.get(c)) {
            if (c == '*') {
                if (is.get(c)) {
                    if (c == '/')
                        return;
                }
            }
        }
    }

    /** Continue to read characters from input stream until the end of
     * line is found. */
    void forget_cpp_comment() noexcept
    {
        char c;

        while (is.get(c))
            if (c == '\n')
                return;
    }

    /** Continue to read characters from input stream until the end of
     * line is found. */
    void forget_line() noexcept
    {
        char c;

        while (is.get(c))
            if (c == '\n')
                return;
    }

    /** Returns the element of token ring buffer. If the buffer is
     * empty, read the @c std::istream. If the @c std::istream is empty
     * and token ring buffer is empty,  the @c element_type::none token
     * is returned.
     */
    token pop_token() noexcept
    {
        debug::ensure(not tokens.empty());

        const auto head = *tokens.head();
        tokens.pop_head();

        return head;
    }

    /** Returns true if the next element in the ring buffer is @c type.
     * otherwise returns false. */
    bool next_token_is(const element_type type) noexcept
    {
        if (tokens.empty())
            (void)fill_tokens();

        if (tokens.empty())
            return error<msg_id::missing_token>(line);

        return tokens.head()->operator[](type);
    }

    /** Returns true if the next element in the ring buffer is @c type.
     * otherwise returns false. */
    bool next_token_is_string() noexcept
    {
        if (tokens.empty())
            (void)fill_tokens();

        if (tokens.empty())
            return error<msg_id::missing_token>(line);

        return tokens.head()->is_string();
    }

    expected<void> fill_tokens() noexcept
    {
        char c, c2;

        while (not tokens.full() and is.get(c)) {
            if (c == '\n') {
                line++;
            } else if (c == '#') {
                forget_line();
            } else if (c == '/') {
                if (is.get(c2)) {
                    if (c2 == '*')
                        forget_c_comment();
                    else if (c2 == '/')
                        forget_cpp_comment();
                    else {
                        is.unget();
                        warning<msg_id::undefined_slash_symbol>(c2, line);
                    }
                }
            } else if (c == '\t' or c == ' ') {
            } else if (c == '-') {
                if (is.get(c2)) {
                    if (c2 == '-')
                        tokens.emplace_tail(element_type::undirected_edge);
                    else if (c2 == '>')
                        tokens.emplace_tail(element_type::directed_edge);
                    else {
                        is.unget();
                        if (auto ret = read_negative_integer(); ret.has_error())
                            return ret.error();
                        else
                            tokens.emplace_tail(*ret);
                    }
                }
            } else if (starts_as_id(c)) {
                is.unget();
                if (auto ret = read_id(); ret.has_error())
                    return ret.error();
                else
                    tokens.emplace_tail(*ret);
            } else if (starts_as_number(c)) {
                is.unget();
                if (auto ret = read_integer(); ret.has_error())
                    return ret.error();
                else
                    tokens.emplace_tail(*ret);
            } else if (c == '\"') {
                if (auto ret = read_double_quote(); ret.has_error())
                    return ret.error();
                else
                    tokens.emplace_tail(*ret);
            } else if (c == '{') {
                tokens.emplace_tail(element_type::opening_brace);
            } else if (c == '}') {
                tokens.emplace_tail(element_type::closing_brace);
            } else if (c == '[') {
                tokens.emplace_tail(element_type::opening_bracket);
            } else if (c == ']') {
                tokens.emplace_tail(element_type::closing_bracket);
            } else if (c == ';') {
                tokens.emplace_tail(element_type::semicolon);
            } else if (c == ':') {
                tokens.emplace_tail(element_type::colon);
            } else if (c == ',') {
                tokens.emplace_tail(element_type::comma);
            } else if (c == '=') {
                tokens.emplace_tail(element_type::equals);
            }
        }

        return {};
    }

    bool check_minimum_tokens(std::integral auto nb) noexcept
    {
        debug::ensure(std::cmp_less(nb, tokens.capacity()));

        if (std::cmp_greater_equal(tokens.size(), nb))
            return true;

        (void)fill_tokens();

        return std::cmp_greater_equal(tokens.size(), nb);
    }

    bool next_is_edge() noexcept
    {
        if (not check_minimum_tokens(2))
            return error<msg_id::missing_token>(line);

        auto        it     = tokens.head();
        const auto& first  = *it++;
        const auto& second = *it++;

        if (first.is_string()) {
            if (second[element_type::colon]) {
                if (not check_minimum_tokens(3))
                    return error<msg_id::missing_token>(line);

                const auto& third = *it++;
                if (third.is_string()) {
                    if (not check_minimum_tokens(4))
                        return error<msg_id::missing_token>(line);

                    const auto& four = *it++;

                    return four[element_type::directed_edge] or
                           four[element_type::undirected_edge];
                } else {
                    return error<msg_id::missing_token>(line);
                }
            } else {
                return second[element_type::directed_edge] or
                       second[element_type::undirected_edge];
            }
        }

        return error<msg_id::missing_token>(line);
    }

    bool next_is_attributes() noexcept
    {
        if (not check_minimum_tokens(2))
            return error<msg_id::missing_token>(line);

        auto        it     = tokens.head();
        const auto& first  = *it++;
        const auto& second = *it++;

        return first[element_type::opening_bracket] and
               (second[element_type::closing_bracket] or second.is_string());
    }

    class dot_component
    {
    public:
        static auto make(const std::string_view f) noexcept
        {
            return dot_component(std::string_view{}, std::string_view{}, f);
        }

        static auto make(const std::string_view d,
                         const std::string_view f) noexcept
        {
            return dot_component(std::string_view{}, d, f);
        }

        static auto make(const std::string_view r,
                         const std::string_view d,
                         const std::string_view f) noexcept
        {
            return dot_component(r, d, f);
        }

    private:
        dot_component(std::string_view reg_,
                      std::string_view dir_,
                      std::string_view file_) noexcept
          : reg{ reg_ }
          , dir{ dir_ }
          , file{ file_ }
        {}

    public:
        std::string_view reg;
        std::string_view dir;
        std::string_view file;
    };

    auto split_colon(const std::string_view str) noexcept -> dot_component
    {
        const auto first = str.find(':');

        if (first != std::string_view::npos and first < str.size()) {
            const auto left  = str.substr(0, first);
            const auto right = str.substr(first + 1);

            const auto second = right.find(':');
            if (second != std::string_view::npos and second < right.size()) {
                return dot_component::make(left, right.substr(0, second),
                                           right.substr(second + 1));
            } else {
                return dot_component::make(left, right);
            }
        } else {
            return dot_component::make(str);
        }
    }

    component_id search_component(const std::string_view str) noexcept
    {
        const auto  name_3  = split_colon(str);
        const auto  file_id = fs.find_file(name_3.reg, name_3.dir, name_3.file,
                                           from);
        const auto* fp      = fs.file_paths.try_to_get(file_id);
        if (not fp) {
            log(log_level::error, [&](auto& m) {
                format(m,
                       "dot-paser: fail to found component from string: `{}'",
                       str);
            });

            return undefined<component_id>();
        }

        for (const auto id : ids)
            if (ids.component_file_paths[id].file == file_id)
                return id;

        log(log_level::error, [&](auto& m) {
            format(m, "dot-parser: fail to found component from string: `{}'",
                   str);
        });

        return undefined<component_id>();
    }

    bool parse_attributes(const graph_node_id id) noexcept
    {
        using namespace std::string_view_literals;

        if (not check_minimum_tokens(1))
            return error<msg_id::missing_token>(line);

        auto bracket = pop_token();
        if (not bracket[element_type::opening_bracket])
            return error<msg_id::missing_token>(line);

        for (;;) {
            if (not check_minimum_tokens(1))
                return error<msg_id::missing_token>(line);

            auto left = pop_token();
            if (left[element_type::closing_bracket])
                return true;

            if (not check_minimum_tokens(3))
                return error<msg_id::missing_token>(line);

            if (not left.is_string())
                return error<msg_id::missing_token>(line);

            auto middle = pop_token();
            if (not middle[element_type::equals])
                return error<msg_id::missing_token>(line);

            auto right = pop_token();
            if (not right.is_string())
                return error<msg_id::missing_token>(line);

            const auto left_str  = get_and_free_string(left);
            const auto right_str = get_and_free_string(right);

            if (iequals(left_str.to_sv(), "area"sv)) {
                g.node_areas[irt::get_index(id)] = to_float(right_str.to_sv());
            } else if (iequals(left_str.to_sv(), "component"sv) or
                       iequals(left_str.to_sv(), "class"sv)) {
                g.node_components[irt::get_index(id)] = search_component(
                  right_str.to_sv());
            } else if (iequals(left_str.to_sv(), "label"sv)) {
                g.node_labels[irt::get_index(id)] = g.buffer.append(
                  right_str.to_sv());
            } else if (iequals(left_str.to_sv(), "pos"sv)) {
                g.node_positions[irt::get_index(id)] = to_2_or_3_pos(
                  right_str.to_sv());
            } else {
                warning<msg_id::unknown_attribute>(left_str.to_sv(),
                                                   right_str.to_sv(), line);
            }

            auto close_backet_or_comma = pop_token();
            if (close_backet_or_comma[element_type::comma] or
                close_backet_or_comma[element_type::semicolon]) {
                continue;
            } else if (close_backet_or_comma[element_type::closing_bracket]) {
                return true;
            } else {
                return error<msg_id::missing_token>(line);
            }
        }
    }

    bool parse_attributes(const graph_edge_id id) noexcept
    {
        using namespace std::string_view_literals;

        if (not check_minimum_tokens(1))
            return error<msg_id::missing_token>(line);

        auto bracket = pop_token();
        if (not bracket[element_type::opening_bracket])
            return error<msg_id::missing_token>(line);

        for (;;) {
            if (not check_minimum_tokens(1))
                return error<msg_id::missing_token>(line);

            auto left = pop_token();
            if (left[element_type::closing_bracket])
                return true;

            if (not check_minimum_tokens(3))
                return error<msg_id::missing_token>(line);

            if (not left.is_string())
                return error<msg_id::missing_token>(line);

            auto middle = pop_token();
            if (not middle[element_type::equals])
                return error<msg_id::missing_token>(line);

            auto right = pop_token();
            if (not right.is_string())
                return error<msg_id::missing_token>(line);

            const auto left_str  = get_and_free_string(left);
            const auto right_str = get_and_free_string(right);

            if (iequals(left_str.to_sv(), "penwidth"sv)) {
                g.edges_penwidths[id] = to_float(right_str.to_sv());
            } else {
                warning<msg_id::unknown_attribute>(left_str.to_sv(),
                                                   right_str.to_sv(), line);
            }

            auto close_backet_or_comma = pop_token();
            if (close_backet_or_comma[element_type::comma] or
                close_backet_or_comma[element_type::semicolon]) {
                continue;
            } else if (close_backet_or_comma[element_type::closing_bracket]) {
                return true;
            } else {
                return error<msg_id::missing_token>(line);
            }
        }
    }

    bool parse_edge() noexcept
    {
        if (not check_minimum_tokens(3))
            return error<msg_id::missing_token>(line);

        const auto from = pop_token();
        if (not from.is_string())
            return error<msg_id::missing_token>(line);

        const auto from_str = get_and_free_string(from);
        const auto from_id  = find_or_add_node(from_str.to_sv());
        if (from_id.has_error()) {
            ec = from_id.error();
            return error<msg_id::missing_token>(line);
        }

        std::string_view port_src;
        std::string_view port_dst;

        if (next_token_is(element_type::colon)) {
            pop_token();
            if (next_token_is(element_type::id)) {
                const auto port     = pop_token();
                const auto port_str = get_and_free_string(port);
                port_src            = add_port(port_str.to_sv());
            }
        }

        const auto type = pop_token();
        if (not(type.type == element_type::directed_edge or
                type.type == element_type::undirected_edge))
            return error<msg_id::missing_token>(line);

        const auto to = pop_token();
        if (not to.is_string())
            return error<msg_id::missing_token>(line);

        const auto to_str = get_and_free_string(to);
        const auto to_id  = find_or_add_node(to_str.to_sv());
        if (to_id.has_error()) {
            ec = to_id.error();
            return error<msg_id::missing_token>(line);
        }

        if (next_token_is(element_type::colon)) {
            pop_token();
            if (next_token_is(element_type::id)) {
                const auto port     = pop_token();
                const auto port_str = get_and_free_string(port);
                port_dst            = add_port(port_str.to_sv());
            }
        }

        const auto new_edge_id = g.alloc_edge(*from_id, *to_id);
        if (new_edge_id.has_error()) {
            ec = make_error(modeling_errc::dot_memory_insufficient);
            return error<msg_id::missing_token>(line);
        }

        const auto id               = *new_edge_id;
        g.edges_nodes[id][0].second = port_src;
        g.edges_nodes[id][1].second = port_dst;
        g.edges_penwidths[id]       = 0.f;

        return next_is_attributes() ? parse_attributes(id) : true;
    }

    bool parse_node() noexcept
    {
        if (not check_minimum_tokens(1))
            return error<msg_id::missing_token>(line);

        const auto node_id = pop_token();
        if (not node_id.is_string())
            return error<msg_id::missing_token>(line);

        const auto str = get_and_free_string(node_id);
        const auto id  = find_or_add_node(str.to_sv());

        if (id.has_error()) {
            ec = id.error();
            return error<msg_id::missing_token>(line);
        }

        return next_is_attributes() ? parse_attributes(*id) : true;
    }

    bool parse_stmt_list() noexcept
    {
        if (not check_minimum_tokens(2))
            return error<msg_id::missing_token>(line);

        const auto open = pop_token();
        if (not open[element_type::opening_brace])
            return error<msg_id::missing_token>(line);

        while (check_minimum_tokens(1)) {
            if (next_token_is(element_type::closing_brace)) {
                pop_token();
                return true;
            }

            const auto success = next_is_edge() ? parse_edge() : parse_node();
            if (not success)
                return error<msg_id::missing_token>(line);

            if (check_minimum_tokens(1) and
                next_token_is(element_type::semicolon))
                pop_token();
        }

        if (not check_minimum_tokens(1))
            return error<msg_id::missing_token>(line);

        auto closing = pop_token();
        return closing.type == element_type::closing_brace;
    }

    bool parse_graph_type(const token type) noexcept
    {
        if (not type.is_string())
            return error<msg_id::missing_graph_type>(false, line);

        const auto s = get_and_free_string(type);
        return parse_graph_type(s.to_sv());
    }

    bool parse_graph_type(const std::string_view type) noexcept
    {
        switch (convert_to_element_type(type)) {
        case element_type::graph:
            g.flags.reset(graph::option_flags::directed);
            return true;

        case element_type::digraph:
            g.flags.set(graph::option_flags::directed);
            return true;

        default:
            return error<msg_id::unknown_graph_type>(false, type, line);
        }

        irt::unreachable();
    }

    bool parse_graph() noexcept
    {
        if (not check_minimum_tokens(1))
            return error<msg_id::missing_token>(line);

        const auto strict_or_graph = pop_token();
        if (not strict_or_graph.is_string())
            return error<msg_id::missing_strict_or_graph>(false, line);

        const auto s = get_and_free_string(strict_or_graph);

        if (convert_to_element_type(s.to_sv()) == element_type::strict) {
            g.flags.set(graph::option_flags::strict);

            if (not check_minimum_tokens(1))
                return error<msg_id::missing_token>(line);

            const auto graph_type = pop_token();
            if (not parse_graph_type(graph_type))
                return error<msg_id::missing_token>(line);

        } else {
            if (not parse_graph_type(s.to_sv()))
                return error<msg_id::missing_token>(line);
        }

        if (not check_minimum_tokens(1))
            return error<msg_id::missing_token>(line);

        if (next_token_is_string()) {
            const auto m_id = pop_token();
            const auto str  = get_and_free_string(m_id);
            g.main_id       = g.buffer.append(str.to_sv());
        }

        return check_minimum_tokens(1) ? parse_stmt_list() : true;
    }

    class string_to_delete
    {
        strings_type& m_strings;
        str_id        m_id;

    public:
        constexpr string_to_delete(strings_type& strings, str_id id) noexcept
          : m_strings{ strings }
          , m_id{ id }
        {}

        string_to_delete(const string_to_delete&) noexcept            = delete;
        string_to_delete& operator=(const string_to_delete&) noexcept = delete;

        constexpr string_to_delete(string_to_delete&& other) noexcept
          : m_strings(other.m_strings)
          , m_id{ std::exchange(other.m_id, undefined<str_id>()) }
        {}

        constexpr string_to_delete& operator=(string_to_delete&& other) noexcept
        {
            if (this != &other) {
                m_strings = other.m_strings;
                m_id      = std::exchange(other.m_id, undefined<str_id>());
            }

            return *this;
        }

        std::string_view to_sv() const noexcept
        {
            const auto& str = m_strings.get<vector<char>>(m_id);

            return std::string_view(str.data(), str.size());
        };

        constexpr ~string_to_delete() noexcept
        {
            if (is_defined(m_id))
                m_strings.free(m_id);
        }
    };

    string_to_delete get_and_free_string(const token t) noexcept
    {
        irt::debug::ensure(t.is_string());
        irt::debug::ensure(strings.exists(t.str));

        return string_to_delete{ strings, t.str };
    }

public:
    expected<graph> parse() noexcept
    {
        (void)fill_tokens();

        if (parse_graph()) {
            if (g.flags[graph::option_flags::strict] and
                g.remove_duplicated_edges().has_error())
                return make_error(modeling_errc::dot_memory_insufficient);

            return std::move(g);
        }

        return make_error(modeling_errc::dot_format_illegible);
    }

    // https://graphviz.org/doc/info/lang.html
    // https://www.ascii-code.com/ASCII
};

class streambuf_view : public std::streambuf
{
private:
    using ios_base = std::ios_base;

protected:
    pos_type seekoff(off_type                            off,
                     ios_base::seekdir                   dir,
                     [[maybe_unused]] ios_base::openmode which =
                       ios_base::in | ios_base::out) override
    {
        if (dir == ios_base::cur)
            gbump(static_cast<int>(off));
        else if (dir == ios_base::end)
            setg(eback(), egptr() + off, egptr());
        else if (dir == ios_base::beg)
            setg(eback(), eback() + off, egptr());
        return gptr() - eback();
    }

    pos_type seekpos(pos_type sp, ios_base::openmode which) override
    {
        return seekoff(sp - pos_type(off_type(0)), ios_base::beg, which);
    }

public:
    streambuf_view(const char* s, std::size_t count) noexcept
    {
        auto p = const_cast<char*>(s);
        setg(p, p, p + count);
    }

    explicit streambuf_view(std::string_view str) noexcept
      : streambuf_view(str.data(), str.size())
    {}
};

class istring_view_stream
  : private virtual streambuf_view
  , public std::istream
{
public:
    istring_view_stream(const char* str, std::size_t len) noexcept
      : streambuf_view(str, len)
      , std::istream(static_cast<std::streambuf*>(this))
    {}

    explicit istring_view_stream(const std::string_view str) noexcept
      : streambuf_view(str)
      , std::istream(static_cast<std::streambuf*>(this))
    {}
};

expected<graph> parse_dot_buffer(const file_access&      fs,
                                 const component_access& ids,
                                 const std::string_view  buffer,
                                 const registred_path_id from) noexcept
{
    if (buffer.empty())
        return make_error(modeling_errc::dot_buffer_empty);

    istring_view_stream isvs{ buffer.data(), buffer.size() };
    input_stream_buffer sb{ fs, ids, from, isvs };

    return sb.parse();
}

expected<graph> parse_dot_file(const file_access&      fs,
                               const component_access& ids,
                               const path&             p,
                               const registred_path_id from) noexcept
{
    const auto std_path = p.to_std_path();

    if (std::ifstream ifs{ std_path }; ifs) {
        input_stream_buffer sb{ fs, ids, from, ifs };
        return sb.parse();
    }

    return make_error(modeling_errc::dot_file_unreachable);
}

graph::graph(const graph& other) noexcept
  : nodes(other.nodes)
  , edges(other.edges)
  , node_names(other.node_names)
  , node_labels(other.node_labels)
  , node_positions(other.node_positions)
  , node_components(other.node_components)
  , node_areas(other.node_areas)
  , edges_nodes(other.edges_nodes)
  , edges_penwidths(other.edges_penwidths)
  , main_id(other.main_id)
  , flags(other.flags)
{
    for (const auto id : other.nodes) {
        const auto idx   = get_index(id);
        node_names[idx]  = buffer.append(other.node_names[idx]);
        node_labels[idx] = buffer.append(other.node_labels[idx]);
    }

    main_id = buffer.append(other.main_id);
}

graph::graph(graph&& other) noexcept
  : nodes(std::move(other.nodes))
  , edges(std::move(other.edges))
  , node_names(std::move(other.node_names))
  , node_labels(std::move(other.node_labels))
  , node_positions(std::move(other.node_positions))
  , node_components(std::move(other.node_components))
  , node_areas(std::move(other.node_areas))
  , edges_nodes(std::move(other.edges_nodes))
  , edges_penwidths(std::move(other.edges_penwidths))
  , main_id(std::move(other.main_id))
  , buffer(std::move(other.buffer))
  , file(other.file)
  , flags(other.flags)
{}

graph& graph::operator=(const graph& other) noexcept
{
    clear();

    if (not reserve(other.nodes.size(), other.edges.size()))
        return *this;

    nodes           = other.nodes;
    edges           = other.edges;
    node_names      = other.node_names;
    node_labels     = other.node_labels;
    node_positions  = other.node_positions;
    node_components = other.node_components;
    node_areas      = other.node_areas;
    edges_nodes     = other.edges_nodes;
    edges_penwidths = other.edges_penwidths;
    main_id         = other.main_id;
    flags           = other.flags;

    for (const auto id : other.nodes) {
        const auto idx   = get_index(id);
        node_names[idx]  = buffer.append(other.node_names[idx]);
        node_labels[idx] = buffer.append(other.node_labels[idx]);
    }

    main_id = buffer.append(other.main_id);

    return *this;
}

graph& graph::operator=(graph&& other) noexcept
{
    clear();

    nodes           = std::move(other.nodes);
    edges           = std::move(other.edges);
    node_names      = std::move(other.node_names);
    node_labels     = std::move(other.node_labels);
    node_positions  = std::move(other.node_positions);
    node_components = std::move(other.node_components);
    node_areas      = std::move(other.node_areas);
    edges_nodes     = std::move(other.edges_nodes);
    edges_penwidths = std::move(other.edges_penwidths);
    main_id         = std::move(other.main_id);
    buffer          = std::move(other.buffer);
    main_id         = other.main_id;
    flags           = other.flags;

    return *this;
}

expected<void> graph::init_scale_free_graph(double       alpha,
                                            double       beta,
                                            component_id compo_id,
                                            int          n,
                                            philox_64&   rng) noexcept
{
    clear();

    if (const auto r = reserve(n, n * 8); r.has_error())
        return r.error();

    for (auto i = 0; i < n; ++i) {
        const auto id       = nodes.alloc();
        node_names[id]      = std::string_view();
        node_labels[id]     = std::string_view();
        node_positions[id]  = { 0.f, 0.f, 0.f };
        node_components[id] = compo_id;
        node_areas[id]      = 1.f;
    }

    if (const unsigned n = nodes.max_used(); n > 1) {
        std::uniform_int_distribution<unsigned> d(0u, n - 1);

        auto first = nodes.begin();
        bool stop  = false;

        while (not stop) {
            unsigned xv     = d(rng);
            unsigned degree = (xv == 0 ? 0
                                       : unsigned(beta * std::pow(xv, -alpha)));

            while (degree == 0) {
                ++first;
                if (first == nodes.end()) {
                    stop = true;
                    break;
                }

                xv     = d(rng);
                degree = (xv == 0 ? 0 : unsigned(beta * std::pow(xv, -alpha)));
            }

            if (stop)
                break;

            auto second = undefined<graph_node_id>();
            auto cnt    = 0;
            do {
                const auto idx = d(rng);
                second         = nodes.get_from_index(idx);
                ++cnt;

                if (cnt > 10'000)
                    return make_error(modeling_errc::graph_generation_error);

            } while (not is_defined(second) or *first == second or
                     exists_edge(*first, second));
            --degree;

            if (not edges.can_alloc(1)) {
                if (not edges.grow<3, 2>())
                    return make_error(
                      modeling_errc::graph_connection_container_full);

                if (not edges_nodes.resize(edges.capacity()) or
                    not edges_penwidths.resize(edges.capacity()))
                    return make_error(
                      modeling_errc::graph_connection_container_full);
            }

            auto new_edge_id                  = edges.alloc();
            edges_nodes[new_edge_id][0].first = *first;
            edges_nodes[new_edge_id][1].first = second;
            edges_penwidths[new_edge_id]      = 0.f;
        }
    }

    return expected<void>();
}

expected<void> graph::init_small_world_graph(double       probability,
                                             i32          k,
                                             component_id compo_id,
                                             int          n,
                                             philox_64&   rng) noexcept
{
    clear();
    if (const auto r = reserve(n, n * 8); r.has_error())
        return r.error();

    for (auto i = 0; i < n; ++i) {
        const auto id       = nodes.alloc();
        node_names[id]      = std::string_view();
        node_labels[id]     = std::string_view();
        node_positions[id]  = { 0.f, 0.f, 0.f };
        node_components[id] = compo_id;
        node_areas[id]      = 1.f;
    }

    if (const auto n = nodes.max_used(); n > 1) {
        std::uniform_real_distribution<>   dr(0.0, 1.0);
        std::uniform_int_distribution<int> di(0, n - 1);

        int first  = 0;
        int second = 1;
        int source = 0;
        int target = 1;
        int cnt    = 0;

        do {
            target = (target + 1) % n;
            if (target == (source + k / 2 + 1) % n) {
                ++source;
                target = (source + 1) % n;
            }
            first = source;

            double x = dr(rng);
            if (x < probability) {
                auto lower = (source + n - k / 2) % n;
                auto upper = (source + k / 2) % n;
                do {
                    second = di(rng);
                } while (
                  (second >= lower && second <= upper) ||
                  (upper < lower && (second >= lower || second <= upper)));
            } else {
                second = target;
            }

            const auto vertex_first  = nodes.get_from_index(first);
            const auto vertex_second = nodes.get_from_index(second);

            if (not edges.can_alloc(1)) {
                if (not edges.grow<3, 2>())
                    return make_error(
                      modeling_errc::graph_connection_container_full);

                if (not edges_nodes.resize(edges.capacity()) or
                    not edges_penwidths.resize(edges.capacity()))
                    return make_error(
                      modeling_errc::graph_connection_container_full);
            }

            if (vertex_first == vertex_second or
                exists_edge(vertex_first, vertex_second)) {
                ++cnt;

                if (cnt > 10'000)
                    return make_error(modeling_errc::graph_generation_error);

                continue;
            } else {
                cnt = 0;
            }

            const auto new_edge_id            = edges.alloc();
            edges_nodes[new_edge_id][0].first = vertex_first;
            edges_nodes[new_edge_id][1].first = vertex_second;
        } while (source + 1 < n);
    }

    return expected<void>();
}

expected<graph_node_id> graph::alloc_node() noexcept
{
    if (not nodes.can_alloc(1)) {
        if (not nodes.grow<2, 1>())
            return make_error(modeling_errc::graph_children_container_full);

        const auto c = nodes.capacity();

        if (not(node_names.resize(c) and node_labels.resize(c) and
                node_positions.resize(c) and node_components.resize(c) and
                node_areas.resize(c)))
            return make_error(modeling_errc::graph_children_container_full);
    }

    const auto id        = nodes.alloc();
    const auto idx       = get_index(id);
    node_names[idx]      = std::string_view();
    node_labels[idx]     = std::string_view();
    node_positions[idx]  = { 0.f, 0.f, 0.f };
    node_components[idx] = undefined<component_id>();
    node_areas[idx]      = 1.f;

    return id;
}

expected<graph_edge_id> graph::alloc_edge(graph_node_id src,
                                          graph_node_id dst) noexcept
{
    if (not edges.can_alloc(1)) {
        if (not edges.grow<2, 1>())
            return make_error(modeling_errc::graph_connection_container_full);

        if (not edges_nodes.resize(edges.capacity()))
            return make_error(modeling_errc::graph_connection_container_full);

        if (not edges_penwidths.resize(edges.capacity()))
            return make_error(modeling_errc::graph_connection_container_full);
    }

    const auto id             = edges.alloc();
    edges_nodes[id][0].first  = src;
    edges_nodes[id][1].first  = dst;
    edges_nodes[id][0].second = std::string_view();
    edges_nodes[id][1].second = std::string_view();
    edges_penwidths[id]       = 0.f;
    return id;
}

expected<void> graph::remove_duplicated_edges() noexcept
{
    const auto is_directed = flags[option_flags::directed];

    const auto ends = [&](const graph_edge_id id) noexcept {
        const auto src = edges_nodes[id][0].first;
        const auto dst = edges_nodes[id][1].first;

        return (is_directed or src <= dst) ? std::make_pair(src, dst)
                                           : std::make_pair(dst, src);
    };

    vector<graph_edge_id> sorted;
    if (not sorted.reserve(edges.size()))
        return make_error(modeling_errc::dot_memory_insufficient);

    for (const auto id : edges)
        sorted.emplace_back(id);

    std::sort(sorted.begin(), sorted.end(), [&](const auto a, const auto b) {
        const auto ea = ends(a);
        const auto eb = ends(b);
        return ea != eb ? ea < eb : a < b;
    });

    std::size_t kept = 0;
    for (std::size_t i = 1; i < sorted.size(); ++i) {
        if (ends(sorted[kept]) == ends(sorted[i]))
            edges.free(sorted[i]);
        else
            kept = i;
    }

    return success();
}

expected<void> graph::reserve(int n, int e) noexcept
{
    if (not(nodes.reserve(n) and node_names.resize(n) and
            node_labels.resize(n) and
            node_positions.resize(n, std::array<float, 3>{ 0.f, 0.f, 0.f }) and
            node_components.resize(n, undefined<component_id>()) and
            node_areas.resize(n, 1.f)))
        return make_error(modeling_errc::dot_memory_insufficient);

    if (not(edges.reserve(e) and
            edges_nodes.resize(e, std::array<edge, 2>()) and
            edges_penwidths.resize(e)))
        return make_error(modeling_errc::dot_memory_insufficient);

    return success();
}

void graph::clear() noexcept
{
    nodes.clear();
    edges.clear();
    node_names.clear();
    node_labels.clear();
    node_positions.clear();
    node_components.clear();
    node_areas.clear();
    edges_nodes.clear();
    edges_penwidths.clear();
    main_id = std::string_view{};

    buffer.clear();

    flags.reset();
}

irt::table<std::string_view, graph_node_id> graph::make_toc() const noexcept
{
    irt::table<std::string_view, graph_node_id> ret;
    ret.data.reserve(nodes.size());

    for (const auto id : nodes) {
        const auto idx = irt::get_index(id);
        ret.data.emplace_back(node_names[idx], id);
    }

    ret.sort();

    return ret;
}

struct reg_dir_file {
    std::string_view r, d, f;
};

/// A component of the registry @c from is written `dir:file`, relative to the
/// dot file.
static std::optional<reg_dir_file> build_component_string(
  const file_access&         fs,
  const component_file_path& file_path,
  const registred_path_id    from) noexcept
{
    if (const auto* f = fs.file_paths.try_to_get(file_path.file))
        if (const auto* d = fs.dir_paths.try_to_get(f->parent))
            if (const auto* r = fs.registred_paths.try_to_get(d->parent))
                return reg_dir_file{ .r = d->parent == from ? std::string_view{}
                                                            : r->name.sv(),
                                     .d = d->path.sv(),
                                     .f = f->path.sv() };

    return std::nullopt;
}

template<typename OutputIterator>
expected<void> write_dot_stream(const file_access&      fs,
                                const component_access& ids,
                                const graph&            g,
                                const registred_path_id from,
                                OutputIterator          out) noexcept
{
    if (g.flags[graph::option_flags::strict])
        out = fmt::format_to(out, "strict ");

    if (g.flags[graph::option_flags::directed])
        out = fmt::format_to(out, "digraph {} {{\n", g.main_id);
    else
        out = fmt::format_to(out, "graph {} {{\n", g.main_id);

    for (const auto id : g.nodes) {
        const auto idx = get_index(id);

        out = fmt::format_to(out, "  {} [area={}", g.node_names[idx],
                             g.node_areas[idx]);

        if (g.node_positions[idx][2] != 0.f) {
            out = fmt::format_to(
              out, ", pos=\"{},{},{}!\"", g.node_positions[idx][0],
              g.node_positions[idx][1], g.node_positions[idx][2]);
        } else {
            out = fmt::format_to(out, ", pos=\"{},{}!\"",
                                 g.node_positions[idx][0],
                                 g.node_positions[idx][1]);
        }

        if (not g.node_labels[idx].empty())
            out = fmt::format_to(out, ", label=\"{}\"", g.node_labels[idx]);

        const auto compo_id = g.node_components[idx];
        if (ids.exists(compo_id)) {
            const auto& fp    = ids.component_file_paths[compo_id];
            const auto  compo = build_component_string(fs, fp, from);

            if (compo.has_value() and compo->r.empty()) {
                out = fmt::format_to(out, ", component=\"{}:{}\"];\n", compo->d,
                                     compo->f);
            } else if (compo.has_value()) {
                out = fmt::format_to(out, ", component=\"{}:{}:{}\"];\n",
                                     compo->r, compo->d, compo->f);
            } else {
                out = fmt::format_to(out, "];\n");
            }
        } else {
            out = fmt::format_to(out, "];\n");
        }
    }

    const auto edge_type = g.flags[graph::option_flags::directed] ? "->" : "--";

    for (const auto id : g.edges) {
        const auto idx = get_index(id);

        if (g.nodes.exists(g.edges_nodes[idx][0].first) and
            g.nodes.exists(g.edges_nodes[idx][1].first)) {
            const auto src = get_index(g.edges_nodes[idx][0].first);
            const auto dst = get_index(g.edges_nodes[idx][1].first);

            out = fmt::format_to(out, "  {} {} {};\n", g.node_names[src],
                                 edge_type, g.node_names[dst]);
        }
    }

    out = fmt::format_to(out, "}}");

    return expected<void>();
}

expected<void> write_dot_file(const file_access&      fs,
                              const component_access& ids,
                              const graph&            graph,
                              const path&             path,
                              const registred_path_id from) noexcept
{
    const auto std_path = path.to_std_path();

    if (std::ofstream ofs(std_path); ofs) {
        return write_dot_stream(fs, ids, graph, from,
                                std::ostream_iterator<char>(ofs));
    } else {
        return make_error(modeling_errc::dot_file_unreachable);
    }
}

expected<vector<char>> write_dot_buffer(const file_access&      fs,
                                        const component_access& ids,
                                        const graph&            graph,
                                        const registred_path_id from) noexcept
{
    vector<char> buffer(4096, reserve_tag);
    if (buffer.capacity() < 4096)
        return make_error(modeling_errc::dot_memory_insufficient);

    if (auto ret = write_dot_stream(fs, ids, graph, from,
                                    std::back_insert_iterator(buffer));
        ret.has_value())
        return buffer;
    else
        return ret.error();
}

} // namespace irt
