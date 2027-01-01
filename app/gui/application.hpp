// Copyright (c) 2020 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#ifndef ORG_VLEPROJECT_IRRITATOR_APP_APPLICATION_2021
#define ORG_VLEPROJECT_IRRITATOR_APP_APPLICATION_2021

#include <irritator/core.hpp>
#include <irritator/file.hpp>
#include <irritator/global.hpp>
#include <irritator/helpers.hpp>
#include <irritator/modeling.hpp>
#include <irritator/simulation-player.hpp>
#include <irritator/thread.hpp>

#include <filesystem>
#include <initializer_list>

#include "component-io-editor.hpp"
#include "component-list.hpp"
#include "dialog.hpp"
#include "graph/random-graph.hpp"
#include "grid/grid-layout.hpp"

#define IMGUI_DEFINE_MATH_OPERATORS
#include "implot.h"
#include "node-editor.hpp"
#include "projection-3d.hpp"
#include <imgui.h>

namespace irt {

class application;
class component_editor;
class project_editor;

enum class notification_id : u32;
enum class plot_copy_id : u32;

enum class simulation_task_id : u64;
enum class gui_task_id : u64;

enum class grid_editor_data_id : u32;
enum class graph_editor_data_id : u32;
enum class generic_editor_data_id : u32;
enum class hsm_editor_data_id : u32;
enum class simulation_editor_data_id : u32;

enum class graph_editor_id : u32;
enum class text_file_viewer_id : u32;

enum class task_status : u8 { not_started, started, finished };

enum class simulation_plot_type : u8 { none, plotlines, plotscatters };

/**
 * @brief  Display ComboBox to select a file from a directory.
 *
 * If the @a dir_id identifier is undefined, the function does not display
 * combobox. Only not `.irt` or `.txt` extension file can be selected with this
 * function.
 *
 * @c fs To perform access to the file system.
 * @c dir_id The directory path to search a file.
 * @c file_id The current file selected.
 * @c types The extensions of the files proposed.
 *
 * @return @a undefined<file_id>() if the @a dir_id is undefined or if the user
 * select nothing otherwise return a valid @a file_path_id.
 */
auto show_data_file_input(const file_access&               fs,
                          const dir_path_id                dir_id,
                          const file_path_id               file_id,
                          std::initializer_list<file_type> types = {
                            file_type::data_file }) noexcept -> file_path_id;

/** Display combobox and input real, input integer for each type of random
 * distribution. The @c random_source @c src is updated according to user
 * selection.
 * @return True if the user change the distribution type or the parameters.
 */
bool show_random_distribution_input(distribution_type& type,
                                    std::span<real, 2> reals,
                                    std::span<i32, 2>  ints) noexcept;

/** Display combobox and input real, input integer for each type of random
 * distribution. The @c random_source @c src is updated according to user
 * selection.
 * @return True if the user change the distribution type or the parameters.
 */
bool show_random_distribution_input(random_source& src) noexcept;

/** Display combobox and input real, input integer for each type of random
 * distribution. The @c random_source @c src is updated according to user
 * selection.
 * @return True if the user change the distribution type or the parameters.
 */
bool show_random_distribution_input(random_factor& src) noexcept;

/** Display combobox and input real, input integer for each type of random
 * distribution. The @c random_source @c src is updated according to user
 * selection.
 * @return True if the user change the distribution type or the parameters.
 */
bool show_random_distribution_input(
  external_source_definition::random_source& src) noexcept;

/** @brief Get the color of the component in the @a float[4] format.
 * If the @a component identifier @a id is undefined this function returns the
 * @a default_component_color.
 *
 * @param mod To access components array.
 * @param id The ID to test and get.
 * @return A copy: the colors may be reallocated by a writer.
 */
auto get_component_color(const application& app, const component_id id) noexcept
  -> color;

/** @brief Get the color of the component in the @a ImU32 format.
 * If the @a component identifier @a id is undefined this function returns the
 * @a default_component_color.
 *
 * @param mod To access components array.
 * @param id The ID to test and get.
 * @return A undefined integer ImU32.
 */
auto get_component_u32color(const application& app,
                            const component_id id) noexcept -> ImU32;

/// The placeholder of a window while a writer holds the modeling.

/// The color of the last component asked: the nodes of a large graph drawn in
/// a frame share a few components, and each lookup reads two shared buffers.
struct component_color_cache {
    component_id id    = undefined<component_id>();
    ImU32        color = 0;

    ImU32 get(const application& app, const component_id c) noexcept
    {
        if (c != id or color == 0) {
            id    = c;
            color = get_component_u32color(app, c);
        }

        return color;
    }
};

/// Get access to the font icons ttf
std::pair<const void*, int> get_font_icons() noexcept;

enum class file_path_selector_option : u8 {
    none,
    force_dot_extension,
    force_irt_extension
};

/** Display two combox, one per line. The first to select the source type,
 * second to select the source identifier. */
void show_combobox_external_sources(external_source_definition&     srcs,
                                    external_source_definition::id& elem_id,
                                    const char* name = "source") noexcept;

//! @brief Show notification into a classical window in botton.
//!
//! @details It uses the same @c notification structure and copy it into a
//!  large ring-buffer of strings.
class window_logger
{
public:
    constexpr static inline const char* name = "Log";

    window_logger() noexcept = default;

    void show() noexcept;

    bool is_open = true;

private:
    u32 max_history_size = 256u;
    u32 max_loop_number  = 60u;

    u32 loop_number = 0u;

    ImGuiTextFilter filter;

    /// Indexed by the log category: errors, warnings, infos and debugs.
    std::array<bool, 4> visible_categories = { true, true, true, true };
    std::array<u32, 4>  categories_count   = {};

    bool clear_expected   = false;
    bool copy_expected    = false;
    bool auto_scroll      = true;
    bool scroll_to_bottom = false;
};

/// The ImPlot getter (@c PlotLineG for instance) of a span of
/// @c resampled_sample: the dates are not always stored as double.
inline ImPlotPoint resampled_sample_point(int idx, void* data) noexcept
{
    const auto& s = static_cast<const resampled_sample*>(data)[idx];

    return ImPlotPoint(time_domain::to_real(s.t), s.value);
}

/// The @c user_data of @c resampled_sample_point().
inline void* resampled_sample_data(
  const std::span<const resampled_sample> samples) noexcept
{
    return const_cast<resampled_sample*>(samples.data());
}

class plot_observation_widget
{
public:
    plot_observation_widget() noexcept = default;

    /** Display the observer data using an ImPlot::PlotLineG or
     * ImPlot::PlotScatterG for continuous data or ImPlot::PlotStairsG or
     * ImPlot::PlotBarG for discrete data.
     *
     * @attention Use this function after the call to ImPlot::BeginPlot() and
     * before the call to ImPlot::EndPlot().
     */
    void show_plot_line(std::span<const resampled_sample> points,
                        const plot_type_options           options,
                        const char*                       name) noexcept;
};

enum class window_status : u8 {
    keep_open,    /**< Nothing to do. */
    request_close /**< The window must be closed by the called. */
};

class text_file_viewer
{
public:
    text_file_viewer() noexcept = default;

    /** Display the content of a text file into a ImGui::BeginChild() /
     * ImGui::EndChild() widget. */
    window_status show(application& app, const char* title) noexcept;

    /** The content is read from the file system using the @c fs file access and
     * the @c file_id identifier.
     *
     * @param fs The file access to read the file content.
     * @param file_id The identifier of the file to read.
     */
    void update(application& app, const file_path_id file_id) noexcept;

    file_path_id file() const noexcept { return file_id; }

private:
    file_path_id file_id = undefined<file_path_id>();

    vector<char> content;

