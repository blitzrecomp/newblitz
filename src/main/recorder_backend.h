#pragma once
// The recorder's encoder backends (docs/RECORDER.md). The core (recorder.cpp) owns start and stop, the clock, A/V sync,
// file naming and the [record] log; a backend only encodes and writes what it's handed, already timestamped. One per
// platform: Apple's AVFoundation (recorder_apple.mm, macOS and iOS), Android's MediaCodec + MediaMuxer
// (recorder_android.cpp) and Windows Media Foundation (recorder_windows.cpp), behind this same interface. No platform
// type crosses it: GPU surfaces are void*.
//
// Threads: open and close on the core's own; acquire_surface, push_surface and push_video_cpu on the renderer's present
// thread; push_audio on the audio thread. The core never
// calls a push before open has returned true, nor after close has begun.
#include <cstdint>
#include <memory>
#include <string>

namespace blitz::recorder {
    // A presentation time: value / scale seconds from the clip's start (video in 1/60 s, a VI; audio in samples).
    struct MediaTime {
        int64_t value = 0;
        int32_t scale = 1;
        double seconds() const { return scale > 0 ? double(value) / double(scale) : 0.0; }
    };

    enum class Codec { H264, HEVC };

    // The player's camera (a facecam), if the backend has one: its own clip beside the game's, on the same clock and
    // starting at the same moment (Clip), or drawn over the game's picture in a corner (PiP).
    enum class CameraMode { Off, Clip, PiP };
    // What's in the picture (BLITZ DS): the game's picture alone, or both screens, the upper's over the lower's or on its left.
    enum class Layout { Game = 0, Stacked = 1, SideBySide = 2 };

    struct Config {
        std::string path;           // the file to write (the backend's extension: .mov, .mp4)
        int width = 1920;           // the encoded picture; the game's is fitted in, letterboxed or pillarboxed
        int height = 1080;
        int fps = 30;               // what the encoder expects (the game shows 30 a second; times are each frame's own)
        Codec codec = Codec::H264;
        int video_kbps = 0;         // 0: the backend's choice for the size
        int audio_rate = 48000;     // game audio: float32, interleaved
        int audio_channels = 2;
        bool mic = false;           // a second audio track from the microphone, if the backend has one
        bool mic_voice_processing = false;  // the platform's voice processing on the mic (Apple: echo/noise; may duck the game)
        bool photos = false;        // also put the finished clip in the photo library (iOS), if the player allows it
        CameraMode camera = CameraMode::Off;
        std::string camera_path;    // Clip: the camera's own file (<clip>-cam.mov)
        float pip_size = 0.25f;     // PiP: its height, of the clip's
        int pip_corner = 3;         // PiP: 0 top left, 1 top right, 2 bottom left, 3 bottom right
        bool camera_preview = false;  // a small bubble on screen showing the camera (never in the clip unless PiP)
        bool fill = true;           // the game's picture covers the clip (Fill, Screen shape), or fits whole in it (Fit)
        bool mic_cleanup = true;    // the backend's own cleanup on the mic (Apple: high-pass, gate, leveller)
        int64_t clock_start_ns = 0; // the clip's time 0 on std::chrono::steady_clock (for the mic's own timestamps)
        Layout layout = Layout::Game;
    };

    // A surface the renderer draws one frame into on the GPU (the GPU path). native: the graphics API's texture
    // (MTLTexture* on Metal), BGRA8, render target usage; handle: the backend's own, given back to push_surface.
    struct GpuSurface {
        void* native = nullptr;
        void* handle = nullptr;
    };

    struct Stats {
        uint64_t video_written = 0;  // frames appended
        uint64_t video_dropped = 0;  // frames the encoder couldn't take
        uint64_t audio_dropped = 0;  // audio buffers it couldn't take
        int queue_depth = 0;         // frames and buffers handed over, not yet appended
        uint64_t mic_written = 0;    // microphone buffers appended (0 without the mic)
        uint64_t mic_dropped = 0;    // and those it couldn't take
        int64_t mic_drift_ms = 0;    // the mic's samples against its own timestamps, last buffer
        uint64_t camera_frames = 0;  // frames the camera gave (0 without it)
        uint64_t camera_written = 0; // Clip: written to its own file; PiP: drawn over the game's
        double overlay_gpu_ms = 0;   // PiP: the GPU's time per drawn frame, on average
        double overlay_cpu_ms = 0;   // PiP: the present thread's time per frame to set it up
        uint64_t work_us = 0;        // the backend's own time on its thread for the frames so far (Android: the colour convert), if it keeps it
        uint64_t work_frames = 0;
        uint64_t work_max_us = 0;    // the most one frame took since the last stats() (it starts again)
    };

    class Backend {
    public:
        virtual ~Backend() = default;
        virtual const char* name() const = 0;  // for the log: "AVFoundation on VideoToolbox"
        virtual const char* extension() const { return ".mov"; }  // the file's
        // The size when none was asked for: what the device can take without hurting play (by its memory, on a phone).
        virtual void default_size(Layout layout, int& width, int& height) const {
            width = layout == Layout::SideBySide ? 1920 : layout == Layout::Stacked ? 960 : 1920;
            height = layout == Layout::SideBySide ? 720 : layout == Layout::Stacked ? 1440 : 1080;
        }
        virtual bool open(const Config& config, std::string& error) = 0;

