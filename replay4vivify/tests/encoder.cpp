// Reads raw RGBA frames, bottom row first, and encodes them: encoder <av1|vp9> <width> <height> <fps> <bitrate> <out.mkv> < frames
#include <chrono>
#include <cstdio>
#include <iostream>
#include <string>

#include "softencoder.hpp"

int main(int argc, char** argv) {
    if (argc < 7)
        return 2;
    SoftEncoder::Settings settings{
        std::string(argv[1]) == "av1" ? SoftEncoder::Codec::AV1 : SoftEncoder::Codec::VP9, std::stoi(argv[2]), std::stoi(argv[3]), std::stoi(argv[4]), std::stoi(argv[5])
    };
    auto encoder = SoftEncoder::Encoder::Start(argv[6], settings);
    if (!encoder) {
        std::cerr << "could not start\n";
        return 1;
    }
    auto start = std::chrono::steady_clock::now();
    int frames = 0;
    while (true) {
        auto frame = encoder->TakeBuffer();
        frame.resize((size_t) settings.width * settings.height * 4);
        if (fread(frame.data(), 1, frame.size(), stdin) != frame.size())
            break;
        encoder->Add(std::move(frame));
        frames++;
        while (encoder->Waiting() >= 4)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    encoder->Finish();
    while (!encoder->Finished())
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::cout << argv[1] << ": " << frames << " frames, " << frames / seconds << " a second" << (encoder->Failed() ? ", FAILED" : "") << "\n";
    return encoder->Failed() ? 1 : 0;
}