    bool is_dock_init = false;
};

/// Use to display a grid_observation_system into ImGui widget. An instance of
/// this class is available in @c application::simulation_editor::grid_obs.
struct grid_observation_widget {

    /// Display the @c grid_observation_system into ImPlot::PlotHeatmap plot.
    void show(grid_observer& grid,
              const project& pj,
              const ImVec2&  size) noexcept;
};

/// Display a @c memory_observer, the screen of a CPU, into an
/// ImPlot::PlotHeatmap plot. An instance of this class is available in @c
/// application::memory_obs.
struct memory_observation_widget {
    void show(memory_observer& mem,
              const project&   pj,
              const ImVec2&    size) noexcept;
};

/**
 * @brief The file_selector class display triple-combobox to select a file,
 * create new files or directories.
 */
class file_selector
{
public:
    enum class flag : u8 {
        show_save_button,
        show_load_button,
        show_cancel_button
    };

    file_selector() noexcept = default;

    file_selector(const file_access::full_file_access_result& fs) noexcept
      : reg_id_{ fs.reg_id }
      , dir_id_{ fs.dir_id }
      , file_id_{ fs.file_id }
    {}

    using flags = bitflags<flag>;

    constexpr static inline flags empty_option = flags{};

    struct combo_box_result {
        file_path_id
          file_id = undefined<file_path_id>(); //!< The file selected by the
                                               //!< user. If undefined, the user
                                               //!< select nothing or cancel.
        int close = false; //!< @c true if user click on save or close.
        int save  = false; //!< @c true if user click on save.
    };

    combo_box_result combobox(application&       app,
                              const file_access& fs,
                              const file_type    type,
                              const flags = empty_option) noexcept;

    combo_box_result combobox_ro(const file_access& fs,
                                 const file_type    type,
                                 const flags = empty_option) noexcept;

private:
    std::atomic<dir_path_id>  new_dir_;
    std::atomic<file_path_id> new_file_;

    registred_path_id reg_id_  = undefined<registred_path_id>();
    dir_path_id       dir_id_  = undefined<dir_path_id>();
    file_path_id      file_id_ = undefined<file_path_id>();

    void combobox_reg(const file_access& fs) noexcept;
    void combobox_dir(application& app, const file_access& fs) noexcept;
    void combobox_dir_ro(const file_access& fs) noexcept;
    void combobox_file(application&       app,
                       const file_access& fs,
                       const file_type    type) noexcept;
    void combobox_file_ro(const file_access& fs, const file_type type) noexcept;
};

struct plot_copy {
    small_string<16u>        name;
    vector<resampled_sample> linear_outputs;
    simulation_plot_type     plot_type = simulation_plot_type::none;
};

struct plot_copy_widget {
    /** Display a @c plot_copy using @c ImPlot::PlogLineG or @c
     * ImPlot::PlotScatterG but without @c ImPlot::BeginPlot and @c
     * ImPlot::EndPlot */
    void show_plot_line(const plot_copy& id) noexcept;
};

class output_editor
{
public:
    constexpr static inline const char* name = "Output";

    output_editor() noexcept;
    ~output_editor() noexcept;

    void show() noexcept;

    bool is_open = false;

    void add_project(const project_id id) noexcept;
    void remove_project(const project_id id) noexcept;

private:
    void display_project(const project_id pj) noexcept;
    void display_plot(const project_id pj) noexcept;
    void force_display(const project_id, const bool display_or_not) noexcept;
    void force_display(const project_id,
                       const tree_node_id,
                       const bool display_or_not) noexcept;

    ImPlotContext* m_ctx = nullptr;

    std::filesystem::path m_file;

    plot_copy_id              m_copy_id = undefined<plot_copy_id>();
    project_id                m_pj_id   = undefined<project_id>();
    variable_observer_id      m_vobs_id = undefined<variable_observer_id>();
    variable_observer::sub_id m_sub_id = undefined<variable_observer::sub_id>();

    vector<bool> m_display_selected_project; //!< list of projects. @TODO merge
                                             //!< it with app.pjs structure.

    enum class save_option : u8 {
        none,
        copy,
        obs
    } m_need_save = save_option::none;
};

/** Displays the graph component of a simulation, colored by its components
 * or by the values of a @c graph_observer. The 3D positions of the vertices
 * are projected in 2D: dragging the background with the right button rotates
 * the graph.
 */
class graph_editor
{
public:
    enum class show_result_type : u8 {
        none,            //!< No change - No close.
        edited,          //!< Component is changed - Update state.
        request_to_close //!< The window must be closed.
    };

    /** Display the simulation @c tree-node and @c graph-observer into an
     * @c ImGui::Begin window.
     *
     * @return A status if the user close the window, edit the simulation or
     * keep open window.
     */
    show_result_type show(const char*     name,
                          application&    app,
                          project_editor& ed,
                          tree_node&      tn,
                          graph_observer& obs) noexcept;

    /** Display the simulation @c tree_node into a @c ImGui::BeginChild. */
    void show(application& app, project_editor& ed, tree_node& tn) noexcept;

    /** Display the simulation @c tree_node and @c graph_observer into a @c
     * ImGui::BeginChild. */
    void show(application&    app,
              project_editor& ed,
              tree_node&      tn,
              graph_observer& obs) noexcept;

    /** Rebuilds the projected graph at the next display, for example when the
     * user selects another graph component. */
    void request_update() noexcept { m_dirty = true; }

private:
    struct view;

    node_editor::editor m_editor;
    projection_3d       m_proj;

    vector<graph_node_id>       m_nodes;
    vector<u32>                 m_node_indices;
    vector<ImVec2>              m_positions;
    vector<std::pair<u32, u32>> m_edges;

    /// The state of the graph and of the observer at the last build().
    int  m_built_nodes      = 0;
    int  m_built_edges      = 0;
    u32  m_built_generation = 0;
    bool m_built_hidden     = false;

    bool m_dirty     = true;
    bool m_rotating  = false;
    bool m_dock_init = false;

    /// Builds the vertices and edges of @a g; with @a hide_unobserved, only
    /// the nodes with an observer and the edges between them.
    void build(const graph& g, const graph_observer* hide_unobserved) noexcept;

    /// The rotated positions of the vertices, without the rebuild of the
    /// vertices and edges.
    void project(const graph& g) noexcept;

    /** @return true if the user asks to clone the display in a window. */
    bool show_canvas(application&    app,
                     const graph&    g,
                     graph_observer* obs,
                     bool            can_clone) noexcept;

    void clone(application&    app,
               project_editor& ed,
               tree_node&      tn,
               graph_observer& obs) noexcept;
};

class grid_component_editor_data
{
public:
    grid_component_editor_data(const component_id      id,
                               const grid_component_id grid) noexcept;

    bool show(component_editor& ed,
              const component_access&,
              component& compo) noexcept;
    bool show_selected_nodes(component_editor& ed,
                             const component_access&,
                             component& compo) noexcept;

    component_id id() const noexcept { return m_id; }

    ImVec2           distance{ 5.f, 5.f };
    ImVec2           size{ 30.f, 30.f };
    grid_view        view;
    component_id     hovered_component = undefined<component_id>();

    int rows    = 10; ///< The size typed in the Grid menu.
    int columns = 10;

    bool painted = false; ///< A stroke of the paint is not written yet.

    int cell_row = 0; ///< The cell of the context menu.
    int cell_col = 0;

    component_id      selected_id = undefined<component_id>();
    grid_component_id grid_id     = undefined<grid_component_id>();

private:
    component_id m_id = undefined<component_id>();

    void read(application& app, component&) noexcept;
    void write(application& app, component&) noexcept;

