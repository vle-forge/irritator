// Copyright (c) 2024 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#ifndef ORG_VLEPROJECT_IRRITATOR_2024_SRC_DOT_PARSER
#define ORG_VLEPROJECT_IRRITATOR_2024_SRC_DOT_PARSER

#include <irritator/modeling.hpp>

namespace irt {

/**
 * Read a dot graph. A node component without registry, `dir:file` or `file`,
 * is searched first in the registry @c from, the one of the dot file.
 */
expected<graph> parse_dot_buffer(
  const file_access&      fs,
  const component_access& ids,
  const std::string_view  buffer,
  const registred_path_id from = undefined<registred_path_id>()) noexcept;

/// Read a dot graph file, see @c parse_dot_buffer.
expected<graph> parse_dot_file(
  const file_access&      fs,
  const component_access& ids,
  const path&             p,
  const registred_path_id from = undefined<registred_path_id>()) noexcept;

/**
 * @brief Write the @a graph into a text based file.
 * @param mod Use to get the file and directory for all component.
 * @param graph dot-graph to write.
 * @param from The registry of the dot file: its components are written
 * `dir:file`, without registry.
 * @return @a vector<char> or error_code if error.
 */
expected<void> write_dot_file(
  const file_access&      fs,
  const component_access& ids,
  const graph&            graph,
  const path&             path,
  const registred_path_id from = undefined<registred_path_id>()) noexcept;

/**
 * @brief Write the @a graph into a text based vector.
 * @param mod Use to get the file and directory for all component.
 * @param graph dot-graph to write.
 * @param from See @c write_dot_file.
 * @return @a vector<char> or error_code if error.
 */
expected<vector<char>> write_dot_buffer(
  const file_access&      fs,
  const component_access& ids,
  const graph&            graph,
  const registred_path_id from = undefined<registred_path_id>()) noexcept;

} // irt

#endif
