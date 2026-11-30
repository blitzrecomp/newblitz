// The recorder's encoder on Android (recorder_backend.h, docs/RECORDER.md): the NDK's MediaCodec, the device's hardware
// H.264 or HEVC encoder, and an AAC encoder for the game's audio, into an .mp4 by MediaMuxer.
//
// Frames, the GPU path (the default): the encoder's own input surface, which RT64 draws to as a Vulkan swap chain of its
// own (rt64_blitz_record.cpp, plume's record window): RGBA, converted by the encoder's hardware, nothing read back. The
// surface stamps each frame with the time it was queued; the core's time for it (VI ticks) comes just before
// (window_frame) and replaces it as the encoder's output goes to the muxer.
// The CPU path (BLITZ_RECORD_PATH=cpu, or a device whose encoder won't give a surface): RT64's own texture read back,
// BGRA, top row first. The present thread only copies one into a free slot (two, no ring: 7.4 MB at 720p) and goes on;
// this backend's own thread turns it into the encoder's YUV (NV12, or I420 if that's what it takes) with NEON, queues it,
// and moves what the encoders give back into the muxer. No slot free: the frame's dropped and counted.
//
// The audio track's format is written out here (AAC LC, the core's rate and channels), not taken from the encoder, so
// the muxer can start with the video's first output; audio coded before that waits for it (a few packets).
//
// MediaMuxer writes the index at the end: a clip cut off by a crash or a kill doesn't play. Leaving the app ends it
// cleanly first (blitz_app_background -> recorder::app_background), as does quitting.
// BLITZ_RECORD_GALLERY=1: a finished clip is also copied to the gallery (MediaStore, Movies/New Blitz; BlitzActivity).
#include "recorder_backend.h"
#include "recorder_ui.h"  // the pill (BlitzRecorderPill): clip_started, clip_ended

#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#include <media/NdkMediaMuxer.h>
#include <android/native_window.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#if defined(__ARM_NEON) || defined(__aarch64__)
#include <arm_neon.h>
#define BLITZ_REC_NEON 1
#endif

namespace blitz {
    bool android_add_to_gallery(const std::string& path, const std::string& mime);
    void post_status(const std::string& msg);  // notices.cpp
}  // platform_android.cpp

namespace blitz::recorder {
    namespace {
        // MediaCodecInfo.CodecCapabilities' colour formats, for byte-buffer input.
        constexpr int32_t color_yuv420_planar = 19;          // I420
        constexpr int32_t color_yuv420_semiplanar = 21;      // NV12
        constexpr int32_t color_yuv420_flexible = 0x7F420888;
        constexpr int32_t color_surface = 0x7F000789;        // COLOR_FormatSurface: the input surface
        constexpr int slots = 2;                             // frames waiting to be converted, at most
        constexpr int64_t audio_pending_limit_ms = 1000;     // game audio held for the encoder, at most

        int64_t us_of(MediaTime t) { return t.scale > 0 ? (int64_t)((double)t.value * 1e6 / (double)t.scale + 0.5) : 0; }

        long total_memory_mb() {
            struct sysinfo info;
            if (sysinfo(&info) == 0) return (long)(((uint64_t)info.totalram * info.mem_unit) >> 20);
            return 0;
        }

        // BGRA (top row first) to the encoder's 4:2:0, BT.709 limited range: Y per pixel, U and V from each 2x2 block's mean.
        inline uint8_t y_of(int b, int g, int r) { return (uint8_t)(((47 * r + 157 * g + 16 * b + 128) >> 8) + 16); }
        inline uint8_t u_of(int b, int g, int r) { return (uint8_t)std::clamp(((112 * b - 26 * r - 86 * g + 128) >> 8) + 128, 0, 255); }
        inline uint8_t v_of(int b, int g, int r) { return (uint8_t)std::clamp(((112 * r - 102 * g - 10 * b + 128) >> 8) + 128, 0, 255); }

        // Two rows from x on: Y for both, one U/V pair per two columns.
        void convert_tail(const uint8_t* s0, const uint8_t* s1, int x, int w, uint8_t* y0, uint8_t* y1, uint8_t* u, uint8_t* v, int uv_step) {
            for (; x + 1 < w; x += 2) {
                const uint8_t* a = s0 + x * 4;
                const uint8_t* c = s1 + x * 4;
                y0[x] = y_of(a[0], a[1], a[2]);
                y0[x + 1] = y_of(a[4], a[5], a[6]);
                y1[x] = y_of(c[0], c[1], c[2]);
                y1[x + 1] = y_of(c[4], c[5], c[6]);
                const int b = (a[0] + a[4] + c[0] + c[4] + 2) >> 2, g = (a[1] + a[5] + c[1] + c[5] + 2) >> 2, r = (a[2] + a[6] + c[2] + c[6] + 2) >> 2;
                u[(x / 2) * uv_step] = u_of(b, g, r);
                v[(x / 2) * uv_step] = v_of(b, g, r);
            }
        }

