/*
   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#if defined(NANOEM_ENABLE_ALEMBIC)
#include "emapp/internal/ImGuiWindow.h"

#include "emapp/Error.h"
#include "emapp/IEventPublisher.h"
#include "emapp/IFileManager.h"
#include "emapp/IImageView.h"
#include "emapp/Model.h"
#include "emapp/Project.h"
#include "emapp/model/AlembicCache.h"
#include "emapp/private/CommonInclude.h"

#include <cmath>

namespace nanoem {
namespace internal {
namespace {

struct AlembicRequest {
    enum { kRelink = -2, kMatch = -1 };
    nanoem_u16_t handle;
    int index;
    static void
    accept(const URI &uri, Project *project, Error &error, void *opaque)
    {
        const auto *request = static_cast<const AlembicRequest *>(opaque);
        Model *model = project->findModelByHandle(request->handle);
        if (model && model->isAlembic()) {
            if (request->index == kRelink) {
                model->relinkAlembic(uri, error);
            }
            else if (request->index == kMatch) {
                model->bindAlembicTextures(uri, error);
            }
            else {
                model->setAlembicTexture(request->index, uri, error);
            }
        }
    }
    static void
    destroy(void *opaque)
    {
        auto *request = static_cast<AlembicRequest *>(opaque);
        nanoem_delete(request);
    }
    static void
    open(Project *project, const Model *model, int index)
    {
        StringList extensions;
        if (index < 0) {
            extensions.push_back("abc");
            if (index == kMatch) {
                extensions.push_back("mtl");
            }
        }
        else {
            for (const char *extension : { "png", "jpg", "jpeg", "bmp", "tga", "dds" }) {
                extensions.push_back(extension);
            }
        }
        auto *request = nanoem_new(AlembicRequest);
        request->handle = model->handle();
        request->index = index;
        const IFileManager::QueryFileDialogCallbacks callbacks = { request, accept, nullptr, destroy };
        project->fileManager()->setTransientQueryFileDialogCallback(callbacks);
        project->eventPublisher()->publishQueryOpenSingleFileDialogEvent(
            IFileManager::kDialogTypeUserCallback, extensions);
    }
};

} /* namespace anonymous */