    grid_component m_grid;
    u64            m_version = std::numeric_limits<u64>::max();
};

class graph_component_editor_data
{
public:
    graph_component_editor_data(const component_id       id,
                                const graph_component_id graph) noexcept;

    bool show(component_editor& ed,
              const component_access&,
              component& compo) noexcept;
    bool show_selected_nodes(component_editor& ed,
                             const component_access&,
                             component& compo) noexcept;
    void clear_selected_nodes() noexcept;

    /// Frame task: receives the graph built by a task, null if it failed.
    void receive_graph(std::unique_ptr<graph> g) noexcept;

private:
    file_selector file_select;

    struct view;

    vector<graph_node_id> selected_nodes;
    vector<graph_edge_id> selected_edges;

    node_editor::editor   m_editor;
    vector<graph_node_id> m_nodes;
    vector<graph_edge_id> m_edges;
    vector<u32>           m_node_indices;

    /// The positions owned by the view, indexed by the index of the vertices:
    /// the component is read again at each frame.
    vector<ImVec2>        m_positions;
    vector<graph_node_id> m_position_ids;

    /// The view rotates the 3D positions of the vertices: a moved vertex
    /// keeps its depth.
    projection_3d m_proj;
    bool          m_rotating = false;

    ImVec2 distance{ 15.f, 15.f };

    /// A task builds a new graph: one at a time.
    bool generating = false;

    scale_free_param  m_scale;
    small_world_param m_small;

    /// Each generated graph uses its own stream of random numbers.
    u64 m_generated = 0;

    graph_component_id graph_id = undefined<graph_component_id>();
    component_id       m_id     = undefined<component_id>();

    void clear_file_access() noexcept;
    void build_graph(const graph& data) noexcept;

    bool show(application&, component&) noexcept;
    bool show_scale_free_menu(application& app) noexcept;
    bool show_small_world_menu(application& app) noexcept;
    bool show_dot_file_menu(application& app) noexcept;
    bool show_graph(application& app, component& compo, graph& data) noexcept;

private:
    void read(application& app, component&) noexcept;
    void write(application& app, component&) noexcept;

    graph_component m_graph;

    /// The copy of the graph of @c m_graph, written back to the modeling at
    /// each change.
    graph m_g;

    //! A new graph from a dot file or a random generator, to show.
    std::unique_ptr<graph> m_new_graph;

    /// The next write gives the component the graph @c m_g: the graph of its
    /// dot file, or a new graph without file.
    bool m_attach_graph = false;

    u64  m_version       = std::numeric_limits<u64>::max();
    bool m_graph_changed = true;
};

class simulation_component_editor_data
{
public:
    simulation_component_editor_data(const component_id            id,
                                     const simulation_component_id sid,
                                     const simulation_component& sim) noexcept;

    bool show_selected_nodes(component_editor&,
                             const component_access&,
                             component&) noexcept;

    bool show(component_editor&, const component_access&, component&) noexcept;

    /// Frame task: receives the project of the file @a file loaded by a task,
    /// null if it failed. Kept only if the file is still the selected one.
    void receive_project(file_path_id             file,
                         std::unique_ptr<project> pj) noexcept;

    component_id m_id = undefined<component_id>();

private:
    void read(application& app, component&) noexcept;
    void write(application& app, component&) noexcept;

    bool display_objective(project& pj) noexcept;
    bool display_parameter_table(project& pj) noexcept;
    bool display_observation_table(project& pj) noexcept;

    simulation_component m_sim;

    u64 m_version = std::numeric_limits<u64>::max();

    /// The project of the selected file, loaded by a task, to assign.
    std::unique_ptr<project> m_new_project;
};

class hsm_component_editor_data
{
public:
    constexpr static inline const char* name = "HSM Editor";

    constexpr static inline auto
      max_number_of_state = hierarchical_state_machine::max_number_of_state;

    hsm_component_editor_data(const component_id     id,
                              const hsm_component_id hid,
                              const hsm_component&   hsm) noexcept;

    bool show(component_editor& ed,
              const component_access&,
              component& compo) noexcept;
    bool show_selected_nodes(component_editor& ed,
                             const component_access&,
                             component& compo) noexcept;

private:
    using state_id = hierarchical_state_machine::state_id;

    /// A transition drawn as a link: @c type is the output pin of @c from,
    /// the start of the level for its initial state, the if or the else
    /// transition for the other states.
    struct transition_link {
        state_id from = 0;
        state_id to   = 0;
        u8       type = 0;
    };

    /// The editor shows one level of the hierarchy: the initial pseudo state
    /// of the level, the sub states of the level and the targets of their
    /// transitions outside the level.
    enum class node_kind : u8 { initial, state, target };

    struct view_node {
        state_id  id   = 0;
        node_kind kind = node_kind::state;

        bool operator==(const view_node&) const noexcept = default;
    };

    struct graph;

    void build_graph() noexcept;
    u32  node_of(state_id id, node_kind kind) const noexcept;
    void open_level(state_id id) noexcept;
    void show_breadcrumb() noexcept;
    bool show_menu() noexcept;
    bool show_graph(application& app) noexcept;
    bool show_panel(component&) noexcept;
    bool valid() noexcept;

    /// A run of the machine alone, step by step, in the test tab. It follows
    /// the @c hsm_wrapper: a step is a message on an input port or the
    /// expiration of the next timer.
    struct test {
        hierarchical_state_machine::execution     exec;
        small_ring_buffer<small_string<127>, 128> log;
        std::array<real, 4>                       inputs  = { 1, 1, 1, 1 };
        time                                      t       = time_domain::zero;
        bool                                      running = false;
    };

    void show_test() noexcept;
    void restart_test() noexcept;
    void stop_test() noexcept;

    /// Sends a message on the input port @c port or, if @c port is empty,
    /// wakes up the next timer.
    void step_test(std::optional<int> port) noexcept;
    void log_test_step(std::string_view event, const status& ret) noexcept;

    void read(application& app, component&) noexcept;
    void write(application& app, component&) noexcept;

    node_editor::editor m_editor;

    vector<view_node>       m_nodes;
    vector<transition_link> m_links;

    /// The positions owned by the view, the component being read again at
    /// each frame. A NaN marks a position to read from @c m_hsm.
    std::array<ImVec2, max_number_of_state> m_positions;

    /// The positions of the initial pseudo state and of the target nodes of
    /// the current level: not saved, they are placed when the level opens.
    ImVec2                                  m_initial_position;
    std::array<ImVec2, max_number_of_state> m_target_positions;

    /// The super state whose sub states are shown, the top state at first.
    state_id m_level = 0;

    test m_test;

    /** An editable @c hsm_component. */
    hsm_component m_hsm;
    u64           m_version = std::numeric_limits<u64>::max();

    std::array<bool, max_number_of_state> m_enabled;

    enum {
        display_action_label,
        display_condition_label,
    };

    std::bitset<2> m_options;

private:
    component_id     m_id     = undefined<component_id>();
    hsm_component_id m_hsm_id = undefined<hsm_component_id>();
};

class generic_component_editor_data
{
public:
    generic_component_editor_data(const component_id         id,
                                  const component&           compo,
                                  const generic_component_id gid,
                                  const generic_component&   gen) noexcept;

    bool show(component_editor& ed,
              const component_access&,
              component& compo) noexcept;
    bool show_selected_nodes(component_editor& ed,
                             const component_access&,
                             component& compo) noexcept;

    /// A node of the graph: an input or an output port of the component, or
    /// one of its children.
    struct node {
        enum class kind : u8 { input, output, child };

        kind     type  = kind::child;
        child_id child = undefined<child_id>();
        port_id  port  = undefined<port_id>();

        constexpr bool operator==(const node&) const noexcept = default;
    };

