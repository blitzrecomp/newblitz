// The recorder's controls on an iPhone's screen (recorder_ui.h, docs/RECORDER.md "The bubble and the pill"). UIKit over
// the game's view (SDL's), so never in the clip: RT64 draws the clip's picture before anything is put over it.
//
// - The pill: brought up by the recorder's shortcut held (☰ 3 s, hotkey + Select 3 s: recorder::hold), not recording yet.
//   Before a clip: ● Record, Mic and Camera (whether this clip uses them, over Settings → Media's rows for this clip
//   only), the gear (Settings → Media) and ✕. While recording: ⏸ Pause / ▶ Resume, ■ Stop (saved), 🗑 Trash (asks first,
//   then the clip's thrown away), Mic and Camera live (muted, off), the gear (the clip paused, Settings → Media; the pill
//   a Back button). The shortcut held again puts it away, or, while recording, stops and saves (and puts it away).
// - The camera, before a clip: with Camera on in the pill, the front camera runs and the bubble shows it at once (to frame
//   yourself, see it's upright); nothing's recorded. ● hands that running camera to the clip (recorder_apple.mm
//   CameraTrack::adopt adds its frames' output to the session: no restart); Camera off, ✕ or the hold stop it.
// - The bubble and the pill are one unit (team, round 3): the pill right under the bubble (over it if there's no room
//   below), as wide as it, never over its picture; its buttons the bubble's width / 6.6 (26-44 pt), the icons to match.
//   A finger on either drags the unit, a pinch on either sizes it. The pill alone (no bubble) is pinched the same way.
// - Two remembered spots (NSUserDefaults), one for when the touch controls are what's played with and one for a
//   controller (touch_controls_touch_mode): the unit's place and size, and the pill alone's. By default on the right,
//   below the top row of the touch controls, moved left until neither the bubble nor the pill covers one of them
//   (touch_controls_overlap); with a controller, on the right.
//
// A touch on the bubble or the pill goes no further (the touch controls never see it); everywhere else the overlay lets
// touches through to the game. Everything here is on the main thread but take_camera; the core is asked what the clip
// has 4 times a second (live RECORD commands change it too).
#import <AVFoundation/AVFoundation.h>
#import <UIKit/UIKit.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <initializer_list>
#include <mutex>
#include <string>

#include "blitz_media.h"
#include "recorder.h"
#include "recorder_ui.h"

namespace blitz {
    void post_status(const std::string& msg);                      // notices.cpp: a toast
    void touch_controls_right_band(float* top, float* bottom);     // touch_controls.cpp: in units of the screen's height
    bool touch_controls_touch_mode();                              // the player's on the touch controls (menus aside)
    bool touch_controls_overlap(float x0, float y0, float x1, float y1);  // fractions of the screen
}

namespace {
    constexpr CGFloat min_button = 26, max_button = 44;
    constexpr CGFloat max_bubble = 0.45, default_bubble_w = 0.483;  // of the screen's height (190 pt wide on a 15 Pro)
    constexpr CGFloat per_button = 6.6;  // the bubble's width / this: the button size (6 buttons, their gaps and ends: as wide as it)
    // Each mode's spot: {bx, by, bh: the bubble's centre and height; px, py, ps: the pill alone's centre and button size;
    // b, p: set}, fractions of the screen (ps in points).
    NSString* const spot_keys[2] = {@"BlitzRecorderUnitController", @"BlitzRecorderUnitTouch"};

    int64_t steady_ms() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
}

// Touches on it stop here: the game's view behind would take them as the touch controls' fingers.
@interface BlitzRecSwallow : UIView
@end
@implementation BlitzRecSwallow
- (void)touchesBegan:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {}
- (void)touchesMoved:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {}
- (void)touchesEnded:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {}
- (void)touchesCancelled:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {}
@end

// The camera's bubble: the preview filling it, or a placeholder while the camera's off for the clip.
@interface BlitzRecBubble : BlitzRecSwallow
@property(nonatomic, strong) AVCaptureVideoPreviewLayer* preview;
@property(nonatomic, strong) UIImageView* placeholder;
@end
@implementation BlitzRecBubble
- (void)layoutSubviews {
    [super layoutSubviews];
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    self.preview.frame = self.bounds;
    [CATransaction commit];
    self.layer.cornerRadius = self.bounds.size.height * 0.12;
    self.placeholder.frame = self.bounds;
}
@end

// The pill: its shown buttons in a row, centred, each `size` square (Back wider).
@interface BlitzRecPill : BlitzRecSwallow
@property(nonatomic) CGFloat size;
@property(nonatomic, weak) UIButton* wide;
@end
@implementation BlitzRecPill
- (void)layoutSubviews {
    [super layoutSubviews];
    const CGFloat s = self.size, gap = s * 0.06;
    CGFloat total = 0;
    int n = 0;
    for (UIView* v in self.subviews) {
        if (v.hidden) continue;
        total += v == self.wide ? s * 3.0 : s;
        n++;
    }
    total += gap * std::max(0, n - 1);
    CGFloat x = (self.bounds.size.width - total) / 2;
    for (UIView* v in self.subviews) {
        if (v.hidden) continue;
        const CGFloat w = v == self.wide ? s * 3.0 : s;
        v.frame = CGRectMake(x, (self.bounds.size.height - s) / 2, w, s);
        x += w + gap;
    }
    self.layer.cornerRadius = self.bounds.size.height / 2;
}
@end

namespace {
    void place();
}