void
ImGuiWindow::drawAlembicPanel(const ImVec2 &panelSize, Model *activeModel, Project *project)
{
    auto *cache = activeModel->alembicCache();
    ImGui::BeginChild("alembic", ImVec2(panelSize.x * 1.7f, panelSize.y), true);
    ImGui::PushID(activeModel->handle());
    const bool enabled = !project->isPlaying() && !project->fileManager()->hasTransientQueryFileDialogCallback();
    if (!cache) {
        const URI fileURI(activeModel->fileURI());
        ImGui::TextColored(ImVec4(1, 0.65f, 0.3f, 1), tr("nanoem.gui.panel.alembic.unavailable"),
            fileURI.lastPathComponentConstString());
        if (ImGui::IsItemHovered()) {
            drawTextTooltip(fileURI.absolutePathConstString());
        }
        if (handleTranslatedButton("nanoem.gui.panel.alembic.relink", -1, enabled)) {
            AlembicRequest::open(project, activeModel, AlembicRequest::kRelink);
        }
        ImGui::TextWrapped("%s", tr("nanoem.gui.panel.alembic.relink-tip"));
    }
    else if (ImGui::BeginTabBar("##tabs")) {
        if (ImGui::BeginTabItem(tr("nanoem.gui.panel.alembic.settings"))) {
            ImGui::Text(
                tr("nanoem.gui.panel.alembic.points"), Inline::saturateInt32U(cache->numPoints()), cache->duration());
            if (ImGui::IsItemHovered()) {
                drawTextTooltip(activeModel->fileURI().absolutePathConstString());
            }
            auto s = cache->settings();
            ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.56f);
            ImGui::InputFloat(tr("nanoem.gui.panel.alembic.scale"), &s.scale, 0, 0, "%.7g");
            ImGui::InputInt(tr("nanoem.gui.panel.alembic.start"), &s.startFrame, 1, 10);
            ImGui::PopItemWidth();
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.76f);
            ImGui::DragFloat3(tr("nanoem.gui.panel.alembic.offset"), s.translation, 0.01f, 0, 0, "%.2f");
            ImGui::Checkbox(tr("nanoem.gui.panel.alembic.flip-z"), &s.flipZ);
            ImGui::SameLine();
            ImGui::Checkbox(tr("nanoem.gui.panel.alembic.flip-v"), &s.flipV);
            ImGui::Checkbox(tr("nanoem.gui.panel.alembic.recompute"), &s.recomputeNormals);
            if (ImGui::IsItemHovered()) {
                drawTextTooltip(tr("nanoem.gui.panel.alembic.recompute-tip"));
            }
            if (!(s == cache->settings()) && std::isfinite(s.scale) && s.scale > 0 && std::isfinite(s.translation[0]) &&
                std::isfinite(s.translation[1]) && std::isfinite(s.translation[2])) {
                const bool timing = s.startFrame != cache->settings().startFrame;
                cache->settings() = s;
                if (timing && activeModel->alembicDuration() > project->duration()) {
                    project->setBaseDuration(activeModel->alembicDuration());
                }
                activeModel->setDirty(true);
            }
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(tr("nanoem.gui.panel.alembic.materials"))) {
            nanoem_rsize_t numMaterials;
            auto materials = nanoemModelGetAllMaterialObjects(activeModel->data(), &numMaterials);
            const int count = Inline::saturateInt32(numMaterials);
            if (handleTranslatedButton("nanoem.gui.panel.alembic.match", -1, enabled)) {
                AlembicRequest::open(project, activeModel, AlembicRequest::kMatch);
            }
            if (ImGui::IsItemHovered()) {
                drawTextTooltip(tr("nanoem.gui.panel.alembic.match-tip"));
            }
            int textured = 0;
            for (int i = 0; i < count; ++i) {
                const auto *view = model::Material::cast(materials[i])->diffuseImage();
                textured += view && view->isFileExist() ? 1 : 0;
            }
            ImGui::Text(tr("nanoem.gui.panel.alembic.count"), textured, count);
            if (count > 0) {
                const auto id = ImGui::GetID("selection");
                auto *storage = ImGui::GetStateStorage();
                int index = glm::clamp(storage->GetInt(id), 0, count - 1);
                ImGui::SetNextItemWidth(-1);
                if (ImGui::BeginCombo("##part", cache->parts()[index].name.c_str())) {
                    for (int i = 0; i < count; i++) {
                        ImGui::PushID(i);
                        if (ImGui::Selectable(cache->parts()[i].name.c_str(), index == i)) {
                            index = i;
                            storage->SetInt(id, i);
                        }
                        if (ImGui::IsItemHovered()) {
                            drawTextTooltip(cache->parts()[i].path.c_str());
                        }
                        if (index == i) {
                            ImGui::SetItemDefaultFocus();
                        }
                        ImGui::PopID();
                    }
                    ImGui::EndCombo();
                }
                auto *material = model::Material::cast(materials[index]);
                bool visible = material->isVisible();
                if (ImGui::Checkbox(tr("nanoem.gui.panel.model.visible"), &visible)) {
                    material->setVisible(visible);
                    activeModel->setDirty(true);
                }
                const URI imageURI(activeModel->alembicTextureURI(index));
                if (imageURI.isEmpty()) {
                    ImGui::TextUnformatted(tr("nanoem.gui.panel.alembic.empty"));
                }
                else {
                    if (material->diffuseImage()) {
                        ImGui::TextUnformatted(imageURI.lastPathComponentConstString());
                    }
                    else {
                        ImGui::TextColored(ImVec4(1, 0.65f, 0.3f, 1), tr("nanoem.gui.panel.alembic.unavailable"),
                            imageURI.lastPathComponentConstString());
                    }
                    if (ImGui::IsItemHovered()) {
                        drawTextTooltip(imageURI.absolutePathConstString());
                    }
                }
                if (handleTranslatedButton(
                        "nanoem.gui.panel.alembic.image", ImGui::GetContentRegionAvail().x * 0.62f, enabled)) {
                    AlembicRequest::open(project, activeModel, index);
                }
                ImGui::SameLine();
                if (handleTranslatedButton("nanoem.gui.panel.alembic.clear", -1, enabled && !imageURI.isEmpty())) {
                    Error error;
                    activeModel->setAlembicTexture(index, URI(), error);
                }
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::PopID();
    ImGui::EndChild();
}

} /* namespace internal */
} /* namespace nanoem */
#endif /* NANOEM_ENABLE_ALEMBIC */
