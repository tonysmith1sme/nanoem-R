/*
   This file is part of emapp component and it's licensed under Mozilla Public License. see LICENSE.md for more details.
 */

#include "../common.h"

#include "emapp/DefaultFileManager.h"
#include "emapp/FileUtils.h"
#include "emapp/ICamera.h"
#include "emapp/IModalDialog.h"
#include "emapp/ITranslator.h"
#include "emapp/IVideoRecorder.h"
#include "emapp/Project.h"
#include "emapp/StateController.h"
#include "emapp/internal/CapturingPassState.h"
#include "emapp/plugin/EncoderPlugin.h"
#include "emapp/private/CommonInclude.h"
#include "imgui/imgui.h"
#include "imgui/imgui_internal.h"

using namespace nanoem;
using internal::CapturingPassAsVideoState;

namespace {

struct VideoExportSession {
    explicit VideoExportSession(test::TestScope::Object &context)
        : controller(context.m_applicationPtr, context.m_project->fileManager())
    {
        controller.setProject(context.m_project);
        context.m_project = nullptr;
    }
    ~VideoExportSession()
    {
        // Detach the shared debug drawer before the controller destroys its project.
        controller.setProject(nullptr);
    }
    StateController controller;
};

void
prepareVideoDialog()
{
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280, 720);
    io.IniFilename = nullptr;
    unsigned char *pixels = nullptr;
    int width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
}

void
finishVideoExport(CapturingPassAsVideoState &video, Project *project)
{
    bool destroyed = false;
    for (int step = 0; step < 5 && !destroyed; ++step) {
        destroyed = video.transitDestruction(project);
    }
    CHECK(destroyed);
}

} /* namespace anonymous */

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
    VideoExportSession session(*context);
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
        CapturingPassAsVideoState video(&session.controller, project);
        video.addExportVideoDialog(project);
        IModalDialog *dialog = scope.application()->currentModalDialog();
        REQUIRE(dialog);
        CHECK(String(dialog->title()) == String(u8"\u89c6\u9891\u5bfc\u51fa\u8bbe\u7f6e"));
        CHECK(dialog->isButtonEnabled(IModalDialog::kButtonTypeOk));
        prepareVideoDialog();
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
        CapturingPassAsVideoState video(&session.controller, project);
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
        finishVideoExport(video, project);
    }
}

