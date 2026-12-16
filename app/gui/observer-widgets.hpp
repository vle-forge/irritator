// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#ifndef ORG_VLEPROJECT_IRRITATOR_APP_OBSERVER_WIDGETS_2026
#define ORG_VLEPROJECT_IRRITATOR_APP_OBSERVER_WIDGETS_2026

#include <irritator/modeling.hpp>

#include "application.hpp"
#include "internal.hpp"

namespace irt {

/// The cells of the tables of observers, shared by the observers of a project
/// and those of a component. They return true if what the project file stores
/// is changed.

template<typename Observer>
bool show_observer_name(Observer& obs) noexcept
{
    ImGui::SetNextItemWidth(-1.f);
    return ImGui::InputFilteredString("##name", obs.name);
}

/// Without result: the project file does not store the time step.
template<typename Observer>
void show_observer_timestep(Observer& obs) noexcept
{
    ImGui::SetNextItemWidth(-1.f);
    (void)ImGui::DragFraction("##timestep", &obs.timestep);
}

template<typename Observer>
bool show_observer_scale(Observer& obs) noexcept
{
    auto changed = ImGui::Checkbox("##auto-scale", &obs.auto_scale);
    ImGui::SetItemTooltip("Automatic scale");
    ImGui::SameLine();

    if (obs.auto_scale) {
        const auto [min, max] = obs.color_range();
        ImGui::TextFormat("{:.6g} .. {:.6g}", min, max);
    } else {
        ImGui::SetNextItemWidth(-1.f);
        changed = ImGui::DragFloatRange2("##scale", &obs.scale_min,
                                         &obs.scale_max, 0.01f) or
                  changed;
    }

    return changed;
}

template<typename Observer>
bool show_observer_colormap(Observer& obs) noexcept
{
    if (not ImPlot::ColormapButton(ImPlot::GetColormapName(obs.color_map),
                                   ImVec2(-1.f, 0.f), obs.color_map))
        return false;

    obs.color_map = (obs.color_map + 1) % ImPlot::GetColormapCount();
    return true;
}

/// The scale of a state machine is the number of its states, the one of the
/// other models follows the values.
template<typename Observer>
void init_observer_scale(const project& pj, Observer& obs) noexcept
{
    const auto* mdl = pj.sim.models.try_to_get(obs.mdl_id);
    if (not mdl)
        return;

    obs.auto_scale = mdl->type != dynamics_type::hsm_wrapper;
    if (obs.auto_scale)
        return;

    const auto* hsm = pj.sim.hsms.try_to_get(get_dyn<hsm_wrapper>(*mdl).id);

    obs.scale_min = 0.f;
    obs.scale_max = hsm ? static_cast<float>(hsm->compute_max_state_used())
                        : 255.f;
}

/// The type of the observed model.
inline void show_model_type(const project& pj, const model_id mdl_id) noexcept
{
    const auto* mdl = pj.sim.models.try_to_get(mdl_id);

    ImGui::TextUnformatted(mdl ? dynamics_type_names[ordinal(mdl->type)] : "-");
}

/// Disabled while the simulation runs.
inline bool show_observer_delete(const project_editor& ed) noexcept
{
    ImGui::BeginDisabled(ed.is_running());
    const auto ret = ImGui::Button("del");
    ImGui::EndDisabled();

    return ret;
}

} // namespace irt

#endif
