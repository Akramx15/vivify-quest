#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Encodes video on the processor instead of the headset's video chip, as AV1 (SVT-AV1) or VP9 (libvpx).
// Needs nothing from the game, so tests/encoder.cpp runs it on a computer.
namespace SoftEncoder {
    enum struct Codec { AV1, VP9 };

    struct Settings {
        Codec codec;
        int width;
        int height;
        int fps;
        int bitrate;  // bits per second
    };

    // 8 bit RGBA to BT.709 4:2:0 with video range, the way players expect it. The first row of the source is the bottom of the picture, as OpenGL reads it.
    // width and height are even, stride is the length of a source row in pixels.
    void ToYuv(uint8_t const* rgba, int stride, int width, int height, uint8_t* const planes[3], int const strides[3]);

    struct Library {
        virtual ~Library() = default;
        // a null frame means there are no more
        virtual bool Encode(std::vector<uint8_t> const* rgba, int64_t index) = 0;
        Settings settings;
        std::ofstream output;
    };

    // Adding frames is quick: they are encoded on a thread of its own, into a Matroska file.
    struct Encoder {
        // empty when the encoder could not be started
        static std::shared_ptr<Encoder> Start(std::string const& path, Settings settings);
        ~Encoder();

        // width * height * 4 bytes. Returns a used buffer to fill for the next frame, if there is one.
        void Add(std::vector<uint8_t> frame);
        std::vector<uint8_t> TakeBuffer();
        // how many frames are still to be encoded
        size_t Waiting();
        // no more frames are coming. Does not wait.
        void Finish();
        bool Finished();
        bool Failed();

        Settings const settings;

       private:
        Encoder(Settings settings, std::unique_ptr<Library> library);
        void Work();

        std::unique_ptr<Library> library;
        std::mutex mutex;
        std::condition_variable changed;
        std::deque<std::vector<uint8_t>> frames;
        std::vector<std::vector<uint8_t>> buffers;
        bool encoding = false;
        bool ending = false;
        bool finished = false;
        bool failed = false;
        std::thread thread;
    };
}