#if defined(_WIN32) && defined(CMAKE_INTDIR)
TEST_CASE("video_export_prefers_bundled_ffmpeg_and_writes_h264", "[emapp][video]")
{
    const int fps = GENERATE(30, 60, 120);
    CAPTURE(fps);
    const URI ffmpeg = URI::createFromFilePath(
        NANOEM_TEST_FIXTURE_PATH "/../../../win32/" CMAKE_INTDIR "/plugins/plugin_ffmpeg.dll");
    if (!FileUtils::exists(ffmpeg)) {
        WARN("FFmpeg is not bundled in this build");
        return;
    }
    test::TestScope scope;
    auto context = scope.createProject();
    Project *project = context->m_project;
    VideoExportSession session(*context);
    URIList plugins;
    const URI lsmash = URI::createFromFilePath(
        NANOEM_TEST_FIXTURE_PATH "/../../../win32/" CMAKE_INTDIR "/plugins/plugin_lsmash.dll");
    if (FileUtils::exists(lsmash)) {
        plugins.push_back(lsmash);
    }
    plugins.push_back(ffmpeg);
    auto &manager = *static_cast<DefaultFileManager *>(project->fileManager());
    manager.initializeAllEncoderPlugins(plugins);
    REQUIRE(manager.allVideoEncoderPluginList().size() == plugins.size());
    CapturingPassAsVideoState video(&session.controller, project);
    video.addExportVideoDialog(project);
    IModalDialog *dialog = scope.application()->currentModalDialog();
    REQUIRE(dialog);
    prepareVideoDialog();
    ImGui::NewFrame();
    ImGui::SetNextWindowSize(ImVec2(880, 960));
    ImGui::Begin("Video Export");
    ImGui::LogToBuffer();
    dialog->draw(project);
    const std::string text(ImGui::GetCurrentContext()->LogBuffer.c_str());
    ImGui::LogFinish();
    ImGui::End();
    ImGui::EndFrame();
    INFO(text);
    REQUIRE(text.find("FFmpeg") != std::string::npos);
    REQUIRE(text.find("H.264") != std::string::npos);
    CHECK(text.find("FPS") != std::string::npos);
    project->setSSAAEnabled(true);
    dialog->onAccepted(project);
    scope.application()->clearAllModalDialog();
    const URI movie = URI::createFromFilePath(NANOEM_TEST_OUTPUT_PATH "/video-encoder-export.mp4");
    video.setFileURI(movie);
    video.setOutputImageSize(Vector2UI16(96, 64));
    video.setStartFrameIndex(10);
    video.setEndFrameIndex(15);
    video.setExportFPS(fps);
    video.save(project);
    CHECK(project->preferredMotionFPS() == fps);
    CHECK_FALSE(project->isSSAAEnabled());
    Error error;
    REQUIRE(video.start(error));
    bool finished = false;
    for (int step = 0; step < 50 && !finished; ++step) {
        finished = video.capture(project, error);
    }
    REQUIRE(finished);
    REQUIRE_FALSE(error.hasReason());
    {
        FileReaderScope reader(project->translator());
        REQUIRE(reader.open(movie, error));
        ByteArray bytes;
        FileUtils::read(reader, bytes, error);
        const std::string data(bytes.begin(), bytes.end());
        CHECK(data.find("ftyp") != std::string::npos);
        CHECK(data.find("avcC") != std::string::npos);
        // The MP4 sample size box stores the number of encoded frames after flags and default size.
        const size_t stsz = data.find("stsz");
        REQUIRE(stsz != std::string::npos);
        REQUIRE(stsz + 16 <= bytes.size());
        CHECK(bytes[stsz + 15] == 6 * fps / 30);
    }
    scope.deleteFile(movie.absolutePathConstString());
    finishVideoExport(video, project);
    CHECK(project->isSSAAEnabled());
}
#endif
namespace {

class TestVideoRecorder : public IVideoRecorder {
public:
    bool isStarted() const noexcept override { return started; }
    bool start(Error &) override
    {
        // Like the Windows recorder, reset the playhead on startup.
        project->seek(0, true);
        started = true;
        return true;
    }
    bool capture(nanoem_frame_index_t pts) override
    {
        CHECK(pts == frames);
        CHECK(project->currentLocalFrameIndex() == 10 + frames / 2);
        sg_pass_action action = {};
        sg::PassBlock block(project->sharedBatchDrawQueue(), project->viewportPrimaryPass(), action);
        block.registerCallback(
            [](sg_pass, void *opaque) {
                auto *self = static_cast<TestVideoRecorder *>(opaque);
                CHECK(self->started);
                ++self->submitted;
            },
            this);
        ++frames;
        return true;
    }
    bool finish(Error &) override
    {
        CHECK(submitted == frames);
        started = false;
        return true;
    }
    void setAudioCodec(const String &) override {}
    void setVideoCodec(const String &) override {}
    void setVideoProfile(const String &) override {}
    void setVideoPixelFormat(sg_pixel_format) override {}
    void setViewportAspectRatioEnabled(bool) override {}
    void getAllAvailableAudioCodecs(StringPairList &) const override {}
    void getAllAvailableVideoCodecs(StringPairList &) const override {}
    void getAllAvailableVideoProfiles(StringPairList &) const override {}
    void getAllAvailableVideoPixelFormats(FormatPairList &) const override {}
    void getAllAvailableExtensions(StringList &items) const override { items.push_back(String("mp4")); }
    bool isCancelled() const noexcept override { return false; }
    void cancel() override {}
    bool isConfigured() const noexcept override { return true; }
    void makeConfigured() override {}
    void setSize(const Vector2UI16 &) override {}
    void setFileURI(const URI &) override {}
    sg_pixel_format pixelFormat() const noexcept override { return SG_PIXELFORMAT_RGBA8; }
    nanoem_frame_index_t duration() const noexcept override { return project->duration(); }

