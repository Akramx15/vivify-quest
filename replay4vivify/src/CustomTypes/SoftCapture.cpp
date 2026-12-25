#include "CustomTypes/SoftCapture.hpp"

#include <GLES3/gl32.h>

#include <chrono>
#include <map>

#include "UnityEngine/AudioSettings.hpp"
#include "UnityEngine/FilterMode.hpp"
#include "UnityEngine/Matrix4x4.hpp"
#include "UnityEngine/Rect.hpp"
#include "UnityEngine/RenderTextureFormat.hpp"
#include "UnityEngine/RenderTextureReadWrite.hpp"
#include "UnityEngine/StereoTargetEyeMask.hpp"
#include "UnityEngine/TextureWrapMode.hpp"
#include "UnityEngine/Time.hpp"
#include "UnityEngine/Vector3.hpp"
#include "beatsaber-hook/shared/utils/il2cpp-utils.hpp"
#include "hollywood/shared/hollywood.hpp"
#include "main.hpp"

DEFINE_TYPE(Replay, SoftCapture);

using namespace Replay;

// frames that may wait for the encoder. One at 3840 x 2160 is 32 MB
static constexpr int MaxWaiting = 2;

// ---- on the game's render thread ----

static constexpr char const* VertexShader = R"(#version 310 es
layout (location = 0) out vec2 uv;
void main() {
    uv = vec2(gl_VertexID & 1, gl_VertexID >> 1);
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
})";

// the texture is linear, video is not
static constexpr char const* FragmentShader = R"(#version 310 es
precision highp float;
layout (binding = 0) uniform sampler2D source;
layout (location = 0) in vec2 uv;
layout (location = 0) out vec4 color;
void main() {
    color = vec4(pow(max(texture(source, uv).rgb, 0.0), vec3(1.0 / 2.2)), 1.0);
})";

namespace {
    // The copy to memory takes the graphics chip a moment, so pictures are picked up a few frames later
    constexpr int Buffers = 3;

    struct Session {
        std::shared_ptr<SoftEncoder::Encoder> encoder;
        GLuint source = 0;
        GLuint program = 0;
        GLuint array = 0;
        GLuint sampler = 0;
        GLuint target = 0;
        GLuint framebuffer = 0;
        GLuint buffers[Buffers] = {};
        int64_t copied = 0;
        int64_t collected = 0;
        bool started = false;
        bool broken = false;
    };

    // Unity goes on with what it had set
    struct SavedState {
        GLint drawBuffer, readBuffer, program, array, unit, texture, sampler, pack, packAlignment, packRow, viewport[4];
        GLboolean mask[4];
        std::map<GLenum, GLboolean> switches;

        SavedState() {
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawBuffer);
            glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readBuffer);
            glGetIntegerv(GL_CURRENT_PROGRAM, &program);
            glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &array);
            glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
            glActiveTexture(GL_TEXTURE0);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
            glGetIntegerv(GL_SAMPLER_BINDING, &sampler);
            glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack);
            glGetIntegerv(GL_PACK_ALIGNMENT, &packAlignment);
            glGetIntegerv(GL_PACK_ROW_LENGTH, &packRow);
            glGetIntegerv(GL_VIEWPORT, viewport);
            glGetBooleanv(GL_COLOR_WRITEMASK, mask);
            for (GLenum name : {GL_CULL_FACE, GL_DEPTH_TEST, GL_STENCIL_TEST, GL_SCISSOR_TEST, GL_BLEND, GL_RASTERIZER_DISCARD}) {
                switches[name] = glIsEnabled(name);
                glDisable(name);
            }
        }

        ~SavedState() {
            for (auto [name, on] : switches) {
                if (on)
                    glEnable(name);
            }
            glColorMask(mask[0], mask[1], mask[2], mask[3]);
            glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
            glPixelStorei(GL_PACK_ROW_LENGTH, packRow);
            glPixelStorei(GL_PACK_ALIGNMENT, packAlignment);
            glBindBuffer(GL_PIXEL_PACK_BUFFER, pack);
            glBindSampler(0, sampler);
            glBindTexture(GL_TEXTURE_2D, texture);
            glActiveTexture(unit);
            glBindVertexArray(array);
            glUseProgram(program);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, readBuffer);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawBuffer);
        }
    };
}

static std::mutex sessionsMutex;
static std::map<int, std::shared_ptr<Session>> sessions;

