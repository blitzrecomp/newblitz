#pragma once
// The in-game recorder (docs/RECORDER.md), public as Creator Mode in 1.0.8: creators' clips. The game's own frames (30 a second, not the
// display's interpolated ones) without the UI over them, and the game's own audio, encoded on the hardware encoder.
// Started and stopped with the live command RECORD, BLITZ_RECORD=1 at launch, Ctrl+Option+F12 on a Mac, the hotkey + × held 2 s
// on a controller, or ☰ held 1.5 s on a phone's touch controls (docs/RECORDER.md; on no menu).
#include <cstddef>
#include <cstdint>
#include <string>

namespace blitz::recorder {
    struct Options {
        int width = 0, height = 0;   // 0: the platform's choice (1920x1080 on a Mac; an Android phone's by its memory)
        std::string codec = "h264";  // or "hevc"
        int video_kbps = 0;
        bool mic = false;
        bool mic_vp = false;   // voice processing on the mic (BLITZ_RECORD_MIC_VP=1)
        bool photos = false;   // the finished clip into Photos too (iOS, BLITZ_RECORD_PHOTOS=1)
        std::string camera = "off";  // the facecam: "off", "clip" (its own synced file) or "pip" (drawn over the game's)
        float pip_size = 0.25f;      // PiP's height, of the clip's (BLITZ_RECORD_PIP_SIZE)
        std::string pip_corner = "br";  // tl, tr, bl, br (BLITZ_RECORD_PIP_CORNER)
        bool camera_preview = false; // a bubble on screen showing the camera (BLITZ_RECORD_CAMERA_PREVIEW=1)
        std::string screens = "game";  // BLITZ DS: "game" (the picture alone), "stacked" or "side" (both screens)
        std::string picture = "match";  // the picture alone: "match" (a 16:9 or 4:3 clip as the game is drawn, filled), "fill" (covers a 16:9 clip), "fit" (whole, bars), "screen" (the clip the window's shape)
        bool mic_cleanup = true;       // Apple: high-pass, gate, leveller on the mic (BLITZ_RECORD_MIC_CLEANUP)
    };

    // Options from the environment, else from <recordings folder>/options.txt (the same names, one NAME=value a line; a
    // phone has no environment of its own): BLITZ_RECORD_SIZE=1280x720, BLITZ_RECORD_CODEC=hevc, BLITZ_RECORD_KBPS,
    // BLITZ_RECORD_MIC=1, BLITZ_RECORD_MIC_VP=1, BLITZ_RECORD_PHOTOS=1, BLITZ_RECORD_CAMERA=clip|pip,
    // BLITZ_RECORD_PIP_SIZE=0.25, BLITZ_RECORD_PIP_CORNER=br, BLITZ_RECORD_CAMERA_PREVIEW=1,
    // BLITZ_RECORD_SCREENS=game|stacked|side (BLITZ DS: both screens).
    Options options_from_env();
    // Where clips go: <app folder>/recordings; on iOS Documents/Recordings, which the Files app shows.
    std::string recordings_folder();
    bool start(const Options& options);
    void stop(const char* why);  // returns at once; the file's finished on a thread of its own
    void discard(const char* why);  // stop, and once finished delete the clip (and its -cam.mov); not into Photos
    void stop_clip(const char* why, bool throw_away);
    // The recording shortcut held (☰ 2 s, hotkey + × 2 s): on a touch screen it opens or closes the pill, or
    // stops and saves a clip being recorded; elsewhere it starts or stops a clip (toggle). who: for the log.
    void hold(const char* who);
    void toggle();
    // Creator Mode is offered here (an encoder: Apple, Android, Windows): the hold and Ctrl+Alt+F12 work, Settings → Media
    // shows its rows, its hint is given.
    bool available();
    // Windows (its encoder had never run on a real PC before 1.0.8): true the first time it's asked on this install (a
    // marker file in the app folder), for the one-time "not tested on Windows yet" note. Always false elsewhere. Any thread.
    bool windows_first_use();
    bool active();
    // The clip being recorded: its length so far (pauses left out) and whether it's paused. False without one. Any thread.
    bool clip_clock(double& seconds, bool& paused);
    // The clip being recorded has the game's picture alone, which On Air's score bug is drawn into: its size, and whether the
    // picture covers it (fill) or is fitted whole. False without a clip, or with both screens in it.
    bool game_clip(int& width, int& height, bool& fill);
    std::string current_clip();  // the file being recorded; "" without one. Any thread.
    std::string status();

    // Pause and resume (the phone's recorder pill, live RECORD pause / resume): any thread. While paused nothing is written
    // (no frames, no game sound, no mic, no camera); on resume every track goes on from where it paused (the paused time
    // is taken out of all their clocks), so the clip has no gap or frozen stretch. False when there's nothing to do.
    bool pause();
    bool resume();
    bool paused();
    // The clip being recorded, live (the pill; live RECORD mute / unmute / camoff / camon): the mic silenced from now,
    // the camera left out from now. Reset at each start. No-ops without a clip. Turned on in a clip that hasn't got it
    // (Apple): the mic starts now, mixed into the game's track; the camera starts now, drawn into the picture (PiP).
    void set_mic_muted(bool muted);
    bool mic_muted();
    void set_camera_hidden(bool hidden);
    bool camera_hidden();
    // The clip being recorded has a mic (asked for and allowed or being asked) / a camera / the camera's bubble on screen.
    bool clip_has_mic();
    bool clip_has_camera();
    bool clip_has_preview();

    // audio.cpp: game audio as it's queued for the device, float32 interleaved at rate, and when it'll be heard.
    bool audio_wanted();
    void audio_tap(const float* interleaved, size_t frames, int channels, int rate, int64_t hear_ns);

    void startup();         // main.cpp: BLITZ_RECORD=1 starts now
    void shutdown();        // main.cpp at quit: a clip being recorded is finished (blocks until it's written)
    void app_background();  // savestate.cpp: the game is about to hold; the clip ends cleanly
    // The last clip was ended by app_background (record_reminder.cpp: the rest of the game gets its own). Any thread.
    bool ended_in_background();
}