    Project *project = nullptr;
    nanoem_frame_index_t frames = 0;
    nanoem_frame_index_t submitted = 0;
    bool started = false;
};

class VideoRecorderApplication : public test::Application {
public:
    explicit VideoRecorderApplication(const JSON_Value *config)
        : test::Application(config)
    {
        initialize(1.0f, 1.0f);
    }
    ~VideoRecorderApplication() override { destroy(); }
    bool hasVideoRecorder() const noexcept override { return true; }
    IVideoRecorder *createVideoRecorder() override
    {
        ++created;
        return &recorder;
    }
    void destroyVideoRecorder(IVideoRecorder *value) override
    {
        CHECK(value == &recorder);
        ++released;
    }

    TestVideoRecorder recorder;
    int created = 0, released = 0;
};

} /* namespace anonymous */

TEST_CASE("video_export_projects_the_full_image_outside_the_editor_panel", "[emapp][video]")
{
    test::TestScope scope;
    auto context = scope.createProject();
    Project *project = context->m_project;
    project->setUniformedViewportImageSizeEnabled(false);
    project->resizeUniformedViewportLayout(Vector4UI16(0, 0, 96, 64));
    project->resizeUniformedViewportImage(Vector2UI16(96, 64));
    project->resetAllPasses();
    CHECK(project->activeCamera()->aspectRatio() == Approx(1.5f));
    project->setViewportCaptured(true);
    for (const Vector2UI16 &size : { Vector2UI16(90, 160), Vector2UI16(160, 90) }) {
        project->resizeUniformedViewportImage(size);
        project->resetAllPasses();
        CHECK(project->activeCamera()->aspectRatio() == Approx(float(size.x) / size.y));
    }
    project->setViewportCaptured(false);
    project->resizeUniformedViewportImage(Vector2UI16(96, 64));
    project->resetAllPasses();
    CHECK(project->activeCamera()->aspectRatio() == Approx(1.5f));
}

TEST_CASE("video_export_reuses_native_recorder_and_preserves_selected_range", "[emapp][video]")
{
    std::unique_ptr<JSON_Value, decltype(&json_value_free)> config(json_value_init_object(), json_value_free);
    VideoRecorderApplication application(config.get());
    test::TestScope::Object context(&application);
    Project *project = context.m_project;
    project->setBaseDuration(300);
    project->resizeUniformedViewportLayout(Vector4UI16(0, 0, 96, 64));
    project->resizeUniformedViewportImage(Vector2UI16(96, 64));
    project->resetAllPasses();
    application.recorder.project = project;
    VideoExportSession session(context);
    prepareVideoDialog();
    for (int attempt = 1; attempt <= 2; ++attempt) {
        CapturingPassAsVideoState video(&session.controller, project);
        video.addExportVideoDialog(project);
        IModalDialog *dialog = application.currentModalDialog();
        REQUIRE(dialog);
        for (int frame = 0; frame < 3; ++frame) {
            ImGui::NewFrame();
            ImGui::SetNextWindowSize(ImVec2(880, 560));
            ImGui::Begin("Video Export");
            dialog->draw(project);
            ImGui::End();
            ImGui::EndFrame();
            CHECK(application.created == attempt);
        }
        REQUIRE(dialog->isButtonEnabled(IModalDialog::kButtonTypeOk));
        if (attempt == 1) {
            dialog->onCancelled(project);
        }
        else {
            dialog->onAccepted(project);
            application.clearAllModalDialog();
            video.setFileURI(URI::createFromFilePath(NANOEM_TEST_OUTPUT_PATH "/test-recorder.mp4"));
            video.setStartFrameIndex(10);
            video.setEndFrameIndex(15);
            video.save(project);
            Error error;
            REQUIRE(video.start(error));
            bool finished = false;
            for (int step = 0; step < 25 && !finished; ++step) {
                finished = video.capture(project, error);
                project->flushAllCommandBuffers();
            }
            CHECK(finished);
            CHECK_FALSE(error.hasReason());
            CHECK(application.recorder.frames == 12);
            CHECK_FALSE(application.recorder.isStarted());
            finishVideoExport(video, project);
        }
        CHECK(application.released == attempt);
    }
}
