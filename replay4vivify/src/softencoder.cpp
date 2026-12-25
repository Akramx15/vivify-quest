#include "softencoder.hpp"

#include <algorithm>
#include <cstring>

#include "svt-av1/EbSvtAv1Enc.h"
#include "vpx/vp8cx.h"
#include "vpx/vpx_encoder.h"

using namespace SoftEncoder;

namespace {
    // Matroska, as little of it as players and Hollywood's muxer need. Not IVF: its name for VP9 is one that mp4 refuses, and Hollywood copies it.
    // Hollywood also copies the times as they are, which is only right when a second has at least 10000 units, as ffmpeg makes an mp4's units finer otherwise.
    constexpr int64_t UnitsPerSecond = 100000;

    std::string Number(uint64_t value, int bytes) {
        std::string out;
        for (int i = bytes - 1; i >= 0; i--)
            out.push_back((char) (uint8_t) (value >> (8 * i)));
        return out;
    }

    std::string Element(uint32_t id, std::string const& content) {
        int bytes = id > 0xffffff ? 4 : id > 0xffff ? 3 : id > 0xff ? 2 : 1;
        return Number(id, bytes) + Number(content.size() | (uint64_t) 1 << 56, 8) + content;
    }

    std::string Element(uint32_t id, uint64_t value) {
        return Element(id, Number(value, 8));
    }

    void WriteHeader(std::ofstream& out, Settings const& settings) {
        std::string colour = Element(0x55b1, 1) + Element(0x55b9, 1) + Element(0x55ba, 1) + Element(0x55bb, 1);  // BT.709, video range
        std::string video = Element(0xb0, settings.width) + Element(0xba, settings.height) + Element(0x55b0, colour);
        std::string track = Element(0xd7, 1) + Element(0x73c5, 1) + Element(0x83, 1) + Element(0x9c, (uint64_t) 0) +
                            Element(0x86, std::string(settings.codec == Codec::AV1 ? "V_AV1" : "V_VP9")) +
                            Element(0x23e383, 1000000000ull / settings.fps) + Element(0xe0, video);
        std::string info = Element(0x2ad7b1, 1000000000ull / UnitsPerSecond) + Element(0x4d80, std::string(MOD_ID)) + Element(0x5741, std::string(MOD_ID));

        out << Element(0x1a45dfa3, Element(0x4286, 1) + Element(0x42f7, 1) + Element(0x42f2, 4) + Element(0x42f3, 8) + Element(0x4282, std::string("matroska")) + Element(0x4287, 4) + Element(0x4285, 2));
        // the segment goes on to the end of the file
        out << Number(0x18538067, 4) << Number(0x01ffffffffffffff, 8);
        out << Element(0x1549a966, info) << Element(0x1654ae6b, Element(0xae, track));
    }

    void WriteFrame(std::ofstream& out, Settings const& settings, void const* data, size_t size, int64_t index, bool key) {
        uint64_t time = (index * UnitsPerSecond + settings.fps / 2) / settings.fps;
        std::string block = Number(0x81, 1) + Number(0, 2) + Number(key ? 0x80 : 0, 1);
        block.append((char const*) data, size);
        out << Element(0x1f43b675, Element(0xe7, time) + Element(0xa3, block));
    }

    int Threads() {
        // leave some for the game
        return std::clamp((int) std::thread::hardware_concurrency() - 2, 1, 6);
    }

    // log2 of the number of columns, each at least 256 pixels wide as both formats need
    int Columns(int width) {
        int columns = 0;
        while (columns < 2 && (width >> (columns + 1)) >= 256)
            columns++;
        return columns;
    }

    // SVT-AV1's speed, from 0 (slowest). On a computer 10 was 2.4 times as fast as libaom at its realtime speed 7, with as many threads
    // less, and 11 only an eighth faster than 10 (9 halves it). 12 and 13 are only for live video, where get_packet waits for every picture
    constexpr int Preset = 10;

    // SVT-AV1's level of parallelism (1 to 6), which sets how many threads and pictures it uses
    int Parallelism() {
        return std::clamp((int) std::thread::hardware_concurrency() - 2, 1, 6);
    }