        // planar: I420 (U plane, then V); else NV12 (U and V interleaved). Even width and height.
        void convert_bgra(const uint8_t* src, int src_stride, int w, int h, uint8_t* dst, int y_stride, int slice_h, bool planar) {
            uint8_t* y_plane = dst;
            uint8_t* uv_plane = dst + (size_t)y_stride * (size_t)slice_h;
            const int c_stride = planar ? y_stride / 2 : y_stride;
            uint8_t* v_plane = planar ? uv_plane + (size_t)c_stride * (size_t)(slice_h / 2) : uv_plane + 1;
            for (int row = 0; row + 1 < h; row += 2) {
                const uint8_t* s0 = src + (size_t)src_stride * row;
                const uint8_t* s1 = s0 + src_stride;
                uint8_t* y0 = y_plane + (size_t)y_stride * row;
                uint8_t* y1 = y0 + y_stride;
                uint8_t* u = uv_plane + (size_t)c_stride * (row / 2);
                uint8_t* v = planar ? v_plane + (size_t)c_stride * (row / 2) : u + 1;
                int x = 0;
#if BLITZ_REC_NEON
                const uint8x8_t k47 = vdup_n_u8(47), k157 = vdup_n_u8(157), k16 = vdup_n_u8(16);
                for (; x + 16 <= w; x += 16) {
                    const uint8x16x4_t p0 = vld4q_u8(s0 + x * 4);  // [0] B, [1] G, [2] R
                    const uint8x16x4_t p1 = vld4q_u8(s1 + x * 4);
                    auto luma = [&](const uint8x16x4_t& p, uint8_t* out) {
                        uint16x8_t lo = vmull_u8(vget_low_u8(p.val[2]), k47);
                        lo = vmlal_u8(lo, vget_low_u8(p.val[1]), k157);
                        lo = vmlal_u8(lo, vget_low_u8(p.val[0]), k16);
                        uint16x8_t hi = vmull_u8(vget_high_u8(p.val[2]), k47);
                        hi = vmlal_u8(hi, vget_high_u8(p.val[1]), k157);
                        hi = vmlal_u8(hi, vget_high_u8(p.val[0]), k16);
                        vst1q_u8(out, vaddq_u8(vcombine_u8(vrshrn_n_u16(lo, 8), vrshrn_n_u16(hi, 8)), vdupq_n_u8(16)));
                    };
                    luma(p0, y0 + x);
                    luma(p1, y1 + x);
                    // Each 2x2 block's mean, 8 of them.
                    const int16x8_t b = vreinterpretq_s16_u16(vrshrq_n_u16(vaddq_u16(vpaddlq_u8(p0.val[0]), vpaddlq_u8(p1.val[0])), 2));
                    const int16x8_t g = vreinterpretq_s16_u16(vrshrq_n_u16(vaddq_u16(vpaddlq_u8(p0.val[1]), vpaddlq_u8(p1.val[1])), 2));
                    const int16x8_t r = vreinterpretq_s16_u16(vrshrq_n_u16(vaddq_u16(vpaddlq_u8(p0.val[2]), vpaddlq_u8(p1.val[2])), 2));
                    int16x8_t cu = vmulq_n_s16(b, 112);
                    cu = vmlsq_n_s16(cu, r, 26);
                    cu = vmlsq_n_s16(cu, g, 86);
                    int16x8_t cv = vmulq_n_s16(r, 112);
                    cv = vmlsq_n_s16(cv, g, 102);
                    cv = vmlsq_n_s16(cv, b, 10);
                    const uint8x8_t u8 = vqmovun_s16(vaddq_s16(vrshrq_n_s16(cu, 8), vdupq_n_s16(128)));
                    const uint8x8_t v8 = vqmovun_s16(vaddq_s16(vrshrq_n_s16(cv, 8), vdupq_n_s16(128)));
                    if (planar) {
                        vst1_u8(u + x / 2, u8);
                        vst1_u8(v + x / 2, v8);
                    }
                    else {
                        uint8x8x2_t uv;
                        uv.val[0] = u8;
                        uv.val[1] = v8;
                        vst2_u8(u + x, uv);
                    }
                }
#endif
                convert_tail(s0, s1, x, w, y0, y1, u, v, planar ? 1 : 2);
            }
        }

