#pragma once

#include <chrono>

#include "UnityEngine/Camera.hpp"
#include "UnityEngine/MonoBehaviour.hpp"
#include "UnityEngine/RenderTexture.hpp"
#include "custom-types/shared/macros.hpp"
#include "softencoder.hpp"

// Films what a camera sees like Hollywood's CameraCapture, but brings the pictures to the processor for SoftEncoder.
// The game waits when the encoder is behind, so no frames are lost however long they take.
DECLARE_CLASS_CODEGEN(Replay, SoftCapture, UnityEngine::MonoBehaviour) {
    DECLARE_DEFAULT_CTOR();

    DECLARE_INSTANCE_METHOD(void, Update);
    DECLARE_INSTANCE_METHOD(void, OnDestroy);

    DECLARE_INSTANCE_FIELD(UnityEngine::Camera*, camera);
    DECLARE_INSTANCE_FIELD(UnityEngine::RenderTexture*, texture);

   public:
    // The last pictures arrive after this object is gone: the file is complete once the encoder says it has finished.
    void Init(std::shared_ptr<SoftEncoder::Encoder> encoder, float fov);
    float GetRenderTime();

   private:
    std::shared_ptr<SoftEncoder::Encoder> encoder;
    int session = 0;
    double frameTime = 0;
    float startTime = 0;
    long startClock = 0;
    int sampleRate = 0;
    int frames = 0;
    // for the log: how fast frames go, and how long the game waited for the encoder
    std::chrono::steady_clock::time_point reportClock;
    int reportFrames = 0;
    double waitedSeconds = 0;
};