static std::shared_ptr<Session> GetSession(int id) {
    std::lock_guard lock(sessionsMutex);
    auto found = sessions.find(id);
    return found == sessions.end() ? nullptr : found->second;
}

static GLuint MakeShader(GLenum type, char const* source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint good = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &good);
    if (!good) {
        char message[1024] = "";
        glGetShaderInfoLog(shader, sizeof(message), nullptr, message);
        logger.error("Shader for software encoding failed: {}", (char const*) message);
    }
    return shader;
}

static bool StartSession(Session& session) {
    int width = session.encoder->settings.width;
    int height = session.encoder->settings.height;

    GLuint vertex = MakeShader(GL_VERTEX_SHADER, VertexShader);
    GLuint fragment = MakeShader(GL_FRAGMENT_SHADER, FragmentShader);
    session.program = glCreateProgram();
    glAttachShader(session.program, vertex);
    glAttachShader(session.program, fragment);
    glLinkProgram(session.program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    GLint linked = 0;
    glGetProgramiv(session.program, GL_LINK_STATUS, &linked);

    glGenVertexArrays(1, &session.array);

    glGenSamplers(1, &session.sampler);
    glSamplerParameteri(session.sampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glSamplerParameteri(session.sampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glSamplerParameteri(session.sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(session.sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenTextures(1, &session.target);
    glBindTexture(GL_TEXTURE_2D, session.target);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, width, height);
    glGenFramebuffers(1, &session.framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, session.framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, session.target, 0);
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);

    glGenBuffers(Buffers, session.buffers);
    for (GLuint buffer : session.buffers) {
        glBindBuffer(GL_PIXEL_PACK_BUFFER, buffer);
        glBufferData(GL_PIXEL_PACK_BUFFER, (GLsizeiptr) width * height * 4, nullptr, GL_STREAM_READ);
    }

    logger.info("Software encoding: linked {}, framebuffer {:x}, error {:x}", linked, status, glGetError());
    return linked && status == GL_FRAMEBUFFER_COMPLETE;
}

static void Collect(Session& session) {
    size_t size = (size_t) session.encoder->settings.width * session.encoder->settings.height * 4;
    glBindBuffer(GL_PIXEL_PACK_BUFFER, session.buffers[session.collected++ % Buffers]);
    auto data = (uint8_t const*) glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, size, GL_MAP_READ_BIT);
    if (!data) {
        logger.error("Could not read a frame: {:x}", glGetError());
        return;
    }
    auto frame = session.encoder->TakeBuffer();
    frame.assign(data, data + size);
    glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
    session.encoder->Add(std::move(frame));
}

static void CopyFrame(int id) {
    auto session = GetSession(id);
    if (!session || session->broken)
        return;

    SavedState saved;
    if (!session->started) {
        session->started = true;
        session->broken = !StartSession(*session);
        if (session->broken)
            return;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, session->framebuffer);
    glViewport(0, 0, session->encoder->settings.width, session->encoder->settings.height);
    glColorMask(true, true, true, true);
    glUseProgram(session->program);
    glBindVertexArray(session->array);
    glBindTexture(GL_TEXTURE_2D, session->source);
    glBindSampler(0, session->sampler);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    if (session->copied - session->collected == Buffers)
        Collect(*session);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, session->buffers[session->copied++ % Buffers]);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glReadPixels(0, 0, session->encoder->settings.width, session->encoder->settings.height, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
}

static void EndSession(int id) {
    auto session = GetSession(id);
    if (!session)
        return;
    {
        SavedState saved;
        while (!session->broken && session->collected < session->copied)
            Collect(*session);
    }
    // names that were never made are zero, which these ignore
    glDeleteBuffers(Buffers, session->buffers);
    glDeleteFramebuffers(1, &session->framebuffer);
    glDeleteTextures(1, &session->target);
    glDeleteSamplers(1, &session->sampler);
    glDeleteVertexArrays(1, &session->array);
    glDeleteProgram(session->program);
    session->encoder->Finish();

    std::lock_guard lock(sessionsMutex);
    sessions.erase(id);
}

static void OnRenderThread(void (*function)(int), int id) {
    static auto icall = il2cpp_utils::resolve_icall<void, void*, int>("UnityEngine.GL::GLIssuePluginEvent");
    icall((void*) function, id);
}

// ---- on the game's main thread ----

void SoftCapture::Init(std::shared_ptr<SoftEncoder::Encoder> newEncoder, float fov) {
    encoder = newEncoder;
    int width = encoder->settings.width;
    int height = encoder->settings.height;

    texture = UnityEngine::RenderTexture::New_ctor(
        width, height, 24, UnityEngine::RenderTextureFormat::Default, UnityEngine::RenderTextureReadWrite::Default
    );
    UnityEngine::Object::DontDestroyOnLoad(texture);
    texture->wrapMode = UnityEngine::TextureWrapMode::Clamp;
    texture->filterMode = UnityEngine::FilterMode::Bilinear;
    texture->Create();

    camera = GetComponent<UnityEngine::Camera*>();
    camera->targetTexture = texture;
    camera->stereoTargetEye = UnityEngine::StereoTargetEyeMask::None;
    camera->aspect = width / (float) height;
    camera->fieldOfView = fov;
    camera->pixelRect = {0, 0, (float) width, (float) height};
    camera->rect = {0, 0, 1, 1};

    // the game decides what is in view for the headset: a box around everything keeps the rest for this camera
    auto box = UnityEngine::Matrix4x4::Ortho(-99999, 99999, -99999, 99999, 0.001, 99999);
    UnityEngine::Matrix4x4 back;
    back.m00 = back.m11 = back.m22 = back.m33 = 1;
    back.m01 = back.m02 = back.m03 = back.m10 = back.m12 = back.m13 = back.m20 = back.m21 = back.m30 = back.m31 = back.m32 = 0;
    back.m23 = -49999.5;
    camera->cullingMatrix =
        UnityEngine::Matrix4x4::op_Multiply(UnityEngine::Matrix4x4::op_Multiply(box, back), (UnityEngine::Matrix4x4) camera->worldToCameraMatrix);
    camera->enabled = false;

    static int lastSession = 0;
    session = ++lastSession;
    auto made = std::make_shared<Session>();
    made->encoder = encoder;
    made->source = (uintptr_t) texture->GetNativeTexturePtr().m_value.convert();
    {
        std::lock_guard lock(sessionsMutex);
        sessions[session] = made;
    }

    frameTime = 1 / (double) encoder->settings.fps;
    // so that rounding never skips a frame
    startTime = UnityEngine::Time::get_time() - frameTime / 2;
    startClock = Hollywood::GetDSPClock();
    sampleRate = UnityEngine::AudioSettings::get_outputSampleRate();
    frames = 0;
    reportClock = std::chrono::steady_clock::now();
    reportFrames = 0;
    waitedSeconds = 0;
}

void SoftCapture::Update() {
    if (!session)
        return;

    // rendering happens after this, so the event copies the frame before
    bool capture = UnityEngine::Time::get_time() - startTime >= frameTime * frames;
    camera->enabled = capture;
    if (capture) {
        frames++;
        auto waitStart = std::chrono::steady_clock::now();
        while (encoder->Waiting() >= MaxWaiting && !encoder->Failed())
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        waitedSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - waitStart).count();
        OnRenderThread(&CopyFrame, session);
    }

    // Whether the encoder or the game holds a render back: when the game waits most of the time, the encoder is the slower
    auto now = std::chrono::steady_clock::now();
    double elapsed = std::chrono::duration<double>(now - reportClock).count();
    if (elapsed >= 10) {
        logger.info(
            "Software encoding: {:.1f} frames a second, the game waited for the encoder {:.0f}% of the time", (frames - reportFrames) / elapsed,
            100 * waitedSeconds / elapsed
        );
        reportClock = now;
        reportFrames = frames;
        waitedSeconds = 0;
    }

    // Hollywood keeps the sound from getting ahead of the game, and this the game from getting ahead of the sound
    long samples = (UnityEngine::Time::get_time() - startTime - frameTime / 2) * sampleRate;
    for (int tries = 0; tries < 400 && samples > Hollywood::GetDSPClock() - startClock; tries++)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
}

void SoftCapture::OnDestroy() {
    if (session)
        OnRenderThread(&EndSession, session);
    session = 0;
    if (camera && camera->m_CachedPtr.m_value)
        camera->targetTexture = nullptr;
    if (texture)
        UnityEngine::Object::Destroy(texture);
    texture = nullptr;
    encoder.reset();
}

float SoftCapture::GetRenderTime() {
    return UnityEngine::Time::get_time() - startTime;
}