    // SVT-AV1: faster than libaom on the headset's processor, as it works on several pictures at once on its own threads, and has fast
    // Arm (Neon) code. The picture is copied when it is sent, so this thread only converts the colours and goes on.
    struct AV1 : Library {
        EbComponentType* handle = nullptr;
        EbSvtAv1EncConfiguration config{};
        std::vector<uint8_t> yuv;
        EbSvtIOFormat planes{};
        // an alternative reference picture comes in a packet of its own, and is written with the next shown one, as one temporal unit
        std::string pending;
        bool pendingKey = false;
        bool open = false;
        bool ended = false;

        bool Set(char const* name, std::string const& value) {
            return svt_av1_enc_parse_parameter(&config, name, value.c_str()) == EB_ErrorNone;
        }

        bool Start() {
            if (svt_av1_enc_init_handle(&handle, &config) != EB_ErrorNone)
                return false;
            bool good = Set("width", std::to_string(settings.width)) && Set("height", std::to_string(settings.height)) &&
                        Set("fps-num", std::to_string(settings.fps)) && Set("fps-denom", "1") && Set("input-depth", "8") &&
                        Set("preset", std::to_string(Preset)) && Set("lp", std::to_string(Parallelism())) &&
                        // VBR at the chosen bitrate, as the other encoders use it
                        Set("rc", "1") && Set("tbr", std::to_string(std::max(settings.bitrate / 1000, 1))) &&
                        // a keyframe every 4 seconds, for seeking
                        Set("keyint", std::to_string(settings.fps * 4)) &&
                        // easier to play back on phones and the headset, for little encoding time (the setting BlueSwordM's guide names for
                        // SVT-AV1). SVT-AV1 made it for its default tune, so that stays
                        Set("fast-decode", "1") &&
                        Set("color-primaries", "bt709") && Set("transfer-characteristics", "bt709") && Set("matrix-coefficients", "bt709") &&
                        Set("color-range", "studio");
            if (!good || svt_av1_enc_set_parameter(handle, &config) != EB_ErrorNone || svt_av1_enc_init(handle) != EB_ErrorNone)
                return false;
            open = true;
            size_t luma = (size_t) settings.width * settings.height;
            yuv.resize(luma + luma / 2);
            planes.luma = yuv.data();
            planes.cb = yuv.data() + luma;
            planes.cr = yuv.data() + luma + luma / 4;
            planes.y_stride = settings.width;
            planes.cb_stride = planes.cr_stride = settings.width / 2;
            return true;
        }

        ~AV1() override {
            if (open)
                svt_av1_enc_deinit(handle);
            if (handle)
                svt_av1_enc_deinit_handle(handle);
        }

        // Writes what is ready. With done, waits for the rest.
        bool Drain(bool done) {
            while (!ended) {
                EbBufferHeaderType* packet = nullptr;
                EbErrorType status = svt_av1_enc_get_packet(handle, &packet, done);
                if (status == EB_NoErrorEmptyQueue)
                    return true;
                if (status != EB_ErrorNone || !packet)
                    return false;
                uint32_t flags = packet->flags;
                if (flags & EB_BUFFERFLAG_EOS)
                    ended = true;
                bool key = packet->pic_type == EB_AV1_KEY_PICTURE || packet->pic_type == EB_AV1_INTRA_ONLY_PICTURE;
                if (packet->n_filled_len > 0) {
                    pending.append((char const*) packet->p_buffer, packet->n_filled_len);
                    pendingKey = pendingKey || key;
                    if (!(flags & EB_BUFFERFLAG_IS_ALT_REF)) {
                        WriteFrame(output, settings, pending.data(), pending.size(), packet->pts, pendingKey);
                        pending.clear();
                        pendingKey = false;
                    }
                }
                svt_av1_enc_release_out_buffer(&packet);
                if (!output.good())
                    return false;
            }
            return true;
        }

