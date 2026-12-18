/*
   Copyright (c) 2015-2023 hkrn All rights reserved

   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "emapp/internal/imgui/DrawOrderState.h"

#include "emapp/Accessory.h"
#include "emapp/ListUtils.h"
#include "emapp/Model.h"
#include "emapp/StringUtils.h"
#include "emapp/internal/imgui/BaseNonModalDialogWindow.h"
#include "emapp/private/CommonInclude.h"

namespace nanoem {
namespace internal {
namespace imgui {

DrawOrderState::DrawOrderState(Project *project, Type type)
    : m_type(type)
    , m_originalOrder(*project->drawableOrderList())
    , m_selected(nullptr)
    , m_originalBoundary(project->numAccessoriesBeforeModels())
    , m_moved(false)
    , m_changedBoundary(false)
    , m_scrollToSelection(true)
{
    m_nameBuffer[0] = 0;
    refresh(project);
    if (type == kAccessory && project->activeAccessory()) {
        select(project->activeAccessory());
    }
    else if (type == kModel && project->activeModel()) {
        select(project->activeModel());
    }
}

bool
DrawOrderState::accepts(IDrawable *drawable) const
{
    return m_type == kAccessory ? dynamic_cast<Accessory *>(drawable) != nullptr : dynamic_cast<Model *>(drawable) != nullptr;
}

void
DrawOrderState::refresh(Project *project)
{
    m_items.clear();
    for (IDrawable *item : *project->drawableOrderList()) {
        if (accepts(item)) {
            m_items.push_back(item);
        }
    }
    if (m_items.empty()) {
        if (m_selected) {
            select(nullptr);
        }
    }
    else if (ListUtils::indexOf(m_selected, m_items) < 0) {
        select(m_items.front());
    }
}

const char *
DrawOrderState::name(IDrawable *drawable) const
{
    const auto it = m_names.find(drawable);
    return it == m_names.end() ? drawable->nameConstString() : it->second.c_str();
}

void
DrawOrderState::select(IDrawable *drawable)
{
    m_selected = drawable;
    m_scrollToSelection = true;
    StringUtils::copyString(m_nameBuffer, drawable ? name(drawable) : "", sizeof(m_nameBuffer));
}

void
DrawOrderState::move(Project *project, int delta)
{
    const int index = ListUtils::indexOf(m_selected, m_items);
    const int next = index + delta;
    if (index < 0 || next < 0 || next >= Inline::saturateInt32(m_items.size())) {
        return;
    }
    // Model edits keep the slots of interleaved legacy projects. Editing the accessory
    // order applies the displayed split, just like changing the count directly.
    Project::DrawableList order(*project->drawableOrderList());
    const int from = project->findDrawableOrderIndex(m_selected);
    const int to = project->findDrawableOrderIndex(m_items[next]);
    if (from >= 0 && to >= 0) {
        order[from] = m_items[next];
        order[to] = m_selected;
        project->setDrawableOrderList(order);
        if (m_type == kAccessory) {
            setBoundary(project, project->numAccessoriesBeforeModels());
        }
        m_moved = m_scrollToSelection = true;
        refresh(project);
    }
}

void
DrawOrderState::setBoundary(Project *project, int value)
{
    if (m_type == kAccessory) {
        project->setNumAccessoriesBeforeModels(value);
        m_changedBoundary = true;
    }
}

void
DrawOrderState::cancel(Project *project)
{
    if (!m_moved && !m_changedBoundary) {
        return;
    }
    // Both windows may be open. Roll back only this category and never resurrect a removed object.
    const Project::DrawableList &live = *project->drawableOrderList();
    Project::DrawableList original, other, result;
    for (IDrawable *item : m_originalOrder) {
        if (ListUtils::indexOf(item, live) >= 0 && accepts(item)) {
            original.push_back(item);
        }
    }
    for (IDrawable *item : live) {
        if (!accepts(item)) {
            other.push_back(item);
        }
    }
    size_t ownIndex = 0, otherIndex = 0;
    const Project::DrawableList &slots = m_changedBoundary ? m_originalOrder : live;
    for (IDrawable *item : slots) {
        if (ListUtils::indexOf(item, live) < 0) {
            continue;
        }
        if (accepts(item)) {
            if (ListUtils::indexOf(item, original) >= 0) {
                result.push_back(original[ownIndex++]);
            }
            else {
                result.push_back(item);
            }
        }
        else {
            result.push_back(other[otherIndex++]);
        }
    }
    project->setDrawableOrderList(result);
    if (m_changedBoundary && (project->allModels()->empty() || otherIndex == 0)) {
        project->setNumAccessoriesBeforeModels(m_originalBoundary);
    }
}

void
DrawOrderState::commitName()
{
    if (m_type == kAccessory && m_selected) {
        const String text = StringUtils::skipWhiteSpaces(m_nameBuffer);
        if (!text.empty()) {
            m_names[m_selected] = text;
        }
        StringUtils::copyString(m_nameBuffer, name(m_selected), sizeof(m_nameBuffer));
    }
}

void
DrawOrderState::confirm(Project *project)
{
    commitName();
    bool changed = m_moved || m_changedBoundary;
    for (IDrawable *item : m_items) {
        const auto it = m_names.find(item);
        if (it != m_names.end() && !(item->name() == it->second)) {
            static_cast<Accessory *>(item)->setName(it->second);
            changed = true;
        }
    }
    if (changed) {
        project->markDrawOrderDirty();
    }
}

bool
DrawOrderState::draw(BaseNonModalDialogWindow *window, Project *project, const char *id)
{
    refresh(project);
    const bool accessory = m_type == kAccessory;
    const char *title = window->tr(accessory ? "nanoem.gui.window.project.order.accessorydrawable.title"
                                             : "nanoem.gui.window.project.order.drawable.title");
    const float scale = project->windowDevicePixelRatio();
    const float row = ImGui::GetFrameHeightWithSpacing();
    const float controls = (accessory ? 228.0f : 172.0f) * scale;
    bool visible = true, confirmed = false;
    if (window->open(title, id, &visible, ImVec2(controls + 260.0f * scale, row * 12))) {
        ImGui::BeginChild("items", ImVec2(-controls, 0), true, ImGuiWindowFlags_HorizontalScrollbar);
        for (IDrawable *item : m_items) {
            ImGui::PushID(item);
            const bool selected = item == m_selected;
            if (ImGui::Selectable(name(item), selected) && !selected) {
                select(item);
            }
            if (selected && m_scrollToSelection) {
                ImGui::SetScrollHereY();
                m_scrollToSelection = false;
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginGroup();
        if (accessory) {
            ImGui::TextUnformatted(window->tr("nanoem.gui.window.project.order.accessory.name"));
            ImGui::SetNextItemWidth(-1);
            ImGui::BeginDisabled(!m_selected);
            if (ImGui::InputText("##name", m_nameBuffer, sizeof(m_nameBuffer), ImGuiInputTextFlags_EnterReturnsTrue)) {
                commitName();
            }
            ImGui::EndDisabled();
            ImGui::Spacing();
        }
        ImGui::TextUnformatted(window->tr("nanoem.gui.window.project.order.draw"));
        const int index = ListUtils::indexOf(m_selected, m_items);
        const float width = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        if (ImGuiWindow::handleButton(window->tr("nanoem.gui.window.project.order.up"), width, index > 0)) {
            move(project, -1);
        }
        ImGui::SameLine();
        if (ImGuiWindow::handleButton(window->tr("nanoem.gui.window.project.order.down"), width,
                index >= 0 && index + 1 < Inline::saturateInt32(m_items.size()))) {
            move(project, 1);
        }
        if (accessory) {
            ImGui::Spacing();
            int count = project->numAccessoriesBeforeModels();
            ImGui::TextWrapped("%s", window->tr("nanoem.gui.window.project.order.accessory.before"));
            ImGui::SetNextItemWidth(-1);
            ImGui::BeginDisabled(m_items.empty());
            if (ImGui::InputInt("##before", &count, 1, 1)) {
                setBoundary(project, count);
            }
            ImGui::EndDisabled();
            ImGui::TextWrapped(window->tr("nanoem.gui.window.project.order.accessory.after"),
                Inline::saturateInt32(m_items.size()) - project->numAccessoriesBeforeModels());
        }
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + glm::max(0.0f, ImGui::GetContentRegionAvail().y - row));
        if (ImGuiWindow::handleButton(window->tr("nanoem.gui.window.project.order.ok"), width, true)) {
            confirm(project);
            confirmed = true;
            visible = false;
        }
        ImGui::SameLine();
        if (ImGuiWindow::handleButton(window->tr("nanoem.gui.window.project.order.cancel"), width, true)) {
            visible = false;
        }
        ImGui::EndGroup();
    }
    if (!visible && !confirmed) {
        cancel(project);
    }
    window->close();
    return visible;
}

} /* namespace imgui */
} /* namespace internal */
} /* namespace nanoem */