    /// A connection between two nodes. @c index is the position of the
    /// connection in its container: @c connections, @c input_connections or
    /// @c output_connections according to @c type.
    struct link {
        enum class kind : u8 { internal, input, output };

        kind type     = kind::internal;
        u32  index    = 0;
        u32  out_node = 0;
        u32  out_port = 0;
        u32  in_node  = 0;
        u32  in_port  = 0;
    };

    /// The positions owned by the view: the component is read again at each
    /// frame and receives them only when the view writes it.
    template<typename Id>
    struct positions {
        vector<Id>     ids;
        vector<ImVec2> values;
    };

    struct graph;

    node_editor::editor editor;

    vector<node> nodes;
    vector<link> links;
    vector<u32>  child_nodes;
    vector<u32>  x_nodes;
    vector<u32>  y_nodes;

    positions<child_id> child_positions;
    positions<port_id>  x_positions;
    positions<port_id>  y_positions;

public:
    enum {
        show_minimap,
        show_input_output,
        first_show_input_output,
        fix_input_output,
        force_update_position,
    };

    vector<child_id> update_position_list;

    std::unique_ptr<component>         m_compo_buffer;
    std::unique_ptr<generic_component> m_generic_buffer;

    std::bitset<6> options;

private:
    void read(application&, component&) noexcept;
    void write(application&, component&) noexcept;

    generic_component m_generic;
    u64               m_version = std::numeric_limits<u64>::max();
    component_id      m_id      = undefined<component_id>();
};

class generic_simulation_editor
{
public:
    /**
     * Build the @c links and @c nodes vectors from the project tree_node.
     *
     * This function lock the @c mutex to perform the computation. Use this
     * function in task.
     *
     * @param app Application to use thread task manager and log.
     * @param tn The tree node to display.
     * @param compo The component of the tree node.
     * @param gen The generic_component in the compo.
     */
    void init(application&             app,
              project_editor&          pj_ed,
              const tree_node&         tn,
              const component&         compo,
              const generic_component& gen) noexcept;

    /**
     * Build the @c links and @c nodes vectors from the entire simulation
     * models.
     *
     * This function lock the @c mutex to perform the computation. Use this
     * function in task.
     *
     *  @param app Application to use thread task manager and log.
     */
    void init(application& app, project_editor& pj_ed) noexcept;

    bool display(application& app, project_editor& pj_ed) noexcept;

    /// The ports and the models of a link, as indices in @c nodes.
    struct link {
        u32 out_node = 0;
        u32 out_port = 0;
        u32 in_node  = 0;
        u32 in_port  = 0;
    };

    struct node {
        model_id mdl = undefined<model_id>();
        name_str name;
    };

private:
    struct graph;

    node_editor::editor editor;

    tree_node_id current = undefined<tree_node_id>();

    vector<link>   links;
    vector<node>   nodes;
    vector<link>   links_2nd;
    vector<node>   nodes_2nd;

    /// The world position of the nodes, indexed by the index of the model in
    /// the simulation: it survives the rebuilds of @c nodes.
    vector<ImVec2> positions;

    /// The world position where the next new model is placed.
    std::optional<ImVec2> new_model_position;

    float grid_layout_x_distance = 240.f;
    float grid_layout_y_distance = 200.f;

    bool show_identifiers      = true;
    bool show_internal_values  = false;
    bool show_parameter_values = false;
    bool can_edit_parameters   = true;

    /// Set by the rebuild tasks: the editor caches refer to the old nodes.
    bool need_reset = false;

    std::atomic<bool> enable_show{ true }; /**< @c false, the display of nodes
                                 and links are disabled. Mainly  use during @c
                                 rebuild or @c init. */
    bool rebuild_wip = false; /**< @ true, a rebuild order is in work in
                                 progress. No other rebuild can occured. */

    /// The edition count of the player when @c nodes were built.
    u64 edit_count = std::numeric_limits<u64>::max();

    void rebuild(const project_editor& pj_ed) noexcept;
    void start_init_task(application&       app,
                         project_editor&    pj_ed,
                         const tree_node_id tn_id) noexcept;
    void place_new_nodes(const project_editor& pj_ed) noexcept;
    int  show_menu(project_editor& pj_ed, const ImVec2 click_pos) noexcept;

    spin_mutex mutex;
};

class flat_simulation_editor
{
public:
    bool display(application& app, project_editor& pj_ed) noexcept;
    void display_status() noexcept;

private:
    struct data_type {
        vector<ImVec2> positions; ///< @c (x,y) per simulation models

        vector<ImVec2> tn_rects;   ///< @c (width,height) per tree-node
        vector<ImVec2> tn_centers; ///< @c (x,y) center position per tree-node
        vector<ImVec2> tn_factors; ///< @c (fx,fy) coefficient to adjust pos
        vector<ImU32>  tn_colors;  ///< @c (color) per tree-node
    };

    /// A model of the simulation, the color of its tree node and what the view
    /// reads at each frame: reading the models of a large simulation at each
    /// frame misses the cache.
    struct node {
        model_id      mdl     = undefined<model_id>();
        ImU32         color   = 0;
        dynamics_type type    = dynamics_type::constant;
        u32           inputs  = 0;
        u32           outputs = 0;
    };

    struct link {
        u32 out_node = 0;
        u32 out_port = 0;
        u32 in_node  = 0;
        u32 in_port  = 0;
    };

    struct graph;

    void compute_rects(application&    app,
                       project_editor& pj_ed,
                       data_type&      d) noexcept;
    void rebuild(application& app, project_editor& pj_ed) noexcept;
    void build_graph(const project_editor& pj_ed, const data_type& d) noexcept;

    /// The layout computed by a task, received by a frame task, used once to
    /// build the graph.
    std::unique_ptr<data_type> m_layout;

    ImVec2 distance{ 15.f, 15.f };      /// distance between two nodes
    ImVec2 tn_distance{ 100.f, 100.f }; /// distance between two tree nodes

    node_editor::editor editor;
    vector<node>        nodes;
    vector<link>        links;

    /// The top-left positions of the nodes, copied from the layout to be
    /// moved in the view.
    vector<ImVec2> positions;

    /// The edition count of the player of the last layout.
    u64 edit_count = std::numeric_limits<u64>::max();

    std::atomic_flag is_ready = ATOMIC_FLAG_INIT;
};

class grid_simulation_editor
{
public:
    /** Restore the variable to the default value. */
    void reset() noexcept;

    bool display(application&      app,
                 project_editor&   ed,
                 tree_node&        tn,
                 grid_component_id grid_id) noexcept;

    grid_component_id current_id = undefined<grid_component_id>();

    grid_view view;
    ImVec2    size{ 30.f, 30.f };
    ImVec2    distance{ 5.f, 5.f };
    int       cell_row = -1; ///< The cell of the context menu.
    int       cell_col = -1;
};

struct hsm_simulation_editor {
    bool show_observations(application&     app,
                           project_editor&  ed,
                           tree_node&       tn,
                           hsm_component_id hsm_id) noexcept;

    hsm_component_id current_id = undefined<hsm_component_id>();
};

class project_external_source_editor
{
public:
    project_external_source_editor() noexcept;

    ~project_external_source_editor() noexcept;

    void show(application& app, project_editor& pj) noexcept;

    struct selection {
        void select(constant_source_id id) noexcept;
        void select(text_file_source_id id) noexcept;
        void select(binary_file_source_id id) noexcept;
        void select(random_source_id id) noexcept;

        bool is(constant_source_id id) const noexcept;
        bool is(text_file_source_id id) const noexcept;
        bool is(binary_file_source_id id) const noexcept;
        bool is(random_source_id id) const noexcept;