// The whole screen; only its bubble and pill take touches.
@interface BlitzRecOverlay : UIView
@end
@implementation BlitzRecOverlay
- (BOOL)pointInside:(CGPoint)point withEvent:(UIEvent*)event {
    for (UIView* v in self.subviews) {
        if (!v.hidden && v.alpha > 0.01 && CGRectContainsPoint(v.frame, point)) return YES;
    }
    return NO;
}
- (void)layoutSubviews {
    [super layoutSubviews];
    place();
}
@end

@interface BlitzRecActions : NSObject
- (void)record;
- (void)stop;
- (void)trash;
- (void)mic;
- (void)micModes:(UILongPressGestureRecognizer*)g;
- (void)camera;
- (void)settings;
- (void)back;
- (void)close;
- (void)pan:(UIPanGestureRecognizer*)g;
- (void)pinch:(UIPinchGestureRecognizer*)g;
@end

namespace {
    struct Spot {
        bool bubble_set = false, pill_set = false;
        CGFloat bx = 0, by = 0, bh = 0, px = 0, py = 0, ps = 0;
    };

    struct UI {
        BlitzRecOverlay* overlay = nil;
        BlitzRecBubble* bubble = nil;  // with the camera's preview (the clip's, or the pill's before a clip)
        BlitzRecPill* pill = nil;
        UIButton* rec = nil;    // ● Record, or ⏸ / ▶ while recording
        UIButton* stop = nil;
        UIButton* trash = nil;
        UIButton* mic = nil;
        UIButton* cam = nil;
        UIButton* gear = nil;
        UIButton* close = nil;  // ✕, before a clip
        UIButton* back = nil;   // the Settings trip
        NSTimer* timer = nil;
        BlitzRecActions* actions = nil;
        bool open = false;      // the player brought the pill up (the shortcut held); a clip shows it anyway
        bool want_mic = false, want_cam = false;  // before a clip: this clip's, from Settings → Media until changed here
        bool settings_seen = false;  // before a clip, Settings was open (its rows read again once it's closed)
        bool asking = false;    // the trash's question is up
        bool seen_active = false;  // this overlay has seen its clip recording (until then a start may be on its way)
        bool loaded = false;
        Spot spots[2];          // 0 a controller, 1 the touch controls
        int mode = -1;
        bool told = false;
        int state = -1;         // what refresh last showed
        CGFloat icon_size = 0;  // the buttons' size their icons were made for
    } ui;

    // The pill's camera before a clip (main thread), and the one handed over at ● (any thread, under hand_mutex).
    struct IdleCamera {
        AVCaptureSession* session = nil;
        AVCaptureDevice* device = nil;
        AVCaptureVideoPreviewLayer* layer = nil;
        AVCaptureDeviceRotationCoordinator* rotation = nil;
        bool starting = false, asking = false;
    } idle;
    std::mutex hand_mutex;
    AVCaptureSession* hand_session = nil;
    AVCaptureDevice* hand_device = nil;
    AVCaptureVideoPreviewLayer* hand_layer = nil;
    int64_t hand_since = 0;

    dispatch_queue_t camera_queue() {
        static dispatch_queue_t q = dispatch_queue_create("blitz.recorder.pill-camera", DISPATCH_QUEUE_SERIAL);
        return q;
    }

    Spot& spot() { return ui.spots[ui.mode == 1 ? 1 : 0]; }

    void load() {
        if (ui.loaded) return;
        ui.loaded = true;
        NSUserDefaults* d = [NSUserDefaults standardUserDefaults];
        for (int m = 0; m < 2; m++) {
            NSDictionary* s = [d dictionaryForKey:spot_keys[m]];
            Spot& sp = ui.spots[m];
            sp.bubble_set = [s[@"b"] boolValue];
            sp.pill_set = [s[@"p"] boolValue];
            sp.bx = [s[@"bx"] doubleValue];
            sp.by = [s[@"by"] doubleValue];
            sp.bh = [s[@"bh"] doubleValue];
            sp.px = [s[@"px"] doubleValue];
            sp.py = [s[@"py"] doubleValue];
            sp.ps = [s[@"ps"] doubleValue];
        }
    }

    void save() {
        const int m = ui.mode == 1 ? 1 : 0;
        const Spot& sp = ui.spots[m];
        [[NSUserDefaults standardUserDefaults] setObject:@{@"b": @(sp.bubble_set), @"p": @(sp.pill_set), @"bx": @(sp.bx), @"by": @(sp.by), @"bh": @(sp.bh),
                                                           @"px": @(sp.px), @"py": @(sp.py), @"ps": @(sp.ps)} forKey:spot_keys[m]];
    }

    // Before a clip: the Mic and Camera buttons start as Settings → Media (and BLITZ_RECORD_*, options.txt) have them.
    void load_wants() {
        const blitz::recorder::Options o = blitz::recorder::options_from_env();
        ui.want_mic = o.mic;
        ui.want_cam = o.camera != "off";
        ui.state = -1;
    }

    // The pill for buttons of size s: its height, and the width its shown buttons need.
    CGFloat pill_height(CGFloat s) { return s + 2 * std::max<CGFloat>(3, s * 0.14); }
    CGFloat content_width(CGFloat s) {
        if (ui.back != nil && !ui.back.hidden) return s * 3.0 + 2 * std::max<CGFloat>(3, s * 0.14);
        int n = 0;
        for (UIButton* b : {ui.rec, ui.stop, ui.trash, ui.mic, ui.cam, ui.gear, ui.close}) {
            if (b != nil && !b.hidden) n++;
        }
        n = std::max(n, 1);
        return n * s + (n - 1) * s * 0.06 + 2 * std::max<CGFloat>(3, s * 0.14);
    }
    CGFloat button_for(CGFloat bubble_w) { return std::clamp(bubble_w / per_button, min_button, max_button); }

