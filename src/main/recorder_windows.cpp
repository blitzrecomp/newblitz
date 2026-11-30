// The recorder's encoder on Windows (recorder_backend.h, docs/RECORDER.md): Media Foundation's Sink Writer into an .mp4,
// H.264 (or HEVC) on the hardware encoder MFT when the machine has one (Media Foundation falls back to Microsoft's
// software encoder), with an AAC track of the game's audio.
//
// CPU path only: RT64 reads the picture back (BGRA, top row first) and the present thread copies it into a queue slot,
// nothing more. One worker thread turns BGRA into NV12 (BT.709, limited range: the encoder's own format, so no colour
// converter is left to Media Foundation's guess) and the game's float audio into 16-bit PCM (what the AAC encoder takes),
// and writes both streams in the order they came, so nothing here waits on the encoder but that thread. A frame that
// finds more than 6 waiting is dropped and counted.
//
// Times: the clip's first video frame is time 0 (audio before it is left out, the one straddling it is trimmed), in
// Media Foundation's 100 ns units. A jump forward in the audio (the core re-placed it after a gap) is filled with
// silence, so the audio track stays continuous and the muxer needn't guess.
//
// Not tested on a Windows machine yet (cross-compiled only); every Windows type stays in this file.
#include "recorder_backend.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <codecapi.h>
#include <strmif.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>
#include <vector>

namespace blitz::recorder {
    namespace {
        constexpr int max_queued_video = 6;     // frames waiting (BGRA copies) before the next is dropped
        constexpr int max_queued_audio = 400;   // buffers (about 10 ms each): seconds of sound, never reached in practice
        constexpr int64_t hns = 10000000;       // Media Foundation's time unit: 100 ns

        // A minimal COM smart pointer (no WRL in the cross-compile's SDK).
        template <class T>
        class Com {
        public:
            Com() = default;
            Com(const Com&) = delete;
            Com& operator=(const Com&) = delete;
            ~Com() { reset(); }
            void reset() {
                if (p != nullptr) p->Release();
                p = nullptr;
            }
            T** put() {
                reset();
                return &p;
            }
            T* get() const { return p; }
            T* operator->() const { return p; }
            explicit operator bool() const { return p != nullptr; }

        private:
            T* p = nullptr;
        };

        std::string hr_text(const char* what, HRESULT hr) {
            char buf[96];
            std::snprintf(buf, sizeof buf, "%s failed (0x%08lX)", what, (unsigned long)hr);
            return buf;
        }

        // The video processor isn't used: BT.709 limited-range NV12 from BGRA, two rows and two columns at a time.
        void bgra_to_nv12(const uint8_t* bgra, int width, int height, uint8_t* nv12) {
            uint8_t* y_plane = nv12;
            uint8_t* uv_plane = nv12 + size_t(width) * size_t(height);
            const size_t stride = size_t(width) * 4;
            for (int y = 0; y < height; y += 2) {
                const uint8_t* r0 = bgra + size_t(y) * stride;
                const uint8_t* r1 = r0 + stride;
                uint8_t* y0 = y_plane + size_t(y) * size_t(width);
                uint8_t* y1 = y0 + width;
                uint8_t* uv = uv_plane + size_t(y / 2) * size_t(width);
                for (int x = 0; x < width; x += 2) {
                    int sr = 0, sg = 0, sb = 0;
                    for (int k = 0; k < 4; k++) {
                        const uint8_t* px = (k < 2 ? r0 : r1) + size_t(x + (k & 1)) * 4;
                        const int b = px[0], g = px[1], r = px[2];
                        uint8_t* dst = (k < 2 ? y0 : y1) + x + (k & 1);
                        *dst = uint8_t(((47 * r + 157 * g + 16 * b + 128) >> 8) + 16);
                        sr += r;
                        sg += g;
                        sb += b;
                    }
                    const int r = (sr + 2) >> 2, g = (sg + 2) >> 2, b = (sb + 2) >> 2;
                    const int cb = ((-26 * r - 87 * g + 112 * b + 128) >> 8) + 128;
                    const int cr = ((112 * r - 102 * g - 10 * b + 128) >> 8) + 128;
                    uv[x] = uint8_t(std::clamp(cb, 16, 240));
                    uv[x + 1] = uint8_t(std::clamp(cr, 16, 240));
                }
            }
        }

        class WindowsBackend : public Backend {
        public:
            ~WindowsBackend() override { teardown(); }