        std::optional<source_type> type_sel;
        u64                        id_sel = 0;
    } sel;

    /// Copies the preview of a source into the plot: main thread only.
    void fill_plot(std::span<const double> data) noexcept;

private:
    vector<float> plot;

    ImPlotContext* context          = nullptr;
    bool           show_file_dialog = false;
};

struct player_view {
    u64    step;
    u64    furthest;
    u64    earliest;
    time   t;
    time   begin; ///< limits of the simulation (progress bar)
    time   end;
    time   target;
    i64    lateness_ms;
    i64    work_ms; ///< computation time of the complete run
    u32    resyncs;
    size_t keyframes;
    size_t bytes;
    size_t journal; ///< entries of the journal of the commands
    bool   started;
    bool   finished;
    bool   can_back;
};

/// The curves of the observers of a project, owned by the main thread. The
/// task of the player gives the points (@c consume(), @c rewind()); the main
/// thread takes them once per frame (@c receive()) and reads the curves
/// without lock.
class plot_series final : public observation_sink
{
public:
    /// The outputs go to @c next too (the observation files).
    explicit plot_series(observation_sink& next) noexcept
      : m_next(next)
    {}

    status consume(const observation_batch& batch) noexcept override;
    void   rewind(const simulation& sim) noexcept override;

    /// Main thread: moves the points given by the task to the curves.
    void receive() noexcept;

    /// Main thread: the curve of the observer, empty if unknown.
    std::span<const resampled_sample> get(const observer_id id) const noexcept;

private:
    /// Replaces the points of the curve from @c index by @c count points of
    /// the staged points from @c first.
    struct message {
        observer_id id;
        u64         index;
        u32         first;
        u32         count;
    };

    struct curve {
        observer_id              id = undefined<observer_id>();
        vector<resampled_sample> points;
    };

    observation_sink& m_next;

    std::mutex               m_mutex;
    vector<message>          m_staged;
    vector<resampled_sample> m_staged_points;

    vector<message>          m_received;
    vector<resampled_sample> m_received_points;
    vector<curve>            m_curves; // indexed by get_index(observer_id)
};

class player_controller
{
public:
    /// What the player does now (schedule_player).
    enum class mode : u8 { paused, play, reverse, realtime, complete };

    /// How the user runs the simulation (show_simulation_player).
    enum class kind : u8 {
        debug,    ///< step forward, step back, play, reverse
        realtime, ///< one unit of simulation time lasts @c unit_duration
        complete  ///< to the end, as fast as possible, without history
    };

    /// The player is sequential until @c application gives it the task list
    /// of the project (@c simulation_player::set_task_list()).
    explicit player_controller(project& pj) noexcept
      : player(pj.sim)
      , curves(pj.observation_file_sink())
      , journal(pj)
    {
        player.set_observation_sink(&curves);
        player.set_edition_replay(&journal);
    }

    simulation_player player;
    plot_series       curves;
    realtime_pacer    pacer;

    /// The commands applied by the task: the player does them again when it
    /// replays the steps. Only the task and the main thread between two tasks
    /// use it.
    command_journal journal;

    u32 resyncs = 0;

    std::atomic_flag busy; ///< raised by the main thread, lowered by the task

    mode   current = mode::paused; ///< main thread only
    kind   view    = kind::debug;  ///< main thread only
    status result;                 ///< write by task before busy.clear()

    /// millseconds per unit time of simulation
    std::chrono::milliseconds unit_duration{ 1000 };

    /// task budget of the real time mode
    std::chrono::milliseconds task_duration{ 16 };

    /// task budget of the complete mode: long, because the GUI gives the
    /// next task only at the next frame (the idle time between two tasks is
    /// one frame), and the pause button answers in one task at most.
    std::chrono::milliseconds complete_budget{ 200 };

    /// over need resynchronisation
    std::chrono::milliseconds max_lateness{ 1000 };

    /// time given to the simulation by frame.
    std::chrono::milliseconds frame_budget{ 8 };

    u64 target          = 0;
    u64 steps_per_frame = { 1 }; ///< speed of "play" and "play backward".

    /// Computation time of the complete run: write by the task before
    /// busy.clear(), read by the task only (the GUI reads fresh.work_ms).
    std::chrono::nanoseconds work{};

    player_view fresh{}; ///< write by the task before @c busy.clear()
    player_view shown{}; ///< main thread copy, displayed during busy

    bool dragging   = false;
    bool has_result = false;
    bool pace_reset = true;  ///< rebase clock to the next task (start, resume).
    bool need_start = false; ///< the next complete task (re)starts the player.
    bool need_rebuild = false; ///< build the simulation again, then start.
    bool need_replay  = false; ///< the rebuild keeps the journal: a replay.
    bool need_load_journal = false; ///< the rebuild reads the journal file.
    bool need_save_journal = false; ///< written between two tasks.
    bool need_refresh      = false; ///< a task without work updates the view.

    /// A parameter changed since the build: the keyframes hold the old
    /// values, a rewind to the beginning builds the simulation again.
    bool parameters_changed = false;

    /// Written by the main thread, applied by the task between two steps.
    command_queue commands;

    /// Held by the main thread during a frame, see @c simulation_readable().
    std::shared_lock<std::shared_mutex> frame_lock;

    /// False during a frame where a rewind rebuilds the simulation: the views
    /// must not read it.
    bool simulation_readable() const noexcept { return frame_lock.owns_lock(); }
};

class project_editor
{
public:
    enum class show_result_t {
        success,          /**< Nothing to do. */
        request_to_close, /**< The window must be closed by the called. */
    };

    project_editor(const modeling&        mod,
                   const std::string_view default_name,
                   project&&              project_) noexcept;

    ~project_editor() noexcept;

    /// The titles show the name and a star if the project is not saved. Their
    /// identifiers come from @a id: two projects can have the same name, and a
    /// window keeps its place when its project is renamed.
    void update_titles(const project_id id) noexcept;

    /** Display the project window in a @c ImGui::Begin/End window.
     *
     * @return project_editor next status enumeration: keep the window open or
     * try to close it. */
    show_result_t show(application& app) noexcept;

    /** Add simulation task iff necessary. */
    void schedule_player(application& app) noexcept;

    /** Display the settings and simulation hierarchy in a @c
     * ImGui::BeginTabBar/End widget. */
    void show_settings_and_hierarchy(application& app) noexcept;

    void show_observations_window_content(application& app) noexcept;

    /// Writes the project file in a task.
    /// @return false if a save is in progress.
    bool save(application& app) noexcept;

    /// Closes the window, or first asks the user if the project is modified.
    void request_close(application& app) noexcept;

    /// Call it outside of any window, even if the one of the project is hidden.
    void show_close_modal(application& app) noexcept;

    /// True if a change made by the user since the last save is stored in the
    /// project file. It does not store the sources nor the observation
    /// directory.
    bool modified = false;

    /// True if the player runs or if its task works: the observers must stay
    /// as they are.
    bool is_running() const noexcept;

    /// True if the user can edit the simulation: the edits go through the
    /// commands of @c sim_player, applied between two steps.
    bool can_edit() const noexcept;

    bool is_dock_init = false;

    std::chrono::milliseconds one_simulation_time_duration{ 1000 };

    ImPlotContext* output_context = nullptr;

    /** Number of column in the tree node observation. */
    using tree_node_observation_t = clamped_value<int, 1, 100>;
    tree_node_observation_t tree_node_observation{ 1 };
    float                   tree_node_observation_height = 300.f;

    /// The observations of the selected component in their own window: they
    /// stay visible while the simulation is edited in the other tabs.
    bool             show_observations_window = false;
    small_string<96> observations_title;

    project pj;