    // Moved by (dx, dy) so that r is inside bounds (4 pt in).
    CGPoint keep_on_screen(CGRect r, CGRect bounds) {
        const CGRect in = CGRectInset(bounds, 4, 4);
        CGFloat dx = 0, dy = 0;
        if (CGRectGetMaxX(r) > CGRectGetMaxX(in)) dx = CGRectGetMaxX(in) - CGRectGetMaxX(r);
        if (CGRectGetMinX(r) + dx < CGRectGetMinX(in)) dx = CGRectGetMinX(in) - CGRectGetMinX(r);
        if (CGRectGetMaxY(r) > CGRectGetMaxY(in)) dy = CGRectGetMaxY(in) - CGRectGetMaxY(r);
        if (CGRectGetMinY(r) + dy < CGRectGetMinY(in)) dy = CGRectGetMinY(in) - CGRectGetMinY(r);
        return CGPointMake(dx, dy);
    }

    // The pill on the bubble b, for buttons of size s: right under it, or right over it (above), as wide as it (or as its
    // buttons need, at the smallest), centred on it.
    CGRect attached_pill(CGRect b, CGFloat s, bool above) {
        const CGFloat w = std::max(b.size.width, content_width(s)), h = pill_height(s), gap = 3;
        return CGRectMake(CGRectGetMidX(b) - w / 2, above ? CGRectGetMinY(b) - gap - h : CGRectGetMaxY(b) + gap, w, h);
    }

    void size_buttons(CGFloat s) {
        if (std::fabs(s - ui.icon_size) < 0.5) return;
        ui.icon_size = s;
        for (UIButton* b : {ui.rec, ui.stop, ui.trash, ui.mic, ui.cam, ui.gear, ui.close, ui.back}) {
            if (b == nil) continue;
            UIButtonConfiguration* c = b.configuration;
            c.preferredSymbolConfigurationForImage = [UIImageSymbolConfiguration configurationWithPointSize:(b == ui.close ? 0.36 : 0.46) * s
                                                                                                     weight:UIImageSymbolWeightSemibold];
            if (b == ui.back) {
                c.attributedTitle = [[NSAttributedString alloc] initWithString:@"Back" attributes:@{NSFontAttributeName: [UIFont systemFontOfSize:0.42 * s weight:UIFontWeightSemibold]}];
            }
            b.configuration = c;
        }
    }