        bool Encode(std::vector<uint8_t> const* rgba, int64_t index) override {
            EbBufferHeaderType header{};
            header.size = sizeof(header);
            if (rgba) {
                uint8_t* const out[3] = {planes.luma, planes.cb, planes.cr};
                int const strides[3] = {(int) planes.y_stride, (int) planes.cb_stride, (int) planes.cr_stride};
                ToYuv(rgba->data(), settings.width, settings.width, settings.height, out, strides);
                header.p_buffer = (uint8_t*) &planes;
                header.n_filled_len = header.n_alloc_len = (uint32_t) yuv.size();
                header.pts = index;
                header.pic_type = EB_AV1_INVALID_PICTURE;
                if (svt_av1_enc_send_picture(handle, &header) != EB_ErrorNone)
                    return false;
                return Drain(false);
            }
            header.flags = EB_BUFFERFLAG_EOS;
            header.pic_type = EB_AV1_INVALID_PICTURE;
            if (svt_av1_enc_send_picture(handle, &header) != EB_ErrorNone)
                return false;
            return Drain(true);
        }
    };

    struct VP9 : Library {
        vpx_codec_ctx_t context{};
        vpx_image_t* image = nullptr;
        bool open = false;

        bool Start() {
            vpx_codec_enc_cfg_t config;
            if (vpx_codec_enc_config_default(vpx_codec_vp9_cx(), &config, 0) != VPX_CODEC_OK)
                return false;
            config.g_w = settings.width;
            config.g_h = settings.height;
            config.g_timebase = {1, settings.fps};
            config.g_threads = Threads();
            config.g_lag_in_frames = 0;
            config.rc_end_usage = VPX_VBR;
            config.rc_target_bitrate = std::max(settings.bitrate / 1000, 1);
            config.rc_min_quantizer = 2;
            config.rc_max_quantizer = 56;
            config.kf_max_dist = settings.fps * 4;
            if (vpx_codec_enc_init(&context, vpx_codec_vp9_cx(), &config, 0) != VPX_CODEC_OK)
                return false;
            open = true;
            vpx_codec_control(&context, VP8E_SET_CPUUSED, 6);
            vpx_codec_control(&context, VP9E_SET_ROW_MT, 1);
            vpx_codec_control(&context, VP9E_SET_TILE_COLUMNS, Columns(settings.width));
            vpx_codec_control(&context, VP9E_SET_FRAME_PARALLEL_DECODING, 0);
            vpx_codec_control(&context, VP9E_SET_COLOR_SPACE, VPX_CS_BT_709);
            vpx_codec_control(&context, VP9E_SET_COLOR_RANGE, VPX_CR_STUDIO_RANGE);
            image = vpx_img_alloc(nullptr, VPX_IMG_FMT_I420, settings.width, settings.height, 32);
            return image != nullptr;
        }

        ~VP9() override {
            if (image)
                vpx_img_free(image);
            if (open)
                vpx_codec_destroy(&context);
        }

        bool Encode(std::vector<uint8_t> const* rgba, int64_t index) override {
            if (rgba)
                ToYuv(rgba->data(), image->d_w, image->d_w, image->d_h, image->planes, image->stride);
            if (vpx_codec_encode(&context, rgba ? image : nullptr, index, 1, 0, VPX_DL_REALTIME) != VPX_CODEC_OK)
                return false;
            vpx_codec_iter_t iter = nullptr;
            while (auto packet = vpx_codec_get_cx_data(&context, &iter)) {
                if (packet->kind == VPX_CODEC_CX_FRAME_PKT)
                    WriteFrame(output, settings, packet->data.frame.buf, packet->data.frame.sz, packet->data.frame.pts, packet->data.frame.flags & VPX_FRAME_IS_KEY);
            }
            return output.good();
        }
    };
}