    //! Select a @c tree_node node in the modeling tree node. The existence of
    //! the underlying component is tested before assignment.
    void select(application& app, tree_node_id id) noexcept;

    tree_node_id m_selected_tree_node = undefined<tree_node_id>();

    player_controller sim_player;

    /// The value typed by the user for the "send value" of a constant.
    real constant_value_to_send = 0.0;

    /** A local @c graph_editor to display the simulation graph component editor
     * (without observation). */
    graph_editor graph_ed;

    flat_simulation_editor    flat_sim;
    generic_simulation_editor generic_sim;

    /// Adds a GUI task that uses the views of the project: the destructor waits
    /// for its end.
    template<typename Fn>
        requires(std::is_invocable_v<Fn>)
    void add_view_task(application& app, Fn&& fn) const noexcept;

    mutable std::atomic<u32> view_tasks{ 0 };

    struct visualisation_editor {
        graph_editor_id   graph_ed_id  = undefined<graph_editor_id>();
        tree_node_id      tn_id        = undefined<tree_node_id>();
        graph_observer_id graph_obs_id = undefined<graph_observer_id>();
    };

    data_array<graph_editor, graph_editor_id> graph_eds;
    vector<visualisation_editor>              visualisation_eds;

    /// Gives a view to the graph observer @a obs_id if it has none.
    /// @return false if no view can be allocated.
    bool add_visualisation_editor(tree_node_id      tn_id,
                                  graph_observer_id obs_id) noexcept;

    small_string<64> title;

    enum class close_status : u8 {
        none,
        ask,       ///< Opens the modal at the next frame.
        after_save ///< Closes if the save succeeds.
    };

    close_status close_state = close_status::none;

    /// The user chooses a new observation directory.
    bool choose_observation_dir = false;

    /// Rebuilt at each frame, kept to reuse their memory.
    vector<int>   observable_rows;
    vector<float> parameter_heights;

    /// From the start of the save to the frame that receives its result.
    std::atomic_flag save_in_progress;
    file_selector    file_select;

    /// A new observation directory is registered by a posted write, too large
    /// to carry its path and name: it reads them here and gives back the new
    /// directory in @c new_observation_dir.
    registred_path_str observation_dir_path;
    name_str           observation_dir_name;
    registred_path_id  new_observation_dir = undefined<registred_path_id>();
};

inline bool project_editor::is_running() const noexcept
{
    return sim_player.current != player_controller::mode::paused or
           sim_player.busy.test(std::memory_order_acquire);
}

inline bool project_editor::can_edit() const noexcept
{
    return sim_player.shown.started and not sim_player.shown.finished;
}

class component_editor
{
public:
    constexpr static inline const char* name    = "Component editor";
    constexpr static inline unsigned    max_tab = 32;

    enum class show_result_t {
        success,          ///< Nothing to do.
        request_to_close, ///< The window must be closed by the called.
    };

    component_editor() noexcept;

    /// Draw openend component into ImGui windows
    void display() noexcept;

    void request_to_open(const component_id id) noexcept;

    /// Creates a component of this type and opens it.
    void add_component(const component_type type) noexcept;

    bool is_component_open(const component_id id) const noexcept;

    enum class tab_id : u32;

    struct tab {
        tab(const component_id&                         compo_id,
            const component_type                        compo_type,
            const file_access::full_file_access_result& fs) noexcept
          : id{ compo_id }
          , type{ compo_type }
          , file_select{ fs }
        {}

        component_id        id;
        component_type      type;
        component           compo;
        component_file_path file;
        description_str     desc;

        file_selector file_select;

        component_io_editor io;

        u64 version = std::numeric_limits<u64>::max();

        union {
            grid_editor_data_id       grid;
            graph_editor_data_id      graph;
            generic_editor_data_id    generic;
            hsm_editor_data_id        hsm;
            simulation_editor_data_id sim;
        } data;

        bool is_dock_init = false;
    };

    /// List of component and tabulation opened in the @a ImGui::BeginTabBar.
    data_array<tab, tab_id> tabs;

    show_result_t display_tab_content(tab& t) noexcept;

    /// Frees the tab and the data of its editor.
    void free_tab(tab& t) noexcept;
};

/// The components, the projects and the other files of the registred paths,
/// then what is not saved.
class library_window
{
public:
    constexpr static inline const char* name = "Library";

    void show() noexcept;

    bool is_open = true;

private:
    library_list     m_list;
    small_string<64> m_filter;

    static_assert(std::size(file_type_names) <= bitflags<file_type>::max_bits);

    /// The kinds of files shown in the tab of all the files.
    bitflags<file_type> m_kinds = bitflags<file_type>(file_type::component_file,
                                                      file_type::project_file,
                                                      file_type::txt_file,
                                                      file_type::data_file,
                                                      file_type::dot_file,
                                                      file_type::binary_file,
                                                      file_type::real_file,
                                                      file_type::irb_file);

    /// What the user is asked to confirm the deletion of.
    struct deletion {
        component_id compo_id = undefined<component_id>();
        file_path_id file_id  = undefined<file_path_id>();
        bool         request  = false;
    } m_to_delete;

    /// Why the file or the component of the opened menu can not be deleted.
    /// Computed when the menu opens: it browses all the projects.
    small_string<96> m_obstacle;

    void show_delete_item(const component_access&,
                          const library_entry&) noexcept;

    bool is_shown(const library_entry&       e,
                  const bitflags<file_type>& kinds) const noexcept;

    void show_menu() noexcept;
    void show_delete_modal() noexcept;
    void show_tree(const file_access&,
                   const component_access&,
                   const bitflags<file_type>& kinds) noexcept;
    void show_directory(const component_access&,
                        const dir_path_id,
                        const dir_path&,
                        const bitflags<file_type>& kinds) noexcept;
    void show_not_saved(const file_access&,
                        const component_access&,
                        const bitflags<file_type>& kinds) noexcept;

    void show_entry(const component_access&, const library_entry&) noexcept;
    void show_component(const component_access&, const library_entry&) noexcept;
    void show_component_menu(const component_access&,
                             const library_entry&) noexcept;
    void show_project(const component_access&, const library_entry&) noexcept;
    void show_file(const component_access&, const library_entry&) noexcept;
};

class settings_window
{
public:
    constexpr static inline const char* name = "Settings";

    settings_window() noexcept = default;

    void show() noexcept;
    void apply_style(const int theme) noexcept;

    bool is_open = false;

    /** Stores the clock when settings are changed. If after five second user
     * does not change anything, a save settings task is launch. */
    std::chrono::time_point<std::chrono::steady_clock> last_change;

    bool timer_started = false;

private:
    recorded_path_id new_dir_id     = undefined<recorded_path_id>();
    bool             choose_new_dir = false;
    bool             need_restart   = false;
};

struct task_window {
    constexpr static inline const char* name = "Tasks";

    task_window() noexcept = default;

    void show() noexcept;
    void show_widgets() noexcept;

    /// The counters of a list or a worker, sampled every second to compute
    /// the number of tasks per second and the load.
    struct sample {
        u64   tasks   = 0;   //!< Completed tasks at the last sample.
        u64   time_ms = 0;   //!< Execution time at the last sample.
        float rate    = 0.f; //!< Tasks per second during the last period.
        float load    = 0.f; //!< Part of the last period spent in tasks.
    };

    vector<sample> lists;   //!< The ordered then the unordered lists.
    vector<sample> workers; //!< The ordered then the unordered workers.

    std::chrono::steady_clock::time_point last_sample;

    bool is_open = false;
};

struct memory_window {
    constexpr static inline const char* name = "Memory usage";

    memory_window() noexcept = default;

    void show() noexcept;

