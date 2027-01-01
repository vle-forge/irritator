// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#ifndef ORG_VLEPROJECT_IRRITATOR_APP_WEB_HPP
#define ORG_VLEPROJECT_IRRITATOR_APP_WEB_HPP

#if defined(__EMSCRIPTEN__)

#include <irritator/modeling.hpp>

namespace irt {
class application;
}

namespace irt::web {

/// To call after the save of a file. The browser stores it, or downloads it if
/// it does not keep the files of this page. Any thread.
void file_saved(application& app, file_path_id id) noexcept;

/// Gives a zip of the files of the user to the browser. Main thread only.
void download_user_files() noexcept;

/// Asks files to the user, then adds them to the modeling. Main thread only.
void import_files() noexcept;

} // namespace irt::web

#endif

#endif