            const char* name() const override { return label.c_str(); }
            const char* extension() const override { return ".mp4"; }

            bool open(const Config& c, std::string& error) override {
                config = c;
                label = "Media Foundation Sink Writer";
                const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                com_initialized = SUCCEEDED(co);  // S_FALSE counts: every success is balanced by CoUninitialize
                HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_FULL);
                if (FAILED(hr)) {
                    error = hr_text("MFStartup", hr);
                    teardown();
                    return false;
                }
                mf_started = true;

                const std::wstring path = std::filesystem::path(c.path).wstring();
                std::error_code ec;
                std::filesystem::remove(c.path, ec);

                Com<IMFAttributes> attrs;
                MFCreateAttributes(attrs.put(), 4);
                attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);  // the GPU's H.264 encoder if there is one
                attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);
                hr = MFCreateSinkWriterFromURL(path.c_str(), nullptr, attrs.get(), writer.put());
                if (FAILED(hr)) {
                    error = hr_text("MFCreateSinkWriterFromURL", hr);
                    teardown();
                    return false;
                }

                // Video: NV12 in, H.264 or HEVC out.
                const double pixels = double(c.width) * double(c.height) / (1920.0 * 1080.0);
                const int kbps = c.video_kbps > 0 ? c.video_kbps : std::max(2000, int((c.codec == Codec::HEVC ? 5000.0 : 8000.0) * pixels));
                {
                    Com<IMFMediaType> out;
                    MFCreateMediaType(out.put());
                    out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
                    out->SetGUID(MF_MT_SUBTYPE, c.codec == Codec::HEVC ? MFVideoFormat_HEVC : MFVideoFormat_H264);
                    out->SetUINT32(MF_MT_AVG_BITRATE, UINT32(kbps) * 1000u);
                    out->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
                    MFSetAttributeSize(out.get(), MF_MT_FRAME_SIZE, UINT32(c.width), UINT32(c.height));
                    MFSetAttributeRatio(out.get(), MF_MT_FRAME_RATE, UINT32(c.fps), 1);
                    MFSetAttributeRatio(out.get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
                    if (c.codec == Codec::H264) out->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
                    set_709(out.get());
                    hr = writer->AddStream(out.get(), &video_stream);
                    if (FAILED(hr)) {
                        error = hr_text("AddStream (video)", hr);
                        teardown();
                        return false;
                    }
                }
                {
                    Com<IMFMediaType> in;
                    MFCreateMediaType(in.put());
                    in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
                    in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
                    in->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
                    MFSetAttributeSize(in.get(), MF_MT_FRAME_SIZE, UINT32(c.width), UINT32(c.height));
                    MFSetAttributeRatio(in.get(), MF_MT_FRAME_RATE, UINT32(c.fps), 1);
                    MFSetAttributeRatio(in.get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
                    in->SetUINT32(MF_MT_DEFAULT_STRIDE, UINT32(c.width));  // top row first
                    set_709(in.get());
                    // The encoder's own settings: variable bit rate around the target, a key frame every 2 s, no B frames.
                    Com<IMFAttributes> enc;
                    MFCreateAttributes(enc.put(), 4);
                    enc->SetUINT32(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_PeakConstrainedVBR);
                    enc->SetUINT32(CODECAPI_AVEncCommonMeanBitRate, UINT32(kbps) * 1000u);
                    enc->SetUINT32(CODECAPI_AVEncMPVGOPSize, UINT32(c.fps * 2));
                    enc->SetUINT32(CODECAPI_AVEncMPVDefaultBPictureCount, 0);
                    hr = writer->SetInputMediaType(video_stream, in.get(), enc.get());
                    if (FAILED(hr)) {
                        error = hr_text(c.codec == Codec::HEVC ? "the video encoder (HEVC needs Microsoft's HEVC extension or a GPU that has it)" : "the video encoder", hr);
                        teardown();
                        return false;
                    }
                }

                // Audio: 16-bit PCM in, AAC out at 192 kbit/s. If it can't be set up the clip goes on without sound.
                {
                    Com<IMFMediaType> out;
                    MFCreateMediaType(out.put());
                    out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                    out->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
                    out->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
                    out->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, UINT32(c.audio_rate));
                    out->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, UINT32(c.audio_channels));
                    out->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000);  // 192 kbit/s
                    out->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);                // raw AAC, as MP4 wants
                    out->SetUINT32(MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x29);
                    Com<IMFMediaType> in;
                    MFCreateMediaType(in.put());
                    in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
                    in->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
                    in->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
                    in->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, UINT32(c.audio_rate));
                    in->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, UINT32(c.audio_channels));
                    in->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, UINT32(c.audio_channels) * 2);
                    in->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, UINT32(c.audio_rate) * UINT32(c.audio_channels) * 2);
                    DWORD stream = 0;
                    if (SUCCEEDED(writer->AddStream(out.get(), &stream)) && SUCCEEDED(writer->SetInputMediaType(stream, in.get(), nullptr))) {
                        audio_stream = stream;
                        have_audio = true;
                    }
                    else {
                        std::fprintf(stderr, "[record] the AAC encoder isn't available: recording without sound\n");
                    }
                }

                hr = writer->BeginWriting();
                if (FAILED(hr)) {
                    error = hr_text("BeginWriting", hr);
                    teardown();
                    return false;
                }
                label = "Media Foundation Sink Writer, " + encoder_description();
                if (c.mic) std::fprintf(stderr, "[record] the microphone track isn't built yet (docs/RECORDER.md): recording without it\n");
                worker = std::thread([this] { run(); });
                return true;
            }

            void push_video_cpu(const uint8_t* bgra, int stride, MediaTime pts) override {
                Job job;
                {
                    std::lock_guard lock(mutex);
                    if (failed || closing) return;
                    if (video_depth >= max_queued_video) {
                        dropped++;
                        return;
                    }
                    if (!free_frames.empty()) {
                        job.data = std::move(free_frames.back());
                        free_frames.pop_back();
                    }
                    video_depth++;
                }
                const size_t row = size_t(config.width) * 4;
                job.data.resize(row * size_t(config.height));
                for (int y = 0; y < config.height; y++) std::memcpy(job.data.data() + row * size_t(y), bgra + size_t(stride) * size_t(y), row);
                if (!video_started) {  // the clip's time 0 (the core calls push_video_cpu and push_audio one at a time)
                    video_started = true;
                    origin_pts = pts;
                }
                job.video = true;
                job.time = scale_to_hns(pts.value, pts.scale) - scale_to_hns(origin_pts.value, origin_pts.scale);
                enqueue(std::move(job));
            }

            void push_audio(const float* interleaved, int frames, MediaTime pts) override {
                if (!have_audio || !video_started || frames <= 0 || pts.scale != config.audio_rate) return;  // before the first frame: not in the clip
                const int ch = config.audio_channels;
                // The clip's time 0 in samples; what's before it is cut, a jump forward is silence.
                const int64_t zero = int64_t(double(origin_pts.value) / double(origin_pts.scale) * double(config.audio_rate) + 0.5);
                int64_t start = pts.value - zero;
                int skip = 0;
                if (start < 0) {
                    skip = int(std::min<int64_t>(-start, frames));
                    start += skip;
                }
                if (skip >= frames) return;
                const int n = frames - skip;
                if (!audio_placed) {
                    audio_placed = true;
                    audio_next = start;
                }
                if (start < audio_next) {  // overlaps what's written (the core never does this; cut the front)
                    const int cut = int(std::min<int64_t>(audio_next - start, n));
                    if (cut >= n) return;
                    skip += cut;
                    start += cut;
                }
                const int count = frames - skip;
                {
                    std::lock_guard lock(mutex);
                    if (failed || closing) return;
                    if (audio_depth >= max_queued_audio) {
                        audio_dropped++;
                        return;
                    }
                    audio_depth++;
                }
                Job gap;
                const int64_t silent = start - audio_next;
                if (silent > 0) {
                    const int64_t capped = std::min<int64_t>(silent, int64_t(config.audio_rate) * 10);
                    gap.audio = true;
                    gap.time = audio_next * hns / config.audio_rate;
                    gap.duration = capped * hns / config.audio_rate;
                    gap.data.assign(size_t(capped) * size_t(ch) * 2, 0);
                    {
                        std::lock_guard lock(mutex);
                        audio_depth++;
                    }
                    enqueue(std::move(gap));
                }
                Job job;
                job.audio = true;
                job.time = start * hns / config.audio_rate;
                job.duration = int64_t(count) * hns / config.audio_rate;
                job.data.resize(size_t(count) * size_t(ch) * 2);
                int16_t* out = reinterpret_cast<int16_t*>(job.data.data());
                const float* in = interleaved + size_t(skip) * size_t(ch);
                for (size_t i = 0, total = size_t(count) * size_t(ch); i < total; i++) {
                    const float v = std::clamp(in[i], -1.0f, 1.0f);
                    out[i] = int16_t(v * 32767.0f);
                }
                audio_next = start + count;
                enqueue(std::move(job));
            }

            Stats stats() const override {
                Stats s;
                s.video_written = written.load();
                s.video_dropped = dropped.load();
                s.audio_dropped = audio_dropped.load();
                s.queue_depth = video_depth_atomic.load();
                return s;
            }

            bool close(MediaTime end, std::string& error) override {
                (void)end;  // the last frame lasts the frame time the writer was given
                {
                    std::lock_guard lock(mutex);
                    closing = true;
                }
                wake.notify_all();
                if (worker.joinable()) worker.join();  // drains what's queued
                bool ok = false;
                if (!writer) {
                    error = "no writer";
                }
                else if (failed) {
                    error = fail_text.empty() ? "a write failed" : fail_text;
                    writer.reset();  // abandoned: the file's whatever was written
                }
                else if (written.load() == 0) {
                    writer.reset();
                    std::error_code ec;
                    std::filesystem::remove(config.path, ec);
                    error = "no frames came (is the game showing anything?)";
                }
                else {
                    const HRESULT hr = writer->Finalize();  // blocks until the file is complete
                    if (FAILED(hr)) error = hr_text("Finalize", hr);
                    else ok = true;
                    writer.reset();
                }
                teardown();
                return ok;
            }

        private:
            struct Job {
                bool video = false;
                bool audio = false;
                int64_t time = 0;      // 100 ns from the clip's start
                int64_t duration = 0;  // audio only
                std::vector<uint8_t> data;  // video: BGRA, tight rows; audio: 16-bit PCM
            };

            static int64_t scale_to_hns(int64_t value, int32_t scale) {
                return scale > 0 ? value * hns / scale : 0;
            }

            static void set_709(IMFMediaType* t) {
                t->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
                t->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
                t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
                t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
            }

            // Which encoder the writer ended up with (hardware has a URL attribute): for the [record] start line.
            std::string encoder_description() {
                std::string codec = config.codec == Codec::HEVC ? "HEVC" : "H.264";
                Com<IMFSinkWriterEx> ex;
                if (writer && SUCCEEDED(writer->QueryInterface(__uuidof(IMFSinkWriterEx), reinterpret_cast<void**>(ex.put())))) {
                    for (DWORD i = 0;; i++) {
                        GUID category{};
                        Com<IMFTransform> mft;
                        if (FAILED(ex->GetTransformForStream(video_stream, i, &category, mft.put())) || !mft) break;
                        if (category != MFT_CATEGORY_VIDEO_ENCODER) continue;
                        Com<IMFAttributes> a;
                        if (FAILED(mft->GetAttributes(a.put())) || !a) return codec + " encoder (unknown)";
                        UINT32 len = 0;
                        std::string result = codec + (a->GetStringLength(MFT_ENUM_HARDWARE_URL_Attribute, &len) == S_OK ? " hardware encoder" : " software encoder");
                        if (SUCCEEDED(a->GetStringLength(MFT_FRIENDLY_NAME_Attribute, &len)) && len > 0) {
                            std::vector<wchar_t> w(size_t(len) + 1);
                            if (SUCCEEDED(a->GetString(MFT_FRIENDLY_NAME_Attribute, w.data(), UINT32(w.size()), nullptr))) {
                                char narrow[128] = {};
                                WideCharToMultiByte(CP_UTF8, 0, w.data(), -1, narrow, int(sizeof narrow) - 1, nullptr, nullptr);
                                result += std::string(" (") + narrow + ")";
                            }
                        }
                        return result;
                    }
                }
                return codec;
            }

            void enqueue(Job&& job) {
                {
                    std::lock_guard lock(mutex);
                    if (job.video) video_depth_atomic = video_depth;
                    queue.push_back(std::move(job));
                }
                wake.notify_one();
            }

            void run() {
                const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                for (;;) {
                    Job job;
                    {
                        std::unique_lock lock(mutex);
                        wake.wait(lock, [this] { return !queue.empty() || closing; });
                        if (queue.empty()) break;  // closing and drained
                        job = std::move(queue.front());
                        queue.pop_front();
                    }
                    const bool ok = job.video ? write_video(job) : write_audio(job);
                    std::lock_guard lock(mutex);
                    if (job.video) {
                        video_depth--;
                        video_depth_atomic = video_depth;
                        free_frames.push_back(std::move(job.data));
                        if (free_frames.size() > 4) free_frames.erase(free_frames.begin());
                    }
                    else {
                        audio_depth--;
                    }
                    (void)ok;
                }
                if (SUCCEEDED(co)) CoUninitialize();
            }

            bool write_video(Job& job) {
                if (failed) return false;
                const size_t nv12_bytes = size_t(config.width) * size_t(config.height) * 3 / 2;
                Com<IMFMediaBuffer> buffer;
                HRESULT hr = MFCreateMemoryBuffer(DWORD(nv12_bytes), buffer.put());
                if (FAILED(hr)) return fail("MFCreateMemoryBuffer", hr);
                BYTE* dst = nullptr;
                hr = buffer->Lock(&dst, nullptr, nullptr);
                if (FAILED(hr)) return fail("buffer lock", hr);
                bgra_to_nv12(job.data.data(), config.width, config.height, dst);
                buffer->Unlock();
                buffer->SetCurrentLength(DWORD(nv12_bytes));
                Com<IMFSample> sample;
                MFCreateSample(sample.put());
                sample->AddBuffer(buffer.get());
                sample->SetSampleTime(job.time);
                sample->SetSampleDuration(hns / config.fps);
                hr = writer->WriteSample(video_stream, sample.get());
                if (FAILED(hr)) return fail("WriteSample (video)", hr);
                written++;
                return true;
            }

            bool write_audio(Job& job) {
                if (failed) return false;
                Com<IMFMediaBuffer> buffer;
                HRESULT hr = MFCreateMemoryBuffer(DWORD(job.data.size()), buffer.put());
                if (FAILED(hr)) { audio_dropped++; return false; }
                BYTE* dst = nullptr;
                if (FAILED(buffer->Lock(&dst, nullptr, nullptr))) { audio_dropped++; return false; }
                std::memcpy(dst, job.data.data(), job.data.size());
                buffer->Unlock();
                buffer->SetCurrentLength(DWORD(job.data.size()));
                Com<IMFSample> sample;
                MFCreateSample(sample.put());
                sample->AddBuffer(buffer.get());
                sample->SetSampleTime(job.time);
                sample->SetSampleDuration(job.duration);
                hr = writer->WriteSample(audio_stream, sample.get());
                if (FAILED(hr)) { audio_dropped++; return false; }  // a lost audio buffer isn't the clip's end
                return true;
            }

            bool fail(const char* what, HRESULT hr) {
                std::lock_guard lock(mutex);
                if (!failed) {
                    failed = true;
                    fail_text = hr_text(what, hr);
                    std::fprintf(stderr, "[record] %s: the clip stops here\n", fail_text.c_str());
                }
                return false;
            }

            void teardown() {
                if (worker.joinable()) {
                    {
                        std::lock_guard lock(mutex);
                        closing = true;
                    }
                    wake.notify_all();
                    worker.join();
                }
                writer.reset();
                if (mf_started) MFShutdown();
                mf_started = false;
                if (com_initialized) CoUninitialize();
                com_initialized = false;
            }

            Config config;
            std::string label;
            bool com_initialized = false;
            bool mf_started = false;
            Com<IMFSinkWriter> writer;
            DWORD video_stream = 0, audio_stream = 0;
            bool have_audio = false;

            // Under the core's lock (the push calls are serialized): the clip's time 0 and the audio's place.
            bool video_started = false;
            MediaTime origin_pts;
            bool audio_placed = false;
            int64_t audio_next = 0;  // samples from the clip's start

            std::mutex mutex;  // the queue and what's below
            std::condition_variable wake;
            std::deque<Job> queue;
            std::vector<std::vector<uint8_t>> free_frames;
            int video_depth = 0, audio_depth = 0;
            bool closing = false;
            bool failed = false;
            std::string fail_text;
            std::thread worker;
            std::atomic<int> video_depth_atomic{0};
            std::atomic<uint64_t> written{0}, dropped{0}, audio_dropped{0};
        };
    }

    std::unique_ptr<Backend> make_platform_backend() { return std::make_unique<WindowsBackend>(); }
}
