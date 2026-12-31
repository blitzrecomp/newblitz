// Settings → Media (src/main/media.cpp): the hidden recorder's clips (docs/RECORDER.md "Media tab"). The tab only shows
// once a clip exists; the clip list opens from its Clips row. The platform's own bits (play, save to the camera roll,
// share) are small functions here, with the iPhone's in src/main/media_ios.mm.
#pragma once
#include <filesystem>
#include <functional>
#include <string>

namespace blitz {
    // The Clips row (config.cpp's route through firstrun.cpp) and the UI tick (firstrun.cpp builder_update).
    void media_open();
    void media_update();
    // Any thread: a clip was finished or deleted, so the tab's visibility and count are looked at again.
    void media_changed();
    void media_live_clips();  // the live command CLIPS (dev_input.cpp)
    // True where the recorder's clips can go to the camera roll by themselves: iOS (Photos) and Android (the gallery).
    bool media_can_save();
    // The "Clips to Photos" switch's value (Settings → Media; on unless turned off). False where there's no camera roll.
    bool media_auto_save();
    // The tab's other rows as set (the recorder's options, recorder.cpp options_from_env); `fallback` before it's built.
    bool media_setting_bool(const char* id, bool fallback);
    unsigned media_setting_choice(const char* id, unsigned fallback);

    // The recorder's pill (recorder_ui_ios.mm; live RECORD settings / back), any thread: the clip paused and Settings opened
    // on the Media tab (no clip being recorded: Settings → Media alone, Back closing it). Leaving Settings by any route, or media_recorder_back (the pill's Back: Settings closed too), resumes
    // it, with a toast if one of the recorder's rows was changed meanwhile (they're for the next clip). media_recorder_back
    // with no Settings trip just resumes a paused clip.
    void media_recorder_settings();
    void media_recorder_back();
    bool media_recorder_in_settings();
    // Settings is open (as the last UI tick saw it).
    bool media_settings_open();

    // Screenshots (capture.cpp): where they're saved (~/Pictures/New Blitz on a computer, the app's Screenshots folder on a
    // phone or the PS5; BLITZ_SHOTS_DIR wins), and that place as the player finds it ("Pictures/New Blitz").
    std::filesystem::path screenshots_folder();
    std::string screenshots_where();
    // F12, a controller's capture button, hotkey + ×, the live SHOT: the game's picture as a PNG (any thread, returns at once).
    void capture_screenshot();
    // Settings → Media's Screenshots row: the folder opened (a computer's file browser, a phone's Files app).
    void media_open_screenshots();

#if defined(BLITZ_IOS) || defined(__ANDROID__)
    // The system's share sheet with a PNG and a line of text (the champion screen's Share; media_ios.mm, platform_android.cpp).
    // Any thread. Phones only (BLITZ_HAS_SHARE_SHEET in blitz_platform.h).
    void share_image(const std::filesystem::path& png, const std::string& text);
#endif
#if defined(BLITZ_IOS)
    // media_ios.mm. done(ok, why) on any thread.
    void ios_save_image_to_photos(const std::string& path, std::function<void(bool ok, const std::string& why)> done);
    void ios_save_clip_to_photos(const std::string& path, std::function<void(bool ok, const std::string& why)> done);
    void ios_play_clip(const std::string& path);   // an AVPlayerViewController over the game's view
    void ios_share_clip(const std::string& path);  // the share sheet
#endif
}