        struct Slot {
            std::vector<uint8_t> pixels;  // BGRA, width * 4 a row
            int64_t pts_us = 0;
            bool full = false;
        };

        struct AudioChunk {
            int64_t pts = 0;  // in samples
            std::vector<int16_t> pcm;
            size_t used = 0;  // samples per channel already queued
        };

        struct Packet {
            std::vector<uint8_t> data;
            AMediaCodecBufferInfo info;
        };

        class AndroidBackend : public Backend {
        public:
            ~AndroidBackend() override { teardown(); }

            const char* name() const override { return label.c_str(); }
            const char* extension() const override { return ".mp4"; }

            void default_size(Layout layout, int& width, int& height) const override {
                // By memory, as ds_view.cpp's quality profile reads it. The encoder's surface holds its own images (a Surface
                // Duo's took 11: 91 MB at 1080p, 41 MB at 720p), so a potato (an RG DS: under 1 GB, ~290 MB free in a game;
                // Potato Mode) gets 960x540 (23 MB), anything under 5 GB 720p, more (a Surface Duo, 6 GB) 1080p. Both screens
                // are 4:3 halves: 640x480 each on a potato (an RG DS's own screens), else 960x720.
                const long mb = total_memory_mb();
                const bool potato = getenv("BLITZ_LEAN") != nullptr || (mb > 0 && mb < 1500);
                const bool weak = potato || (mb > 0 && mb < 5000);
                if (layout == Layout::Stacked) { width = potato ? 640 : 960; height = potato ? 960 : 1440; }
                else if (layout == Layout::SideBySide) { width = potato ? 1280 : 1920; height = potato ? 480 : 720; }
                else { width = potato ? 960 : weak ? 1280 : 1920; height = potato ? 540 : weak ? 720 : 1080; }
            }

            bool open(const Config& c, std::string& error) override {
                config = c;
                const char* path = getenv("BLITZ_RECORD_PATH");
                surface_mode = path == nullptr || std::strcmp(path, "cpu") != 0;
                fd = ::open(c.path.c_str(), O_CREAT | O_TRUNC | O_RDWR, 0644);
                if (fd < 0) {
                    error = std::string("can't write the file: ") + strerror(errno);
                    return false;
                }
                if (!open_video(error) || !open_audio(error)) return false;
                muxer = AMediaMuxer_new(fd, AMEDIAMUXER_OUTPUT_FORMAT_MPEG_4);
                if (muxer == nullptr) {
                    error = "no MediaMuxer";
                    return false;
                }
                try {
                    if (!surface_mode) for (Slot& s : frames) s.pixels.resize((size_t)c.width * (size_t)c.height * 4);
                }
                catch (...) {
                    error = "no memory for the frames";
                    return false;
                }
                if (c.mic) fprintf(stderr, "[record] the microphone track isn't built yet (docs/RECORDER.md): recording without it\n");
                worker = std::thread([this] { run(); });
                blitz::recorder_ui::clip_started();  // the pill shows (BlitzRecorderPill), whoever started the clip
                return true;
            }

            void* input_window(const char* api) override {
                return surface_mode && input != nullptr && api != nullptr && std::strcmp(api, "Vulkan") == 0 ? input : nullptr;
            }

            void window_frame(MediaTime pts, int64_t queued_ns) override {
                std::lock_guard lock(mutex);
                if (closing) return;
                if (surface_frames.size() >= 64) surface_frames.pop_front();
                // A negative time: drawn while the clip was paused (the surface takes every frame): left out of the file.
                surface_frames.push_back({queued_ns / 1000, pts.value < 0 ? paused_frame : us_of(pts)});
            }

            // Resumed: the first frame after it a key frame, so nothing written leans on a frame from the pause left out.
            void set_paused(bool paused, int64_t, int64_t, int64_t) override {
                if (paused || !surface_mode || video_codec == nullptr) return;
                if (AMediaFormat* f = AMediaFormat_new()) {
                    AMediaFormat_setInt32(f, "request-sync", 0);  // MediaCodec.PARAMETER_KEY_REQUEST_SYNC_FRAME
                    AMediaCodec_setParameters(video_codec, f);
                    AMediaFormat_delete(f);
                }
            }