    // The frames from this mode's spot (or the defaults), kept on screen, off the touch controls by default; the spot
    // follows what was kept.
    void place() {
        if (ui.overlay == nil || ui.pill == nil) return;
        const CGRect B = ui.overlay.bounds;
        const CGFloat W = B.size.width, H = B.size.height;
        if (W < 1 || H < 1) return;
        if (ui.mode < 0) ui.mode = blitz::touch_controls_touch_mode() ? 1 : 0;
        Spot& sp = spot();
        const bool touch = ui.mode == 1;
        auto covers = [&](CGRect r) {
            return touch && blitz::touch_controls_overlap(float(CGRectGetMinX(r) / W), float(CGRectGetMinY(r) / H), float(CGRectGetMaxX(r) / W), float(CGRectGetMaxY(r) / H));
        };
        auto on_screen = [&](CGRect r) { return CGRectContainsRect(CGRectInset(B, 4, 4), r); };
        float band_top_f = 0.14f, band_bottom_f = 0.40f;
        blitz::touch_controls_right_band(&band_top_f, &band_bottom_f);
        const CGFloat band_top = band_top_f * H, gap = 0.02 * H;
        const CGFloat right = W - std::max(ui.overlay.safeAreaInsets.right, 0.03 * H);
        bool above = false;
        if (ui.bubble != nil) {
            // Never so small its buttons wouldn't fit under it at their smallest.
            const CGFloat min_h = std::max<CGFloat>(0.10 * H, content_width(min_button) * 9.0 / 16.0);
            const CGFloat def_h = default_bubble_w * H * 9.0 / 16.0;
            const CGFloat h = std::clamp(sp.bubble_set ? sp.bh * H : def_h, min_h, std::max(min_h, std::min(max_bubble * H, W * 0.6 * 9.0 / 16.0)));
            const CGFloat w = h * 16.0 / 9.0, s = button_for(w);
            size_buttons(s);
            ui.pill.size = s;
            CGRect bf = CGRectZero, pf = CGRectZero;
            bool found = false;
            if (sp.bubble_set) {
                const CGRect b0 = CGRectMake(sp.bx * W - w / 2, sp.by * H - h / 2, w, h);
                // Below; above if there's no room below (off the screen, or, by default, over a touch control).
                for (int k = 0; k < 2 && !found; k++) {
                    const CGRect p0 = attached_pill(b0, s, k == 1);
                    if (on_screen(p0) && !covers(p0)) {
                        bf = b0;
                        pf = p0;
                        above = k == 1;
                        found = true;
                    }
                }
                if (!found) {
                    bf = b0;
                    pf = attached_pill(b0, s, false);
                }
                const CGPoint d = keep_on_screen(CGRectUnion(bf, pf), B);
                bf = CGRectOffset(bf, d.x, d.y);
                pf = CGRectOffset(pf, d.x, d.y);
            }
            else {
                // The default: right, under the top row; moved left (to the stick's side at most) until neither the
                // bubble nor its pill covers a touch control.
                for (CGFloat x = right - w; x >= 0.45 * W && !found; x -= 8) {
                    const CGRect b0 = CGRectMake(x, band_top + gap, w, h);
                    for (int k = 0; k < 2 && !found; k++) {
                        const CGRect p0 = attached_pill(b0, s, k == 1);
                        if (on_screen(CGRectUnion(b0, p0)) && !covers(b0) && !covers(p0)) {
                            bf = b0;
                            pf = p0;
                            above = k == 1;
                            found = true;
                        }
                    }
                }
                if (!found) {
                    bf = CGRectMake(right - w, band_top + gap, w, h);
                    pf = attached_pill(bf, s, false);
                    const CGPoint d = keep_on_screen(CGRectUnion(bf, pf), B);
                    bf = CGRectOffset(bf, d.x, d.y);
                    pf = CGRectOffset(pf, d.x, d.y);
                }
            }
            ui.bubble.frame = bf;
            ui.pill.frame = pf;
            if (sp.bubble_set) {
                sp.bx = CGRectGetMidX(bf) / W;
                sp.by = CGRectGetMidY(bf) / H;
                sp.bh = h / H;
            }
        }
        else {
            const CGFloat s = std::clamp(sp.pill_set && sp.ps > 0 ? sp.ps : button_for(default_bubble_w * H), min_button, max_button);
            size_buttons(s);
            ui.pill.size = s;
            const CGFloat pw = content_width(s), ph = pill_height(s);
            CGRect pf;
            if (sp.pill_set) {
                pf = CGRectMake(sp.px * W - pw / 2, sp.py * H - ph / 2, pw, ph);
            }
            else {
                // Where the bubble would be (the right, under the top row), moved left until it covers no touch control.
                pf = CGRectMake(right - pw, band_top + gap, pw, ph);
                for (CGFloat x = right - pw; x >= 0.45 * W; x -= 8) {
                    const CGRect r = CGRectMake(x, band_top + gap, pw, ph);
                    if (!covers(r)) {
                        pf = r;
                        break;
                    }
                }
            }
            const CGPoint d = keep_on_screen(pf, B);
            pf = CGRectOffset(pf, d.x, d.y);
            ui.pill.frame = pf;
            if (sp.pill_set) {
                sp.px = CGRectGetMidX(pf) / W;
                sp.py = CGRectGetMidY(pf) / H;
                sp.ps = s;
            }
        }
        [ui.pill setNeedsLayout];
        if (!ui.told) {
            ui.told = true;
            const CGRect f = ui.bubble != nil ? ui.bubble.frame : ui.pill.frame;
            fprintf(stderr, "[record] on screen (%s): %s at %.0f,%.0f %.0fx%.0f of %.0fx%.0f pt (%s), buttons %.0f pt%s\n", touch ? "touch controls" : "a controller",
                    ui.bubble != nil ? "the camera's bubble" : "the pill", f.origin.x, f.origin.y, f.size.width, f.size.height, W, H,
                    (ui.bubble != nil ? sp.bubble_set : sp.pill_set) ? "where it was left" : "its default spot", ui.pill.size,
                    ui.bubble != nil ? (above ? ", the pill above it" : ", the pill under it") : "");
        }
    }

    UIButton* make_button(NSString* symbol, NSString* label, SEL action) {
        UIButtonConfiguration* c = [UIButtonConfiguration plainButtonConfiguration];
        c.image = [UIImage systemImageNamed:symbol];
        c.baseForegroundColor = UIColor.whiteColor;
        c.contentInsets = NSDirectionalEdgeInsetsZero;
        UIButton* b = [UIButton buttonWithConfiguration:c primaryAction:nil];
        b.accessibilityLabel = label;
        [b addTarget:ui.actions action:action forControlEvents:UIControlEventTouchUpInside];
        return b;
    }

    void set_symbol(UIButton* b, NSString* symbol, UIColor* color, NSString* label) {
        UIButtonConfiguration* c = b.configuration;
        c.image = [UIImage systemImageNamed:symbol];
        c.baseForegroundColor = color;
        b.configuration = c;
        b.accessibilityLabel = label;
    }

    void teardown();
    void ensure_overlay();

    // ---- The pill's camera, before a clip ----------------------------------------------------------------------------

    void remove_bubble_for(AVCaptureVideoPreviewLayer* layer);

    // The front camera's picture level, either landscape turn (as the clip's camera does it: the PiP's angle).
    void idle_turn() {
        if (idle.rotation == nil || idle.layer == nil) return;
        const CGFloat angle = idle.rotation.videoRotationAngleForHorizonLevelCapture;
        AVCaptureConnection* c = idle.layer.connection;
        if (c == nil || !(angle == 0.0 || angle == 180.0) || c.videoRotationAngle == angle || ![c isVideoRotationAngleSupported:angle]) return;
        c.videoRotationAngle = angle;
        fprintf(stderr, "[record] the pill's camera preview turned %.0f degrees\n", angle);
    }

    void idle_stop() {
        if (idle.session == nil) return;
        AVCaptureSession* s = idle.session;
        remove_bubble_for(idle.layer);
        idle = IdleCamera{};
        dispatch_async(camera_queue(), ^{ [s stopRunning]; });
        fprintf(stderr, "[record] the pill's camera preview off\n");
    }

    bool idle_wanted() { return ui.overlay != nil && ui.open && ui.want_cam && blitz::recorder::status() == "idle"; }