        // GPU path: false if the backend has none for this API ("Metal", "Vulkan", "D3D12"), or none is free now (the
        // frame is dropped). native_device: the renderer's device (MTLDevice* on Metal).
        virtual bool acquire_surface(const char* api, void* native_device, GpuSurface& out) { (void)api; (void)native_device; (void)out; return false; }
        virtual bool has_gpu_path(const char* api) const { (void)api; return false; }
        // The frame's in the surface and the GPU is done with it.
        virtual void push_surface(const GpuSurface& surface, MediaTime pts) { (void)surface; (void)pts; }
        // An acquired surface that won't be drawn.
        virtual void release_surface(const GpuSurface& surface) { (void)surface; }

        // Encoder surface path (Android): the encoder's own input surface (an ANativeWindow*), which the renderer draws
        // to as a swap chain of its own, or null if the backend takes frames another way. The backend keeps it; it's let go
        // at close. api: "Vulkan".
        virtual void* input_window(const char* api) { (void)api; return nullptr; }
        // That path: the frame at pts is going to the surface now (queued_ns, steady clock): the surface stamps it itself,
        // so the backend matches the encoder's output to this.
        virtual void window_frame(MediaTime pts, int64_t queued_ns) { (void)pts; (void)queued_ns; }

        // CPU path (every backend): BGRA, top row first, the backend's width x height.
        virtual void push_video_cpu(const uint8_t* bgra, int stride, MediaTime pts) = 0;

        // Game audio: frames of audio_channels floats at audio_rate, pts in samples (scale = audio_rate).
        virtual void push_audio(const float* interleaved, int frames, MediaTime pts) = 0;

        // Microphone, its own track: the backend captures it itself (it alone knows the platform's mic) once open with
        // config.mic, timestamped on the same clock; false if it can't (the clip goes on without).
        virtual bool mic_running() const { return false; }
        // The camera (config.camera): the backend captures it itself and either writes config.camera_path or draws it over
        // each frame it's handed before encoding it (the core sees neither); false if it can't (the clip goes on without).
        virtual bool camera_running() const { return false; }
        // Waiting on the system's permission prompt for it (the first clip with it on): the start toast says so, and the
        // backend toasts once it's on or refused.
        virtual bool mic_asking() const { return false; }
        virtual bool camera_asking() const { return false; }

        // Pause and resume (recorder::pause, the phone's recorder pill): with the core's lock held. While paused the core
        // pushes nothing (it drops what the renderer and audio hand it); the backend's own captures (the mic, the camera)
        // must stop too, and after it place everything paused_total_ns earlier (all the pauses so far, steady clock), as the
        // core does, so the file has no gap and every track keeps its sync. pause_began_ns / resumed_ns: steady clock.
        virtual void set_paused(bool paused, int64_t pause_began_ns, int64_t resumed_ns, int64_t paused_total_ns) {
            (void)paused; (void)pause_began_ns; (void)resumed_ns; (void)paused_total_ns;
        }
        // Live, for the clip being recorded (the pill): the mic's samples silenced from now (its track and the mix go on,
        // quiet), and the camera's picture left out from now (PiP not drawn in, the camera clip given no frames, the bubble
        // showing a placeholder). Neither stops the capture, so turning them back on is at once.
        virtual void set_mic_muted(bool muted) { (void)muted; }
        virtual void set_camera_hidden(bool hidden) { (void)hidden; }
        // The clip is being thrown away (recorder::discard; the core deletes its files after close): with the core's lock
        // held, before close. Nothing goes to the photo library or the gallery.
        virtual void discard() {}
        // Turned on mid-clip (the core's lock held): the mic from now, mixed into the game's track (no track of its own:
        // none can be added once writing's begun), asking for it if it must; the camera from now, drawn into the picture
        // (PiP), and its bubble if preview. False if the backend can't.
        virtual bool add_mic() { return false; }
        virtual bool add_camera(bool preview) { (void)preview; return false; }

        virtual Stats stats() const = 0;
        // The clip can't go on (the disk's full, the encoder stopped): true, and why. The core then ends it at once and tells
        // the player, rather than at the end of the game.
        virtual bool failure(std::string& why) const { (void)why; return false; }
        // Called at once when the clip is stopped (with the core's lock held; close follows on another thread): anything
        // that must happen before the caller goes on, such as iOS's background time for finishing the file.
        virtual void will_close() {}
        // Finishes the file: blocks until it's written. end: the clip's last moment (the last frame's end).
        virtual bool close(MediaTime end, std::string& error) = 0;
    };

    // This platform's backend, or null if there's none yet (RECORD then says so).
    std::unique_ptr<Backend> make_platform_backend();
    // The software encoder (recorder_soft.cpp), where it's built in (BLITZ_SOFT_RECORDER: the PS5).
    std::unique_ptr<Backend> make_soft_backend();
}