            void push_video_cpu(const uint8_t* bgra, int stride, MediaTime pts) override {
                std::unique_lock lock(mutex);
                if (closing) return;
                if (surface_mode) {
                    // The renderer couldn't draw to the surface (its log says why): this encoder takes nothing else.
                    if (dropped.fetch_add(1) == 0) fprintf(stderr, "[record] a read-back frame for an encoder set up for its surface: dropped (BLITZ_RECORD_PATH=cpu records this way)\n");
                    return;
                }
                Slot* free_slot = nullptr;
                for (Slot& s : frames) {
                    if (!s.full) { free_slot = &s; break; }
                }
                if (free_slot == nullptr) {
                    dropped++;
                    return;
                }
                lock.unlock();  // the slot's ours until full is set: the worker only reads full ones
                const size_t row = (size_t)config.width * 4;
                if ((size_t)stride == row) std::memcpy(free_slot->pixels.data(), bgra, row * (size_t)config.height);
                else for (int y = 0; y < config.height; y++) std::memcpy(free_slot->pixels.data() + row * (size_t)y, bgra + (size_t)stride * (size_t)y, row);
                lock.lock();
                free_slot->pts_us = us_of(pts);
                free_slot->full = true;
                order.push_back(int(free_slot - frames));
                wake.notify_one();
            }

            void push_audio(const float* interleaved, int count, MediaTime pts) override {
                if (count <= 0 || audio_codec == nullptr) return;
                AudioChunk chunk;
                chunk.pts = pts.value;
                chunk.pcm.resize((size_t)count * (size_t)config.audio_channels);
                for (size_t i = 0; i < chunk.pcm.size(); i++) chunk.pcm[i] = (int16_t)std::lround(std::clamp(interleaved[i], -1.0f, 1.0f) * 32767.0f);
                std::lock_guard lock(mutex);
                if (closing) return;
                if (audio_pending * 1000 > (int64_t)audio_pending_limit_ms * config.audio_rate) {
                    audio_dropped++;
                    return;
                }
                audio_pending += count;
                audio.push_back(std::move(chunk));
                wake.notify_one();
            }

            Stats stats() const override {
                Stats s;
                s.video_written = written.load();
                s.video_dropped = dropped.load();
                s.audio_dropped = audio_dropped.load();
                {
                    std::lock_guard lock(mutex);
                    s.queue_depth = (int)order.size() + (int)audio.size() + (int)surface_frames.size();
                }
                s.work_us = work_us.load();
                s.work_frames = work_frames.load();
                s.work_max_us = work_max_us.exchange(0);
                return s;
            }

            bool close(MediaTime end, std::string& error) override {
                (void)end;
                {
                    std::lock_guard lock(mutex);
                    closing = true;
                    wake.notify_all();
                }
                if (worker.joinable()) worker.join();
                bool ok = false;
                if (muxer_started) {
                    ok = AMediaMuxer_stop(muxer) == AMEDIA_OK;
                    if (!ok) error = "the muxer couldn't finish the file";
                    else if (!eos_video) error = "the encoder didn't finish in time (the end may be short)";
                }
                else {
                    error = "no frames came (is the game showing anything?)";
                }
                teardown();
                blitz::recorder_ui::clip_ended();  // the pill goes, unless the player brought it up
                if (!muxer_started) ::unlink(config.path.c_str());
                else if (ok && !discarding && (config.photos || gallery())) {
                    // Settings → Media's Clips to Gallery (on unless turned off), or BLITZ_RECORD_GALLERY=1.
                    const size_t slash = config.path.find_last_of('/');
                    const bool added = android_add_to_gallery(config.path, "video/mp4");
                    fprintf(stderr, "[record] gallery (Movies/New Blitz): %s %s\n", added ? "added" : "FAILED to add", config.path.substr(slash + 1).c_str());
                    blitz::post_status(added ? "Media: saved to Gallery" : "Media: not saved");
                }
                return ok;
            }

        private:
            static bool gallery() {
                const char* v = getenv("BLITZ_RECORD_GALLERY");
                return v != nullptr && v[0] == '1';
            }