    void idle_start() {
        if (idle.session != nil || idle.starting || idle.asking) return;
        const AVAuthorizationStatus st = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo];
        if (st == AVAuthorizationStatusDenied || st == AVAuthorizationStatusRestricted) {
            fprintf(stderr, "[record] the pill's camera: not allowed (Settings → Privacy & Security → Camera)\n");
            blitz::post_status("Creator Mode: No camera access");
            ui.want_cam = false;
            ui.state = -1;
            return;
        }
        if (st == AVAuthorizationStatusNotDetermined) {
            idle.asking = true;
            fprintf(stderr, "[record] the pill's camera: asking the player for it\n");
            [AVCaptureDevice requestAccessForMediaType:AVMediaTypeVideo completionHandler:^(BOOL granted) {
                dispatch_async(dispatch_get_main_queue(), ^{
                    idle.asking = false;
                    if (!granted) {
                        blitz::post_status("Creator Mode: No camera access");
                        ui.want_cam = false;
                        ui.state = -1;
                    }
                    // refresh starts it if it's still wanted
                });
            }];
            return;
        }
        idle.starting = true;
        dispatch_async(camera_queue(), ^{
            AVCaptureDevice* device = [AVCaptureDevice defaultDeviceWithDeviceType:AVCaptureDeviceTypeBuiltInWideAngleCamera mediaType:AVMediaTypeVideo
                                                                          position:AVCaptureDevicePositionFront];
            if (device == nil) device = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo];
            AVCaptureSession* s = nil;
            if (device != nil) {
                s = [[AVCaptureSession alloc] init];
                [s beginConfiguration];
                // As the clip's camera has it (recorder_apple.mm), so ● carries it on as it is.
                if ([s canSetSessionPreset:AVCaptureSessionPreset1280x720]) s.sessionPreset = AVCaptureSessionPreset1280x720;
                AVCaptureDeviceInput* input = [AVCaptureDeviceInput deviceInputWithDevice:device error:nil];
                if (input != nil && [s canAddInput:input]) {
                    [s addInput:input];
                    if ([device lockForConfiguration:nil]) {
                        for (AVFrameRateRange* r in device.activeFormat.videoSupportedFrameRateRanges) {
                            if (r.minFrameRate <= 30.0 && r.maxFrameRate >= 30.0) {
                                device.activeVideoMinFrameDuration = CMTimeMake(1, 30);
                                device.activeVideoMaxFrameDuration = CMTimeMake(1, 30);
                                break;
                            }
                        }
                        [device unlockForConfiguration];
                    }
                    [s commitConfiguration];
                    [s startRunning];
                }
                else {
                    [s commitConfiguration];
                    s = nil;
                }
            }
            dispatch_async(dispatch_get_main_queue(), ^{
                idle.starting = false;
                if (s == nil) {
                    fprintf(stderr, "[record] the pill's camera: none to use\n");
                    blitz::post_status("Creator Mode: No camera");
                    ui.want_cam = false;
                    ui.state = -1;
                    return;
                }
                if (!idle_wanted()) {  // turned off, closed or recording meanwhile
                    dispatch_async(camera_queue(), ^{ [s stopRunning]; });
                    return;
                }
                idle.session = s;
                idle.device = device;
                idle.layer = [AVCaptureVideoPreviewLayer layerWithSession:s];
                idle.layer.videoGravity = AVLayerVideoGravityResizeAspectFill;
                idle.rotation = [[AVCaptureDeviceRotationCoordinator alloc] initWithDevice:device previewLayer:nil];
                blitz::recorder_ui::set_preview_layer((__bridge void*)idle.layer);
                idle_turn();
                fprintf(stderr, "[record] the pill's camera preview on: %s (not recording)\n", device.localizedName.UTF8String);
            });
        });
    }

    // A camera handed over at ● that the clip didn't take (it failed to start, or has no camera after all): stopped.
    void hand_cleanup(bool force) {
        AVCaptureSession* s = nil;
        AVCaptureVideoPreviewLayer* l = nil;
        {
            std::lock_guard lock(hand_mutex);
            if (hand_session == nil || (!force && steady_ms() - hand_since < 3000)) return;
            s = hand_session;
            l = hand_layer;
            hand_session = nil;
            hand_device = nil;
            hand_layer = nil;
        }
        remove_bubble_for(l);
        dispatch_async(camera_queue(), ^{ [s stopRunning]; });
        fprintf(stderr, "[record] the pill's camera wasn't taken by the clip: stopped\n");
    }

    // What the clip has and is doing now: the buttons shown, their looks, the bubble's picture, the mode's spot.
    void refresh() {
        if (ui.pill == nil) return;
        const bool active = blitz::recorder::active();
        if (active) ui.seen_active = true;
        if (!active && !ui.open && ui.seen_active) {  // a clip started some other way has ended
            teardown();
            return;
        }
        hand_cleanup(false);
        if (idle_wanted()) {
            if (idle.session == nil) idle_start();
            else idle_turn();
        }
        else if (idle.session != nil) {
            idle_stop();
        }
        const int mode = blitz::touch_controls_touch_mode() ? 1 : 0;
        if (mode != ui.mode) {
            ui.mode = mode;
            ui.told = false;
            ui.state = -1;
        }
        const bool trip = blitz::media_recorder_in_settings();
        const bool settings = blitz::media_settings_open();
        if (!active && settings) ui.settings_seen = true;
        else if (!active && ui.settings_seen) {  // before a clip, back from Settings: its rows may have changed
            ui.settings_seen = false;
            load_wants();
        }
        const bool paused = blitz::recorder::paused();
        // Shown always: a clip started without the mic or the camera gets it when it's turned on (mixed in, drawn in).
        const bool has_mic = true, has_cam = true;
        const bool mic_on = active ? blitz::recorder::clip_has_mic() && !blitz::recorder::mic_muted() : ui.want_mic;
        const bool cam_on = active ? blitz::recorder::clip_has_camera() && !blitz::recorder::camera_hidden() : ui.want_cam;
        const int state = (trip ? 1 : 0) | (active ? 2 : 0) | (paused ? 4 : 0) | (has_mic ? 8 : 0) | (has_cam ? 16 : 0) | (mic_on ? 32 : 0) |
                          (cam_on ? 64 : 0) | (ui.bubble != nil ? 128 : 0) | (ui.mode << 8);
        if (state == ui.state) {
            if (ui.mode == 1) place();  // the touch controls' buttons come and go (team select)
            return;
        }
        ui.state = state;
        ui.back.hidden = !trip;
        ui.rec.hidden = trip;
        ui.stop.hidden = trip || !active;
        ui.trash.hidden = trip || !active;
        ui.mic.hidden = trip || !has_mic;
        ui.cam.hidden = trip || !has_cam;
        ui.gear.hidden = trip;
        ui.close.hidden = trip || active;
        if (!active) set_symbol(ui.rec, @"record.circle.fill", UIColor.systemRedColor, @"Record");
        else if (paused) set_symbol(ui.rec, @"play.fill", UIColor.whiteColor, @"Resume the clip");
        else set_symbol(ui.rec, @"pause.fill", UIColor.whiteColor, @"Pause the clip");
        UIColor* off = active ? UIColor.systemRedColor : [UIColor colorWithWhite:1.0 alpha:0.45];
        set_symbol(ui.mic, mic_on ? @"mic.fill" : @"mic.slash.fill", mic_on ? UIColor.whiteColor : off,
                   active ? (mic_on ? @"Mic on: mute it" : @"Mic muted: turn it on") : (mic_on ? @"This clip with the mic: tap for without" : @"This clip without the mic: tap for with"));
        set_symbol(ui.cam, cam_on ? @"video.fill" : @"video.slash.fill", cam_on ? UIColor.whiteColor : off,
                   active ? (cam_on ? @"Camera on: turn it off" : @"Camera off: turn it on") : (cam_on ? @"This clip with the camera: tap for without" : @"This clip without the camera: tap for with"));
        if (ui.bubble != nil) {
            ui.bubble.preview.hidden = !cam_on;
            ui.bubble.placeholder.hidden = cam_on;
        }
        ui.icon_size = 0;  // set_symbol kept the old symbol size: made again
        place();
    }

    UIView* host_view() {
        UIWindow* window = nil;
        for (UIScene* scene in [UIApplication sharedApplication].connectedScenes) {
            if (![scene isKindOfClass:[UIWindowScene class]]) continue;
            for (UIWindow* w in ((UIWindowScene*)scene).windows) {
                if (w.isKeyWindow || window == nil) window = w;
            }
        }
        return window.rootViewController.view ?: window;
    }

    UIViewController* top_controller() {
        UIView* host = host_view();
        UIViewController* vc = host.window.rootViewController;
        while (vc.presentedViewController != nil) vc = vc.presentedViewController;
        return vc;
    }

    void ensure_overlay() {
        if (ui.overlay != nil) return;
        UIView* host = host_view();
        if (host == nil) return;
        load();
        ui.actions = [[BlitzRecActions alloc] init];
        BlitzRecOverlay* o = [[BlitzRecOverlay alloc] initWithFrame:host.bounds];
        o.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
        o.backgroundColor = UIColor.clearColor;
        ui.overlay = o;

        BlitzRecPill* pill = [[BlitzRecPill alloc] initWithFrame:CGRectMake(0, 0, 100, 40)];
        pill.size = 30;
        pill.backgroundColor = [UIColor colorWithWhite:0.0 alpha:0.62];
        pill.layer.borderWidth = 1;
        pill.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.35].CGColor;
        ui.pill = pill;
        ui.rec = make_button(@"record.circle.fill", @"Record", @selector(record));
        ui.stop = make_button(@"stop.fill", @"Stop and save the clip", @selector(stop));
        ui.trash = make_button(@"trash.fill", @"Throw the clip away", @selector(trash));
        ui.mic = make_button(@"mic.fill", @"Mic", @selector(mic));
        [ui.mic addGestureRecognizer:[[UILongPressGestureRecognizer alloc] initWithTarget:ui.actions action:@selector(micModes:)]];
        ui.cam = make_button(@"video.fill", @"Camera", @selector(camera));
        ui.gear = make_button(@"gearshape.fill", @"Media settings", @selector(settings));
        ui.close = make_button(@"xmark", @"Close Creator Mode", @selector(close));
        ui.back = make_button(@"chevron.backward", @"Back to the game", @selector(back));
        {
            UIButtonConfiguration* c = ui.back.configuration;
            c.title = @"Back";
            c.imagePadding = 3;
            ui.back.configuration = c;
        }
        pill.wide = ui.back;
        for (UIButton* b in @[ui.rec, ui.stop, ui.trash, ui.mic, ui.cam, ui.gear, ui.close, ui.back]) [pill addSubview:b];
        [pill addGestureRecognizer:[[UIPanGestureRecognizer alloc] initWithTarget:ui.actions action:@selector(pan:)]];
        [pill addGestureRecognizer:[[UIPinchGestureRecognizer alloc] initWithTarget:ui.actions action:@selector(pinch:)]];
        [o addSubview:pill];
        [host addSubview:o];
        [host bringSubviewToFront:o];
        ui.told = false;
        ui.state = -1;
        ui.mode = -1;
        ui.icon_size = 0;
        refresh();
        place();
        ui.timer = [NSTimer scheduledTimerWithTimeInterval:0.25 repeats:YES block:^(NSTimer*) { refresh(); }];
    }

    void teardown() {
        idle_stop();
        if (!blitz::recorder::active()) hand_cleanup(true);
        [ui.timer invalidate];
        ui.timer = nil;
        [ui.overlay removeFromSuperview];
        ui.overlay = nil;
        ui.bubble = nil;
        ui.pill = nil;
        ui.rec = ui.stop = ui.trash = ui.mic = ui.cam = ui.gear = ui.close = ui.back = nil;
        ui.actions = nil;
        ui.asking = false;
        ui.seen_active = false;
    }

    void remove_bubble_for(AVCaptureVideoPreviewLayer* layer) {
        if (ui.bubble == nil || layer == nil || ui.bubble.preview != layer) return;
        [ui.bubble removeFromSuperview];
        ui.bubble = nil;
        ui.told = false;
        ui.state = -1;
        if (ui.pill != nil) refresh();
    }
}

