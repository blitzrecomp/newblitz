#pragma once
// The recorder's controls on a phone's screen (recorder_ui_ios.mm on iOS; recorder_ui_android.cpp + BlitzRecorderPill.java on
// Android, the pill alone: hold, clip_started, clip_ended; docs/RECORDER.md "The bubble and the pill"):
// the camera's bubble (dragged, pinched, where it was left remembered) and the pill beside it while a clip is being
// recorded or about to be (record, pause, stop, trash; the mic and the camera for this clip; Settings → Media). UIKit over
// the game's view, so never in the clip. Called by the Apple backend (recorder_apple.mm) and recorder::hold.
namespace blitz::recorder_ui {
    // Any thread: the recorder's shortcut held (recorder::hold): the pill up (not recording yet), or put away, or, while
    // recording, the clip stopped and saved and the pill put away. False: no pill on this device (an Android TV, no touch
    // screen), and the caller starts or stops a clip itself.
    bool hold();
    // Any thread: a clip has started (the pill shows, with the buttons the clip has: the core is asked on the main thread).
    void clip_started();
    // Any thread: the clip is ending: the bubble and the pill go.
    void clip_ended();
    // Main thread: the camera's preview (an AVCaptureVideoPreviewLayer*) for the bubble; remove: that layer's bubble away
    // (only if the bubble still shows that layer).
    void set_preview_layer(void* layer);
    void remove_preview_layer(void* layer);
    // Any thread (the clip's camera starting): the pill's running camera preview, handed over at ● so the clip carries it
    // on: AVCaptureSession*, AVCaptureDevice*, AVCaptureVideoPreviewLayer*, each +1 (__bridge_transfer them). False if none.
    bool take_camera(void** session, void** device, void** layer);
}