            bool configure_video(const char* mime, int32_t color, bool profile) {
                AMediaFormat* f = AMediaFormat_new();
                const double pixels = double(config.width) * double(config.height) / (1920.0 * 1080.0);
                const bool hevc = config.codec == Codec::HEVC;
                const int kbps = config.video_kbps > 0 ? config.video_kbps : std::max(2000, int((hevc ? 5000.0 : 8000.0) * pixels));
                AMediaFormat_setString(f, AMEDIAFORMAT_KEY_MIME, mime);
                AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_WIDTH, config.width);
                AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_HEIGHT, config.height);
                AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_BIT_RATE, kbps * 1000);
                AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_FRAME_RATE, config.fps);
                AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_I_FRAME_INTERVAL, 2);
                AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_COLOR_FORMAT, color);
                AMediaFormat_setInt32(f, "max-bframes", 0);       // outputs in the order the frames went in (their times are matched in order)
                AMediaFormat_setInt32(f, "bitrate-mode", 1);     // VBR
                AMediaFormat_setInt32(f, "priority", 0);         // real time
                AMediaFormat_setInt32(f, "color-standard", 1);   // BT.709
                AMediaFormat_setInt32(f, "color-range", 2);      // limited
                AMediaFormat_setInt32(f, "color-transfer", 3);   // SDR video
                if (profile) {
                    AMediaFormat_setInt32(f, "profile", hevc ? 1 : 8);  // HEVC Main, AVC High
                    if (!hevc) AMediaFormat_setInt32(f, "level", 0x2000);  // AVC 4.2: 1080p at 60, any of our sizes at 30
                }
                const media_status_t st = AMediaCodec_configure(video_codec, f, nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
                AMediaFormat_delete(f);
                bitrate_kbps = kbps;
                return st == AMEDIA_OK;
            }

            bool open_video(std::string& error) {
                const char* mime = config.codec == Codec::HEVC ? "video/hevc" : "video/avc";
                video_codec = AMediaCodec_createEncoderByType(mime);
                if (video_codec == nullptr) {
                    error = std::string("no ") + mime + " encoder";
                    return false;
                }
                bool ok = false;
                std::vector<int32_t> colors = {color_yuv420_semiplanar, color_yuv420_planar, color_yuv420_flexible};
                if (surface_mode) colors.insert(colors.begin(), color_surface);
                for (int32_t color : colors) {
                    for (bool profile : {true, false}) {
                        if (configure_video(mime, color, profile)) {
                            if (color == color_surface) {
                                // The surface the renderer draws to; without one, byte buffers after all.
                                if (AMediaCodec_createInputSurface(video_codec, &input) != AMEDIA_OK || input == nullptr) {
                                    input = nullptr;
                                    fprintf(stderr, "[record] the encoder gave no input surface: the CPU path\n");
                                    AMediaCodec_delete(video_codec);
                                    video_codec = AMediaCodec_createEncoderByType(mime);
                                    if (video_codec == nullptr) {
                                        error = std::string("no ") + mime + " encoder";
                                        return false;
                                    }
                                    surface_mode = false;
                                    try {
                                        for (Slot& s : frames) s.pixels.resize((size_t)config.width * (size_t)config.height * 4);
                                    }
                                    catch (...) {
                                        error = "no memory for the frames";
                                        return false;
                                    }
                                    break;
                                }
                            }
                            ok = true;
                            used_profile = profile;
                            break;
                        }
                        AMediaCodec_delete(video_codec);  // a fresh one for the next try
                        video_codec = AMediaCodec_createEncoderByType(mime);
                        if (video_codec == nullptr) {
                            error = std::string("no ") + mime + " encoder";
                            return false;
                        }
                    }
                    if (ok) break;
                }
                if (!ok) {
                    error = "the encoder won't take " + std::to_string(config.width) + "x" + std::to_string(config.height) + " YUV 4:2:0";
                    return false;
                }
                y_stride = config.width;
                slice_height = config.height;
                int32_t color = color_yuv420_semiplanar;
                if (AMediaFormat* in = AMediaCodec_getInputFormat(video_codec)) {
                    int32_t v = 0;
                    if (AMediaFormat_getInt32(in, "stride", &v) && v >= config.width) y_stride = v;
                    if (AMediaFormat_getInt32(in, "slice-height", &v) && v >= config.height) slice_height = v;
                    if (AMediaFormat_getInt32(in, AMEDIAFORMAT_KEY_COLOR_FORMAT, &v)) color = v;
                    AMediaFormat_delete(in);
                }
                planar = color == color_yuv420_planar;
                if (surface_mode) planar = false;
                if (AMediaCodec_start(video_codec) != AMEDIA_OK) {
                    error = "the video encoder won't start";
                    return false;
                }
                char* codec_name = nullptr;
                std::string encoder = "MediaCodec";
                if (AMediaCodec_getName(video_codec, &codec_name) == AMEDIA_OK && codec_name != nullptr) {
                    encoder = codec_name;
                    AMediaCodec_releaseName(video_codec, codec_name);
                }
                const bool software = encoder.find("google") != std::string::npos || encoder.find("c2.android") != std::string::npos;
                char buf[256];
                std::snprintf(buf, sizeof buf, "MediaCodec %s%s, %s, %d kbit/s%s", encoder.c_str(), software ? " (software!)" : "",
                              surface_mode ? "its input surface" : planar ? "I420" : "NV12", bitrate_kbps, used_profile ? "" : ", its own profile");
                label = buf;
                if (!surface_mode && (y_stride != config.width || slice_height != config.height)) {
                    fprintf(stderr, "[record] encoder input: stride %d, slice height %d\n", y_stride, slice_height);
                }
                return true;
            }

            bool open_audio(std::string& error) {
                audio_codec = AMediaCodec_createEncoderByType("audio/mp4a-latm");
                if (audio_codec == nullptr) {
                    error = "no AAC encoder";
                    return false;
                }
                AMediaFormat* f = AMediaFormat_new();
                AMediaFormat_setString(f, AMEDIAFORMAT_KEY_MIME, "audio/mp4a-latm");
                AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_AAC_PROFILE, 2);  // LC
                AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_SAMPLE_RATE, config.audio_rate);
                AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_CHANNEL_COUNT, config.audio_channels);
                AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_BIT_RATE, 192000);
                AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_MAX_INPUT_SIZE, 16384);
                const media_status_t st = AMediaCodec_configure(audio_codec, f, nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
                AMediaFormat_delete(f);
                if (st != AMEDIA_OK || AMediaCodec_start(audio_codec) != AMEDIA_OK) {
                    error = "the AAC encoder won't start";
                    return false;
                }
                return true;
            }

            // AAC LC's AudioSpecificConfig for the core's rate and channels: the track's format, written out.
            AMediaFormat* audio_track_format() const {
                static const int rates[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
                int index = 3;
                for (int i = 0; i < 13; i++) if (rates[i] == config.audio_rate) index = i;
                const uint8_t csd[2] = {(uint8_t)((2 << 3) | (index >> 1)), (uint8_t)(((index & 1) << 7) | (config.audio_channels << 3))};
                AMediaFormat* f = AMediaFormat_new();
                AMediaFormat_setString(f, AMEDIAFORMAT_KEY_MIME, "audio/mp4a-latm");
                AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_SAMPLE_RATE, config.audio_rate);
                AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_CHANNEL_COUNT, config.audio_channels);
                AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_AAC_PROFILE, 2);
                AMediaFormat_setInt32(f, AMEDIAFORMAT_KEY_BIT_RATE, 192000);
                AMediaFormat_setBuffer(f, "csd-0", csd, sizeof csd);
                return f;
            }

            // The worker: frames converted and queued, audio queued, output into the muxer; at close, the ends of both
            // streams, then what's left drained (3 s at most).
            void run() {
                bool eos_sent = false;
                std::chrono::steady_clock::time_point eos_at;
                for (;;) {
                    int slot = -1;
                    bool have_audio = false, finishing = false;
                    {
                        std::unique_lock lock(mutex);
                        wake.wait_for(lock, std::chrono::milliseconds(5), [&] { return closing || !order.empty() || !audio.empty(); });
                        if (!order.empty()) slot = order.front();
                        have_audio = !audio.empty();
                        finishing = closing && order.empty() && audio.empty();
                    }
                    if (slot >= 0) feed_video(slot);
                    if (have_audio) feed_audio();
                    drain(video_codec, true);
                    drain(audio_codec, false);
                    if (finishing && !eos_sent) {
                        eos_sent = true;
                        eos_at = std::chrono::steady_clock::now();
                        if (surface_mode) {
                            if (AMediaCodec_signalEndOfInputStream(video_codec) != AMEDIA_OK) eos_video = true;
                        }
                        else {
                            send_eos(video_codec, last_video_us + 33333);
                        }
                        send_eos(audio_codec, last_audio_us);
                    }
                    if (eos_sent && ((eos_video && eos_audio) || std::chrono::steady_clock::now() - eos_at > std::chrono::seconds(3))) break;
                    if (eos_sent && !(eos_video && eos_audio)) std::this_thread::sleep_for(std::chrono::milliseconds(2));
                }
            }

            void feed_video(int slot) {
                const ssize_t index = AMediaCodec_dequeueInputBuffer(video_codec, 2000);
                if (index < 0) return;  // the encoder's busy: the frame waits (and the next may find no slot)
                const auto start = std::chrono::steady_clock::now();
                Slot& s = frames[slot];
                size_t capacity = 0;
                uint8_t* dst = AMediaCodec_getInputBuffer(video_codec, (size_t)index, &capacity);
                int slice = slice_height;
                size_t need = (size_t)y_stride * (size_t)slice * 3 / 2;
                if (need > capacity) {
                    slice = config.height;
                    need = (size_t)y_stride * (size_t)slice * 3 / 2;
                }
                if (dst != nullptr && need <= capacity) {
                    convert_bgra(s.pixels.data(), config.width * 4, config.width, config.height, dst, y_stride, slice, planar);
                    AMediaCodec_queueInputBuffer(video_codec, (size_t)index, 0, need, (uint64_t)s.pts_us, 0);
                    last_video_us = s.pts_us;
                }
                else {
                    AMediaCodec_queueInputBuffer(video_codec, (size_t)index, 0, 0, (uint64_t)s.pts_us, 0);
                    dropped++;
                }
                const uint64_t us = (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
                work_us += us;
                work_frames++;
                uint64_t old = work_max_us.load();
                while (us > old && !work_max_us.compare_exchange_weak(old, us)) {}
                std::lock_guard lock(mutex);
                s.full = false;
                order.pop_front();
            }

            void feed_audio() {
                for (int n = 0; n < 8; n++) {
                    const ssize_t index = AMediaCodec_dequeueInputBuffer(audio_codec, 0);
                    if (index < 0) return;
                    size_t capacity = 0;
                    uint8_t* dst = AMediaCodec_getInputBuffer(audio_codec, (size_t)index, &capacity);
                    std::unique_lock lock(mutex);
                    if (audio.empty() || dst == nullptr) {
                        lock.unlock();
                        AMediaCodec_queueInputBuffer(audio_codec, (size_t)index, 0, 0, 0, 0);
                        return;
                    }
                    AudioChunk& c = audio.front();
                    const size_t ch = (size_t)config.audio_channels;
                    const size_t left = c.pcm.size() / ch - c.used;
                    const size_t take = std::min(left, capacity / (ch * sizeof(int16_t)));
                    std::memcpy(dst, c.pcm.data() + c.used * ch, take * ch * sizeof(int16_t));
                    const int64_t pts_us = (c.pts + (int64_t)c.used) * 1000000 / config.audio_rate;
                    c.used += take;
                    audio_pending -= (int64_t)take;
                    if (c.used >= c.pcm.size() / ch) audio.pop_front();
                    lock.unlock();
                    AMediaCodec_queueInputBuffer(audio_codec, (size_t)index, 0, take * ch * sizeof(int16_t), (uint64_t)pts_us, 0);
                    last_audio_us = pts_us + (int64_t)take * 1000000 / config.audio_rate;
                }
            }

            void send_eos(AMediaCodec* codec, int64_t pts_us) {
                const ssize_t index = AMediaCodec_dequeueInputBuffer(codec, 100000);
                if (index >= 0) AMediaCodec_queueInputBuffer(codec, (size_t)index, 0, 0, (uint64_t)std::max<int64_t>(0, pts_us), AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                else if (codec == video_codec) eos_video = true;  // it won't take one: don't wait for its end
                else eos_audio = true;
            }

            void start_muxer(AMediaFormat* video_format) {
                video_track = AMediaMuxer_addTrack(muxer, video_format);
                AMediaFormat* af = audio_track_format();
                audio_track = AMediaMuxer_addTrack(muxer, af);
                AMediaFormat_delete(af);
                if (video_track < 0 || audio_track < 0 || AMediaMuxer_start(muxer) != AMEDIA_OK) {
                    fprintf(stderr, "[record] the muxer wouldn't start (tracks %zd, %zd)\n", video_track, audio_track);
                    return;
                }
                muxer_started = true;
                for (Packet& p : early_audio) AMediaMuxer_writeSampleData(muxer, (size_t)audio_track, p.data.data(), &p.info);
                early_audio.clear();
            }

            void drain(AMediaCodec* codec, bool video) {
                for (;;) {
                    AMediaCodecBufferInfo info{};
                    const ssize_t index = AMediaCodec_dequeueOutputBuffer(codec, &info, 0);
                    if (index == AMEDIACODEC_INFO_TRY_AGAIN_LATER) return;
                    if (index == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
                        if (video && !muxer_started) {
                            AMediaFormat* f = AMediaCodec_getOutputFormat(codec);
                            start_muxer(f);
                            AMediaFormat_delete(f);
                        }
                        continue;
                    }
                    if (index < 0) continue;  // output buffers changed
                    size_t size = 0;
                    uint8_t* data = AMediaCodec_getOutputBuffer(codec, (size_t)index, &size);
                    const bool config_data = (info.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG) != 0;
                    if (video && surface_mode && data != nullptr && info.size > 0 && !config_data) {
                        info.presentationTimeUs = surface_pts(info.presentationTimeUs);
                        if (info.presentationTimeUs == paused_frame) {  // drawn while paused
                            AMediaCodec_releaseOutputBuffer(codec, (size_t)index, false);
                            continue;
                        }
                    }
                    if (data != nullptr && info.size > 0 && !config_data) {
                        if (muxer_started) {
                            if (AMediaMuxer_writeSampleData(muxer, (size_t)(video ? video_track : audio_track), data + info.offset, &info) == AMEDIA_OK) {
                                if (video) written++;
                            }
                            else if (video) dropped++;
                            else audio_dropped++;
                        }
                        else if (!video && early_audio.size() < 256) {
                            Packet p;
                            p.data.assign(data + info.offset, data + info.offset + info.size);
                            p.info = info;
                            p.info.offset = 0;
                            early_audio.push_back(std::move(p));
                        }
                    }
                    if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) {
                        if (video) eos_video = true;
                        else eos_audio = true;
                    }
                    AMediaCodec_releaseOutputBuffer(codec, (size_t)index, false);
                }
            }

            // The core's time for an encoded frame, by the surface's own stamp: the frame queued at or just before it (one
            // the encoder dropped is passed over), else the next in order; always after the last one.
            int64_t surface_pts(int64_t stamp_us) {
                int64_t pts = -1;
                {
                    std::lock_guard lock(mutex);
                    while (surface_frames.size() >= 2 && surface_frames[1].first <= stamp_us + 1000) surface_frames.pop_front();
                    if (!surface_frames.empty()) {
                        const int64_t gap = stamp_us - surface_frames.front().first;
                        if (!told_stamp) {
                            told_stamp = true;
                            fprintf(stderr, "[record] encoder surface: its stamp is %+lld us from the queue time\n", (long long)gap);
                        }
                        pts = surface_frames.front().second;
                        surface_frames.pop_front();
                    }
                }
                if (pts == paused_frame) return paused_frame;
                if (pts < 0) pts = last_surface_pts + 33333;
                if (pts <= last_surface_pts) pts = last_surface_pts + 1;
                last_surface_pts = pts;
                return pts;
            }

            void teardown() {
                if (worker.joinable()) {
                    {
                        std::lock_guard lock(mutex);
                        closing = true;
                        wake.notify_all();
                    }
                    worker.join();
                }
                if (video_codec != nullptr) { AMediaCodec_stop(video_codec); AMediaCodec_delete(video_codec); video_codec = nullptr; }
                if (audio_codec != nullptr) { AMediaCodec_stop(audio_codec); AMediaCodec_delete(audio_codec); audio_codec = nullptr; }
                if (input != nullptr) { ANativeWindow_release(input); input = nullptr; }
                if (muxer != nullptr) { AMediaMuxer_delete(muxer); muxer = nullptr; }
                if (fd >= 0) { ::close(fd); fd = -1; }
                for (Slot& s : frames) std::vector<uint8_t>().swap(s.pixels);
            }

            Config config;
            std::string label = "MediaCodec";
            int fd = -1;
            AMediaCodec* video_codec = nullptr;
            AMediaCodec* audio_codec = nullptr;
            AMediaMuxer* muxer = nullptr;
            ssize_t video_track = -1, audio_track = -1;
            bool muxer_started = false;           // the worker's, until it's joined
            bool eos_video = false, eos_audio = false;
            int y_stride = 0, slice_height = 0, bitrate_kbps = 0;
            bool planar = false, used_profile = false;
            bool surface_mode = true;              // frames come to the encoder's input surface (else byte buffers)
            ANativeWindow* input = nullptr;
            void discard() override { discarding = true; }
            std::atomic<bool> discarding{false};  // the pill's trash: not into the gallery
            static constexpr int64_t paused_frame = INT64_MIN;  // surface_frames: a frame from a pause
            std::deque<std::pair<int64_t, int64_t>> surface_frames;  // (queued, the core's time) in us, oldest first
            int64_t last_surface_pts = -1;
            bool told_stamp = false;
            int64_t last_video_us = 0, last_audio_us = 0;
            std::vector<Packet> early_audio;

            mutable std::mutex mutex;             // the slots' full flags, order, audio, closing
            std::condition_variable wake;
            Slot frames[slots];
            std::deque<int> order;                // full slots, oldest first
            std::deque<AudioChunk> audio;
            int64_t audio_pending = 0;            // samples per channel in audio
            bool closing = false;
            std::thread worker;

            std::atomic<uint64_t> written{0}, dropped{0}, audio_dropped{0};
            std::atomic<uint64_t> work_us{0}, work_frames{0};
            mutable std::atomic<uint64_t> work_max_us{0};
        };
    }

    std::unique_ptr<Backend> make_platform_backend() { return std::make_unique<AndroidBackend>(); }
}