@implementation BlitzRecActions
- (void)record {
    if (blitz::recorder::active()) {
        if (blitz::recorder::paused()) blitz::recorder::resume();
        else blitz::recorder::pause();
        refresh();
        return;
    }
    // Settings → Media's options, with this clip's Mic and Camera as the pill has them.
    blitz::recorder::Options o = blitz::recorder::options_from_env();
    o.mic = ui.want_mic;
    if (!ui.want_cam) o.camera = "off";
    else if (o.camera == "off") o.camera = "pip";
    fprintf(stderr, "[record] the pill's record: mic %s, camera %s%s\n", o.mic ? "on" : "off", o.camera.c_str(),
            idle.session != nil && o.camera != "off" ? " (its preview carried on)" : "");
    // The camera the pill has running goes to the clip as it is (CameraTrack::begin takes it), the bubble left up.
    if (idle.session != nil && o.camera != "off") {
        std::lock_guard lock(hand_mutex);
        hand_session = idle.session;
        hand_device = idle.device;
        hand_layer = idle.layer;
        hand_since = steady_ms();
        idle = IdleCamera{};
    }
    else {
        idle_stop();
    }
    if (!blitz::recorder::start(o)) {
        hand_cleanup(true);
        blitz::post_status("Creator Mode: not started, try again in a moment");
    }
    refresh();
}
- (void)stop {
    blitz::recorder::stop("the pill's stop");
    refresh();
}
- (void)trash {
    if (!blitz::recorder::active() || ui.asking) return;
    UIViewController* top = top_controller();
    if (top == nil) return;
    UIAlertController* a = [UIAlertController alertControllerWithTitle:@"Throw this clip away?" message:nil preferredStyle:UIAlertControllerStyleAlert];
    [a addAction:[UIAlertAction actionWithTitle:@"Throw Away" style:UIAlertActionStyleDestructive handler:^(UIAlertAction*) {
        ui.asking = false;
        blitz::recorder::discard("the pill's trash");
        refresh();
    }]];
    [a addAction:[UIAlertAction actionWithTitle:@"Keep" style:UIAlertActionStyleCancel handler:^(UIAlertAction*) { ui.asking = false; }]];
    ui.asking = true;
    [top presentViewController:a animated:YES completion:nil];
}
- (void)mic {
    // Recording: muted / back on, or, in a clip started without it, the mic from now (recorder.cpp set_mic_muted).
    if (blitz::recorder::active()) blitz::recorder::set_mic_muted(blitz::recorder::clip_has_mic() && !blitz::recorder::mic_muted());
    else ui.want_mic = !ui.want_mic;
    refresh();
}
// The mic held: the system's Mic Mode picker (Voice Isolation, Wide Spectrum, Standard), iOS 15 on.
- (void)micModes:(UILongPressGestureRecognizer*)g {
    if (g.state != UIGestureRecognizerStateBegan) return;
    if (@available(iOS 15.0, *)) {
        fprintf(stderr, "[record] the pill's mic held: the system's Mic Mode picker\n");
        [AVCaptureDevice showSystemUserInterface:AVCaptureSystemUserInterfaceMicrophoneModes];
    }
}
- (void)camera {
    if (blitz::recorder::active()) blitz::recorder::set_camera_hidden(blitz::recorder::clip_has_camera() && !blitz::recorder::camera_hidden());
    else ui.want_cam = !ui.want_cam;  // before a clip: the preview starts or stops (refresh)
    refresh();
}
- (void)settings {
    blitz::media_recorder_settings();  // paused (if recording) and Settings → Media, on the next UI tick (media.cpp)
    refresh();
}
- (void)back {
    blitz::media_recorder_back();
    refresh();
}
- (void)close {
    if (blitz::recorder::active()) return;
    ui.open = false;
    fprintf(stderr, "[record] the pill closed\n");
    teardown();
}
// A finger on the bubble or the pill moves the unit; on the pill alone, the pill.
- (void)pan:(UIPanGestureRecognizer*)g {
    if (ui.overlay == nil) return;
    const CGPoint t = [g translationInView:ui.overlay];
    [g setTranslation:CGPointZero inView:ui.overlay];
    const CGFloat W = ui.overlay.bounds.size.width, H = ui.overlay.bounds.size.height;
    if (W < 1 || H < 1) return;
    Spot& sp = spot();
    if (ui.bubble != nil) {
        sp.bx = (CGRectGetMidX(ui.bubble.frame) + t.x) / W;
        sp.by = (CGRectGetMidY(ui.bubble.frame) + t.y) / H;
        sp.bh = ui.bubble.frame.size.height / H;
        sp.bubble_set = true;
    }
    else {
        sp.px = (CGRectGetMidX(ui.pill.frame) + t.x) / W;
        sp.py = (CGRectGetMidY(ui.pill.frame) + t.y) / H;
        sp.ps = ui.pill.size;
        sp.pill_set = true;
    }
    place();
    if (g.state == UIGestureRecognizerStateEnded || g.state == UIGestureRecognizerStateCancelled) save();
}
// Two fingers on the bubble or the pill: the unit bigger or smaller, about the bubble's middle; the pill alone, its buttons.
- (void)pinch:(UIPinchGestureRecognizer*)g {
    if (ui.overlay == nil) return;
    const CGFloat W = ui.overlay.bounds.size.width, H = ui.overlay.bounds.size.height;
    if (W < 1 || H < 1) return;
    Spot& sp = spot();
    if (ui.bubble != nil) {
        sp.bx = CGRectGetMidX(ui.bubble.frame) / W;
        sp.by = CGRectGetMidY(ui.bubble.frame) / H;
        sp.bh = std::clamp(ui.bubble.frame.size.height * g.scale / H, 0.05, max_bubble);  // place() keeps it to what fits
        sp.bubble_set = true;
    }
    else {
        sp.px = CGRectGetMidX(ui.pill.frame) / W;
        sp.py = CGRectGetMidY(ui.pill.frame) / H;
        sp.ps = std::clamp(ui.pill.size * g.scale, min_button, max_button);
        sp.pill_set = true;
    }
    g.scale = 1.0;
    place();
    if (g.state == UIGestureRecognizerStateEnded || g.state == UIGestureRecognizerStateCancelled) save();
}
@end