    bool is_open = false;
};

/// What the caller of a @c component_selector accepts.
struct component_selector_options {
    /// The accepted types, a bit by @c component_type.
    u8 types = all_types;

    /// The component being edited: the components that contain it are
    /// grayed, they would make an infinite tree.
    component_id parent = undefined<component_id>();

    /// Shows an entry to choose no component.
    bool allow_none = true;

    static constexpr u8 all_types = 0b111110;

    static constexpr component_selector_options only(
      const component_type t) noexcept
    {
        return component_selector_options{ .types = static_cast<u8>(
                                             1u << ordinal(t)) };
    }

    constexpr component_selector_options& without(
      const component_type t) noexcept
    {
        types = static_cast<u8>(types & ~(1u << ordinal(t)));
        return *this;
    }

    constexpr component_selector_options& inside(const component_id p) noexcept
    {
        parent = p;
        return *this;
    }

    constexpr bool accepts(const component_type t) const noexcept
    {
        return (types >> ordinal(t)) & 1u;
    }
};

/**
 * Chooses a component in a combo or a menu: a search field, the components
 * sorted by name with their place and type, saved or not. The list follows
 * the modeling by itself.
 */
class component_selector
{
public:
    component_selector() noexcept = default;

    struct result_t {
        component_id id;
        bool         is_done;

        operator bool() const noexcept { return is_done; }
    };

    using options = component_selector_options;

    result_t combobox(const char*        label,
                      const component_id current,
                      const options&     opts = {}) const noexcept;

    /// The same list in a menu, without the entry to choose no component.
    result_t menu(const char* label, const options& opts = {}) const noexcept;

private:
    std::optional<component_id> show_list(const component_id current,
                                          const options&     opts,
                                          const bool in_menu) const noexcept;

    mutable component_list   m_list;
    mutable small_string<64> m_filter;
};

/**
 * Chooses the model an observer reads in each cell of a grid or node of a
 * graph: a component among the children of the observed tree node, then a
 * model in the tree of its first child.
 */
class component_model_selector
{
public:
    struct access {
        tree_node_id parent_id = undefined<tree_node_id>();
        component_id compo_id  = undefined<component_id>();
        tree_node_id tn_id     = undefined<tree_node_id>();
        model_id     mdl_id    = undefined<model_id>();
    };

    component_model_selector() noexcept = default;

    /// Starts a choice among the children of @a parent, from the previous
    /// choice which is kept if it is still valid.
    void update(const project&     pj,
                const tree_node_id parent_id,
                const component_id compo_id,
                const tree_node_id tn_id,
                const model_id     mdl_id) noexcept;

    /// The combo of the components, the tree of the models and the choice.
    /// @return The access once a model is chosen.
    std::optional<access> combobox(const char*    label,
                                   const project& pj) noexcept;

private:
    vector<cell_entry> m_cells;
    access             m_choice;
    tree_node_id       m_cell_tn = undefined<tree_node_id>();

    bool is_in_cell(const project& pj, const tree_node_id tn) const noexcept;
    bool is_choice_valid(const project& pj) const noexcept;
    void show_tree(const project&          pj,
                   const component_access& ids,
                   const tree_node&        tn) noexcept;
    void show_choice(const project& pj) const noexcept;
};

class simulation_to_cpp
{
public:
    void show(const project_editor& ed) noexcept;

private:
    u8 options = 0u;

    enum class status_type : u8 {
        none,
        success,
        output_error,
        external_source_error,
        hsm_error,
    } status = status_type::none;
};

struct global_simulation_window {
    project_id        pj_id        = undefined<project_id>();
    tree_node_id      tn_id        = undefined<tree_node_id>();
    graph_editor_id   graph_ed_id  = undefined<graph_editor_id>();
    graph_observer_id graph_obs_id = undefined<graph_observer_id>();
};

class application
{
public:
    explicit application(log_history& jn) noexcept;

    ~application() noexcept;

private:
    /* The main thread keeps its journal during the whole life of the
     * application. */
    journal_scope m_journal;
    task_manager  task_mgr;

public:
    ImFont* icons = nullptr;

    config_manager config;
    modeling       mod;
    log_history&   jn;

    using modeling_write = lambda_function<void(file_access&,
                                                component_access&),
                                           64>;

    /// The main thread is the only writer of the modeling: a task posts its
    /// change `fn(file_access&, component_access&)`, applied at the start of
    /// a next frame.
    template<typename Fn>
    void post_modeling_write(Fn&& fn) noexcept;

    using frame_task = lambda_function<void(), 64>;

    /// A task gives its result to the main thread: `fn()` runs at the start
    /// of a next frame. It finds its window by identifier, never by pointer:
    /// the window may be closed meanwhile.
    template<typename Fn>
    void post_to_frame(Fn&& fn) noexcept;

    data_array<project_editor, project_id>            pjs;
    data_array<text_file_viewer, text_file_viewer_id> file_viewers;

    enum class show_result_t {
        success,          /**< Nothing to do. */
        request_to_close, /**< The window must be closed by the called. */
    };

    component_selector       component_sel;
    component_model_selector component_model_sel;

    component_editor component_ed;
    output_editor    output_ed;

    file_dialog f_dialog;

    settings_window settings_wnd;
    library_window  library_wnd;
    memory_window   memory_wnd;
    window_logger   log_wnd;
    task_window     task_wnd;

    simulation_to_cpp sim_to_cpp;

    data_array<grid_component_editor_data, grid_editor_data_id>       grids;
    data_array<graph_component_editor_data, graph_editor_data_id>     graphs;
    data_array<generic_component_editor_data, generic_editor_data_id> generics;
    data_array<hsm_component_editor_data, hsm_editor_data_id>         hsms;
    data_array<simulation_component_editor_data, simulation_editor_data_id>
      sims;

    data_array<graph_editor, graph_editor_id> graph_eds;

    data_array<plot_copy, plot_copy_id> copy_obs;

    /** Stores the list of opened simulation windows. */
    vector<global_simulation_window> sim_wnds;

    plot_observation_widget plot_obs;
    grid_observation_widget   grid_obs;
    memory_observation_widget memory_obs;

    plot_copy_widget plot_copy_wgt;

    grid_simulation_editor         grid_sim;
    hsm_simulation_editor          hsm_sim;
    project_external_source_editor data_ed;

    /// Frame task: opens a window for the project loaded by a task. A project
    /// whose file is already open only gets the focus.
    void open_project_window(std::unique_ptr<project> pj) noexcept;

    /// Open a new project window iff component @c id can be set as a project.
    void try_set_component_as_project(const file_access&      files,
                                      const component_access& ids,
                                      const component_id      id) noexcept;

    /// Open a new project window according to the @a file_id
    void try_open_project_window(const file_access&      files,
                                 const component_access& ids,
                                 const file_path_id      file_id) noexcept;

    /// Close a project window according to the @a project_id but keep the
    /// file of the project.
    void close_project_window(const project_id project_id) noexcept;

    /// @return The window of the project file, undefined if it is not open.
    project_id find_project_window(const file_path_id file_id) const noexcept;

    /// Opens a window with the content of the file, or reads the file again if
    /// it has one.
    void open_text_file(const file_path_id file_id) noexcept;

    /// Closes the project window at the end of the dock: the windows that ask
    /// it read the modeling or browse the projects.
    void request_close_project_window(const project_id id) noexcept
    {
        projects_to_close.emplace_back(id);
    }

    vector<project_id> projects_to_close;

    /// Call it when the user closes the main window or uses the quit menu.
    /// @return true if the application can stop now. Otherwise the next
    /// frames ask the user what to do with the modified projects and
    /// components, and show() returns @c request_to_close if the application
    /// must stop.
    bool request_quit() noexcept;

