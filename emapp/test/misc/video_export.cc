/*
   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "../common.h"

#include "emapp/DefaultFileManager.h"
#include "emapp/FileUtils.h"
#include "emapp/IModalDialog.h"
#include "emapp/ITranslator.h"
#include "emapp/Project.h"
#include "emapp/StateController.h"
#include "emapp/internal/CapturingPassState.h"
#include "emapp/plugin/EncoderPlugin.h"
#include "emapp/private/CommonInclude.h"
#include "imgui/imgui.h"
#include "imgui/imgui_internal.h"

using namespace nanoem;
using internal::CapturingPassAsVideoState;

TEST_CASE("video_export_encoder_names_own_their_text", "[emapp][video]")
{
    for (int i = 0; i < 3; ++i) {
        const String name(CapturingPassAsVideoState::encoderPluginDisplayName(
            String(u8"plugin_\u89c6\u9891\u7f16\u7801\u5668.long.custom.name.dll")));
        CHECK(CapturingPassAsVideoState::encoderPluginDisplayName(String("plugin_lsmash.dll")) == String("L-SMASH"));
        CHECK(CapturingPassAsVideoState::encoderPluginDisplayName(String("plugin_ffmpeg.dylib")) == String("FFmpeg"));
        CHECK(name == String(u8"\u89c6\u9891\u7f16\u7801\u5668.long.custom.name"));
    }
    CHECK(CapturingPassAsVideoState::encoderPluginDisplayName(String("PLUGIN_FFMPEG.DLL")) == String("FFmpeg"));
    CHECK(CapturingPassAsVideoState::encoderPluginDisplayName(String("codec.so")) == String("codec"));
    CHECK(CapturingPassAsVideoState::encoderPluginDisplayName(String("x")) == String("x"));
    CHECK_FALSE(CapturingPassAsVideoState::encoderPluginDisplayName(String()).empty());
}

TEST_CASE("video_export_selects_an_installed_encoder_without_ffmpeg", "[emapp][video]")
{
    test::TestScope scope;
    auto context = scope.createProject();
    Project *project = context->m_project;
    DefaultFileManager &manager = *static_cast<DefaultFileManager *>(project->fileManager());
    StateController controller(scope.application(), &manager);
    controller.setProject(project);
    ITranslator *translator = scope.application()->translator();
    for (auto language : { ITranslator::kLanguageTypeEnglish, ITranslator::kLanguageTypeJapanese,
             ITranslator::kLanguageTypeChineseSimplified }) {
        translator->setLanguage(language);
        CHECK(translator->isTranslatable("nanoem.window.dialog.export.video.plugin"));
        CHECK(translator->isTranslatable("nanoem.window.dialog.export.video.no-plugin"));
    }
    const URI uri = URI::createFromFilePath(
#ifdef CMAKE_INTDIR
        NANOEM_TEST_FIXTURE_PATH "/../../../emapp/plugins/lsmash/" CMAKE_INTDIR "/plugin_lsmash." BX_DL_EXT
#else
        NANOEM_TEST_FIXTURE_PATH "/../../emapp/plugins/lsmash/plugin_lsmash." BX_DL_EXT
#endif
    );
    if (!FileUtils::exists(uri)) {
        WARN("L-SMASH plugin is not installed in this configuration");
        return;
    }
    URIList plugins;
    plugins.push_back(uri);
    manager.initializeAllEncoderPlugins(plugins);
    const IFileManager::EncoderPluginList encoders(manager.allVideoEncoderPluginList());
    REQUIRE(encoders.size() == 1);
    CHECK(CapturingPassAsVideoState::encoderPluginDisplayName(encoders[0]->name()) == String("L-SMASH"));
    {
        CapturingPassAsVideoState video(&controller, project);
        video.addExportVideoDialog(project);
        IModalDialog *dialog = scope.application()->currentModalDialog();
        REQUIRE(dialog);
        CHECK(String(dialog->title()) == String(u8"\u89c6\u9891\u5bfc\u51fa\u8bbe\u7f6e"));
        CHECK(dialog->isButtonEnabled(IModalDialog::kButtonTypeOk));
        ImGuiIO &io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280, 720);
        io.IniFilename = nullptr;
        unsigned char *pixels = nullptr;
        int width, height;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        for (int frame = 0; frame < 3; ++frame) {
            ImGui::NewFrame();
            ImGui::SetNextWindowSize(ImVec2(880, 560));
            ImGui::Begin("Video Export");
            ImGui::LogToBuffer();
            dialog->draw(project);
            const std::string text(ImGui::GetCurrentContext()->LogBuffer.c_str());
            ImGui::LogFinish();
            ImGui::End();
            ImGui::EndFrame();
            INFO(text);
            CHECK(text.find(u8"\u7f16\u7801\u63d2\u4ef6") != std::string::npos);
            CHECK(text.find("L-SMASH") != std::string::npos);
            CHECK(text.find("Estimated export video size") != std::string::npos);
            CHECK(text.find("nanoem.window.dialog.export.video.plugin") == std::string::npos);
        }
        // Exercise the popup as well as the preview. EndCombo closes ImGui's
        // in-memory log, so capture the popup's text to a temporary test file.
        const URI log = URI::createFromFilePath(NANOEM_TEST_OUTPUT_PATH "/video-encoder-popup.txt");
        if (FileUtils::exists(log)) {
            scope.deleteFile(log.absolutePathConstString());
        }
        ImGui::NewFrame();
        ImGui::Begin("Video Export");
        ImGui::OpenPopupEx(ImHashStr("##ComboPopup", 0, ImGui::GetID("##plugin")), ImGuiPopupFlags_None);
        ImGui::LogToFile(-1, log.absolutePathConstString());
        dialog->draw(project);
        ImGui::LogFinish();
        ImGui::End();
        ImGui::EndFrame();
        Error error;
        {
            FileReaderScope reader(project->translator());
            REQUIRE(reader.open(log, error));
            ByteArray bytes;
            FileUtils::read(reader, bytes, error);
            const std::string text(bytes.begin(), bytes.end());
            INFO(text);
            const auto preview = text.find("L-SMASH");
            REQUIRE(preview != std::string::npos);
            CHECK(text.find("L-SMASH", preview + 1) != std::string::npos);
            CHECK(text.find("???") == std::string::npos);
        }
        scope.deleteFile(log.absolutePathConstString());
        dialog->onCancelled(project);
    }
    // Reopen the dialog after cancellation, including a clip away from frame zero.
    for (const nanoem_frame_index_t first : { 0u, 10u, 15u }) {
        const nanoem_frame_index_t last = 15;
        CAPTURE(first, last);
        CapturingPassAsVideoState video(&controller, project);
        video.addExportVideoDialog(project);
        IModalDialog *dialog = scope.application()->currentModalDialog();
        REQUIRE(dialog);
        REQUIRE(dialog->isButtonEnabled(IModalDialog::kButtonTypeOk));
        dialog->onAccepted(project);
        scope.application()->clearAllModalDialog();
        const URI movie = URI::createFromFilePath(NANOEM_TEST_OUTPUT_PATH "/video-encoder-export.mov");
        video.setFileURI(movie);
        const Vector2UI16 size(96, 64);
        video.setOutputImageSize(size);
        video.setStartFrameIndex(first);
        video.setEndFrameIndex(last);
        video.save(project);
        Error error;
        REQUIRE(video.start(error));
        bool finished = false;
        for (int step = 0; step < 50 && !finished; ++step) {
            finished = video.capture(project, error);
        }
        CHECK(finished);
        CHECK(project->currentLocalFrameIndex() == last);
        CHECK_FALSE(error.hasReason());
        {
            FileReaderScope reader(project->translator());
            REQUIRE(reader.open(movie, error));
            // At 60 fps each inclusive 30 fps timeline frame yields two RGB frames.
            const size_t bytesPerFrame = size_t(size.x) * size.y * 3;
            CHECK(reader.reader()->size() / bytesPerFrame == 2 * (last - first + 1));
        }
        scope.deleteFile(movie.absolutePathConstString());
        bool destroyed = false;
        for (int step = 0; step < 5 && !destroyed; ++step) {
            destroyed = video.transitDestruction(project);
        }
        CHECK(destroyed);
    }
}