namespace blitz::recorder_ui {
    bool hold() {
        dispatch_async(dispatch_get_main_queue(), ^{
            if (blitz::recorder::active()) {  // a quick way out: stopped, saved, the pill put away
                ui.open = false;
                blitz::recorder::stop("the shortcut held");
            }
            else if (ui.overlay != nil) {
                ui.open = false;
                fprintf(stderr, "[record] the pill put away\n");
                teardown();
            }
            else {
                ui.open = true;
                load_wants();
                ensure_overlay();
                fprintf(stderr, "[record] the pill is up (not recording yet)\n");
            }
        });
        return true;
    }

    void clip_started() {
        dispatch_async(dispatch_get_main_queue(), ^{
            ensure_overlay();
            ui.state = -1;
            refresh();
        });
    }

    void clip_ended() {
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!ui.open) {
                teardown();
                return;
            }
            load_wants();  // ready for the next clip, as Settings → Media has it (the preview comes back once it's finished)
            ui.told = false;
            refresh();
        });
    }

    bool take_camera(void** session, void** device, void** layer) {
        std::lock_guard lock(hand_mutex);
        if (hand_session == nil) return false;
        *session = (__bridge_retained void*)hand_session;
        *device = (__bridge_retained void*)hand_device;
        *layer = (__bridge_retained void*)hand_layer;
        hand_session = nil;
        hand_device = nil;
        hand_layer = nil;
        return true;
    }

    void remove_preview_layer(void* p) { remove_bubble_for((__bridge AVCaptureVideoPreviewLayer*)p); }

    void set_preview_layer(void* p) {
        AVCaptureVideoPreviewLayer* layer = (__bridge AVCaptureVideoPreviewLayer*)p;
        if (layer == nil) {
            if (ui.bubble != nil) remove_bubble_for(ui.bubble.preview);
            return;
        }
        ensure_overlay();
        if (ui.overlay == nil) return;
        if (ui.bubble == nil) {
            BlitzRecBubble* b = [[BlitzRecBubble alloc] initWithFrame:CGRectMake(0, 0, 160, 90)];
            b.clipsToBounds = YES;
            b.layer.borderWidth = 2;
            b.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.85].CGColor;
            b.backgroundColor = [UIColor colorWithWhite:0.12 alpha:1.0];
            UIImageView* ph = [[UIImageView alloc] initWithImage:[UIImage systemImageNamed:@"video.slash.fill"]];
            ph.contentMode = UIViewContentModeCenter;
            ph.preferredSymbolConfiguration = [UIImageSymbolConfiguration configurationWithPointSize:22 weight:UIImageSymbolWeightSemibold];
            ph.tintColor = [UIColor colorWithWhite:1.0 alpha:0.7];
            ph.hidden = YES;
            [b addSubview:ph];
            b.placeholder = ph;
            [b addGestureRecognizer:[[UIPanGestureRecognizer alloc] initWithTarget:ui.actions action:@selector(pan:)]];
            [b addGestureRecognizer:[[UIPinchGestureRecognizer alloc] initWithTarget:ui.actions action:@selector(pinch:)]];
            [ui.overlay insertSubview:b belowSubview:ui.pill];
            ui.bubble = b;
            ui.told = false;
        }
        if (ui.bubble.preview != layer) {
            [ui.bubble.preview removeFromSuperlayer];
            ui.bubble.preview = layer;
            [ui.bubble.layer insertSublayer:layer atIndex:0];
        }
        ui.state = -1;
        refresh();
        [ui.bubble setNeedsLayout];
        [ui.bubble layoutIfNeeded];
    }
}