    /// @return true if a project or a component is modified.
    bool has_unsaved_changes() const noexcept;

    /// Writes the files of the component in a task. Call it from a write
    /// posted with post_modeling_write(), which gives @a fs and @a ids.
    void save_component(file_access&       fs,
                        component_access&  ids,
                        const component_id id) noexcept;

    bool          init() noexcept;
    show_result_t show() noexcept;

private:
    enum class quit_status : u8 {
        none,
        ask,       // Opens the modal at the next frame.
        after_save // Stops when everything is saved.
    };

    quit_status m_quit_state = quit_status::none;

    // Returns true if the application must stop.
    bool show_quit_modal() noexcept;

    // Lists what is not saved. Returns true if everything has a file.
    bool show_unsaved_list() noexcept;

    // A save can fail and a posted write can change a component: what is not
    // saved is only known after them.
    bool has_pending_changes() const noexcept;

    // Used by the main thread only, like the writes that change it.
    int m_component_saves = 0;

    // Applies the posted writes, without waiting: a frame keeps them when a
    // task reads the modeling or posts a write.
    void apply_modeling_writes() noexcept;

    vector<modeling_write> m_main_writes;
    vector<modeling_write> m_task_writes;
    std::mutex             m_task_writes_mutex;

    // Runs the posted frame tasks, without waiting: a frame keeps them when a
    // task posts one.
    void apply_frame_tasks() noexcept;

    vector<frame_task> m_frame_tasks;
    vector<frame_task> m_posted_frame_tasks;
    std::mutex         m_frame_tasks_mutex;

public:
    /// A simulation plays, or a task of a project has a result to show: the
    /// main loop draws every frame instead of waiting for an event.
    bool needs_frames() const noexcept;

    /// Helper function to add a @c task into a @c ordered_task_list. The task
    /// list used depends on the @c get_index of the @c project_id.
    ///
    /// @param id A value used to select the ordered-task-list.
    /// @param fn The function to run.
    template<typename T, typename Fn>
        requires((std::is_integral_v<T> or is_identifier_type<T>) and
                 std::is_invocable_v<Fn>)
    void add_simulation_task(T id, Fn&& fn) noexcept;

    /// Helper function to add a @c task into the GUI @c ordered_task_list.
    template<typename Fn>
        requires(std::is_invocable_v<Fn>)
    void add_gui_task(Fn&& fn) noexcept;

    /// Get the ordered/unordered list index from an identifier or a integer.
    ///
    /// @code
    /// get_task_manager_list(pjs.get_id(pj));
    /// get_task_manager_list(pjs.next_key());
    /// @endcode
    template<typename T>
        requires(std::is_integral_v<T> || is_identifier_type<T>)
    std::size_t get_task_manager_list(T id) const noexcept;

    /// Gives the simulation player of a new project the unordered list of the
    /// project: its steps run on the ordered list of the same index (see
    /// @c add_simulation_task()), so the projects that share a list never use
    /// the unordered list at the same time.
    void set_player_task_list(project_editor& ed) noexcept;

    void start_init_source(const project_id  pj_id,
                           const u64         id,
                           const source_type type) noexcept;
    void start_hsm_test_start() noexcept;

    unsigned int get_main_dock_id() const noexcept { return main_dock_id; }

    std::atomic<file_path_id> new_file;
    std::atomic<dir_path_id>  new_dir;

private:
    friend task_window;

    unsigned int main_dock_id;
    unsigned int right_dock_id;
    unsigned int bottom_dock_id;

    registred_path_id selected_reg_path    = undefined<registred_path_id>();
    bool              show_select_reg_path = false;

    bool show_welcome_wnd = true;
    bool show_imgui_demo  = false;
    bool show_implot_demo = false;

    show_result_t show_menu() noexcept;
    void          show_dock() noexcept;
    void          show_select_directory_dlg() noexcept;
};

/// Display dialog box to choose a @c model in a hierarchy of a @c tree_node
/// build from the @c tree_node @c tn that reference a grid component.
/// A button that opens the choice of the model an observer reads.
/// @return True when the observer changed.
template<typename Observer>
bool show_select_model_box(const char*     button_label,
                           const char*     popup_label,
                           application&    app,
                           project_editor& ed,
                           tree_node&      tn,
                           Observer&       access) noexcept;

bool show_local_observers(application&            app,
                          project_editor&         ed,
                          const component_access& ids,
                          tree_node&              tn,
                          const component&        compo,
                          const graph_component&  graph) noexcept;

/// The name "component/model" of an observation of the model @c mdl_id of the
/// tree node @c tn_id in a child of type @c compo_id: empty if the model does
/// not exist.
name_str observation_name(const component_access& ids,
                          const project&          pj,
                          component_id            compo_id,
                          tree_node_id            tn_id,
                          model_id                mdl_id) noexcept;

/// Replaces @c name by @c next if it is a default name ("New", "New 2") or
/// @c previous, the observation_name() of the model observed before: a name
/// given by the user is kept.
void rename_observation(name_str&              name,
                        const std::string_view previous,
                        const name_str&        next) noexcept;

void alloc_grid_observer(irt::application& app, irt::tree_node& tn);

bool show_local_observers(application&            app,
                          project_editor&         ed,
                          const component_access& ids,
                          tree_node&              tn,
                          const component&        compo,
                          const grid_component&   grid) noexcept;

//! @brief Get the file path of the @c imgui.ini file saved in $HOME.
//! @return A pointer to a newly allocated memory.
path get_imgui_filename() noexcept;

template<typename T, typename Fn>
    requires((std::is_integral_v<T> or is_identifier_type<T>) and
             std::is_invocable_v<Fn>)
void application::add_simulation_task(T id, Fn&& fn) noexcept
{
    const auto idx = get_task_manager_list(id);

    task_mgr.ordered(idx).add(std::forward<Fn>(fn));
}

template<typename Fn>
void application::post_to_frame(Fn&& fn) noexcept
{
    if (mod.is_owner_thread()) {
        m_frame_tasks.emplace_back(std::forward<Fn>(fn));
    } else {
        std::scoped_lock lock(m_frame_tasks_mutex);
        m_posted_frame_tasks.emplace_back(std::forward<Fn>(fn));
    }
}

template<typename Fn>
void application::post_modeling_write(Fn&& fn) noexcept
{
    if (mod.is_owner_thread()) {
        m_main_writes.emplace_back(std::forward<Fn>(fn));
    } else {
        std::scoped_lock lock(m_task_writes_mutex);
        m_task_writes.emplace_back(std::forward<Fn>(fn));
    }
}

template<typename Fn>
    requires(std::is_invocable_v<Fn>)
void application::add_gui_task(Fn&& fn) noexcept
{
    task_mgr.ordered(0).add(std::forward<Fn>(fn));
}

template<typename Fn>
    requires(std::is_invocable_v<Fn>)
void project_editor::add_view_task(application& app, Fn&& fn) const noexcept
{
    view_tasks.fetch_add(1, std::memory_order_relaxed);

    app.add_gui_task([this, fn = std::forward<Fn>(fn)]() noexcept {
        fn();
        view_tasks.fetch_sub(1, std::memory_order_release);
    });
}

template<typename T>
    requires(std::is_integral_v<T> || is_identifier_type<T>)
std::size_t application::get_task_manager_list(T id) const noexcept
{
    // unordered_task_list(0) is for the GUI

    if constexpr (is_identifier_type<T>) {
        const auto uid = static_cast<std::size_t>(get_index(id));
        return 1u + (uid % (task_mgr.list_size() - 1u));
    } else {
        return 1u + (id % (task_mgr.list_size() - 1u));
    }
}

/* * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * *
 */

} // namespace irt

#endif