void SoftEncoder::ToYuv(uint8_t const* rgba, int stride, int width, int height, uint8_t* const planes[3], int const strides[3]) {
    for (int y = 0; y < height; y += 2) {
        uint8_t const* rows[2] = {rgba + (size_t) (height - 1 - y) * stride * 4, rgba + (size_t) (height - 2 - y) * stride * 4};
        for (int row = 0; row < 2; row++) {
            uint8_t const* __restrict in = rows[row];
            uint8_t* __restrict out = planes[0] + (size_t) (y + row) * strides[0];
            for (int x = 0; x < width; x++)
                out[x] = (uint8_t) ((11966 * in[x * 4] + 40254 * in[x * 4 + 1] + 4064 * in[x * 4 + 2] + (16 << 16) + 32768) >> 16);
        }
        uint8_t const* __restrict top = rows[0];
        uint8_t const* __restrict bottom = rows[1];
        uint8_t* __restrict u = planes[1] + (size_t) (y / 2) * strides[1];
        uint8_t* __restrict v = planes[2] + (size_t) (y / 2) * strides[2];
        for (int x = 0; x < width / 2; x++) {
            // sums of four pixels
            int r = top[x * 8] + top[x * 8 + 4] + bottom[x * 8] + bottom[x * 8 + 4];
            int g = top[x * 8 + 1] + top[x * 8 + 5] + bottom[x * 8 + 1] + bottom[x * 8 + 5];
            int b = top[x * 8 + 2] + top[x * 8 + 6] + bottom[x * 8 + 2] + bottom[x * 8 + 6];
            u[x] = (uint8_t) ((-6596 * r - 22189 * g + 28785 * b + (128 << 18) + (1 << 17)) >> 18);
            v[x] = (uint8_t) ((28785 * r - 26145 * g - 2640 * b + (128 << 18) + (1 << 17)) >> 18);
        }
    }
}

template <class T>
static std::unique_ptr<Library> StartLibrary(Settings const& settings) {
    auto library = std::make_unique<T>();
    library->settings = settings;
    if (!library->Start())
        return nullptr;
    return library;
}

std::shared_ptr<Encoder> Encoder::Start(std::string const& path, Settings settings) {
    if (settings.width < 16 || settings.height < 16 || settings.width % 2 || settings.height % 2 || settings.fps < 1)
        return nullptr;
    auto library = settings.codec == Codec::AV1 ? StartLibrary<AV1>(settings) : StartLibrary<VP9>(settings);
    if (!library)
        return nullptr;
    library->output.open(path, std::ios::binary | std::ios::trunc);
    WriteHeader(library->output, settings);
    if (!library->output.good())
        return nullptr;
    return std::shared_ptr<Encoder>(new Encoder(settings, std::move(library)));
}

Encoder::Encoder(Settings settings, std::unique_ptr<Library> library) : settings(settings), library(std::move(library)) {
    thread = std::thread(&Encoder::Work, this);
}

Encoder::~Encoder() {
    Finish();
    if (thread.joinable())
        thread.join();
}

void Encoder::Add(std::vector<uint8_t> frame) {
    std::lock_guard lock(mutex);
    if (ending || failed || frame.size() < (size_t) settings.width * settings.height * 4)
        return;
    frames.emplace_back(std::move(frame));
    changed.notify_one();
}

std::vector<uint8_t> Encoder::TakeBuffer() {
    std::lock_guard lock(mutex);
    if (buffers.empty())
        return {};
    auto buffer = std::move(buffers.back());
    buffers.pop_back();
    return buffer;
}

size_t Encoder::Waiting() {
    std::lock_guard lock(mutex);
    return frames.size() + encoding;
}

void Encoder::Finish() {
    std::lock_guard lock(mutex);
    ending = true;
    changed.notify_one();
}

bool Encoder::Finished() {
    std::lock_guard lock(mutex);
    return finished;
}

bool Encoder::Failed() {
    std::lock_guard lock(mutex);
    return failed;
}

void Encoder::Work() {
    int64_t index = 0;
    bool good = true;
    std::unique_lock lock(mutex);
    while (good) {
        changed.wait(lock, [this]() { return ending || !frames.empty(); });
        if (frames.empty())
            break;
        auto frame = std::move(frames.front());
        frames.pop_front();
        encoding = true;
        lock.unlock();
        good = library->Encode(&frame, index++);
        lock.lock();
        encoding = false;
        buffers.emplace_back(std::move(frame));
    }
    // nobody waits for an encoder that stopped
    failed = !good;
    frames.clear();
    buffers.clear();
    lock.unlock();

    if (good)
        good = library->Encode(nullptr, index);
    library->output.close();
    good = good && !library->output.fail();
    library.reset();

    lock.lock();
    failed = !good;
    finished = true;
}
