// The recorder's encoder on macOS and iOS (recorder_backend.h, docs/RECORDER.md): AVAssetWriter, whose H.264 and HEVC
// are VideoToolbox's hardware encoders, into a QuickTime .mov with an AAC track of the game's audio.
//
// GPU path (Metal): the frames are CVPixelBuffers from a pool of IOSurfaces, each with an MTLTexture over it, made once;
// RT64 draws the picture straight into one and hands it back once the GPU's done, and it's appended as it is, with no
// copy on the CPU. CPU path (BLITZ_RECORD_PATH=cpu, or a renderer that isn't Metal): RT64's read-back frame is copied
// into a pool buffer. Appends go to one serial queue, so the present and audio threads never wait on the encoder; a
// frame that finds the encoder behind (more than 6 waiting, or the input not ready) is dropped and counted.
//
// The microphone (Config::mic, off by default): an AVAudioEngine input tap, converted to 48 kHz mono and written as a
// second AAC track, each buffer placed by its own capture time (AVAudioTime's host time, on the clip's clock), then
// sample by sample, re-placed if it wanders more than 100 ms (as recorder.cpp places the game's). On iOS the audio
// session goes to PlayAndRecord (mixing with others, the speaker, Bluetooth) while it runs and back to what it was
// after; an interruption (a call, Siri) or a route change (headphones, Bluetooth) pauses it and it starts again after.
// Permission is asked the first time (NSMicrophoneUsageDescription); refused, the clip goes on without the track.
//
// The camera (Config::camera, off by default; a facecam): an AVCaptureSession on the front camera (a Mac's default
// camera), 1280x720 at 30. Clip: its frames into a file of their own (<clip>-cam.mov, video only: the mic is in the
// game's clip), placed by their capture times on the clip's clock and starting at the same moment as the game's
// clip, so an editor lines the two up at 0. PiP: the latest camera frame is drawn over each game frame in a corner
// (rounded, a thin border) by a small Metal pass of our own into the encoder's own surface, after RT64's picture and
// before it's appended; its command buffer's completion appends it, in order. A preview bubble on screen
// (camera_preview) is the system's preview layer over the game's view: never in the clip (PiP draws its own).
//
// iOS: the file's finished inside a background task begun as the clip stops (leaving the app ends it); the device's
// heat is logged, and at critical the clip is ended; BLITZ_RECORD_PHOTOS=1 also adds it to Photos (add-only access).
// Built with ARC (CMakeLists.txt).
#include "recorder_backend.h"
#include "recorder.h"
#include "recorder_ui.h"
#include "blitz_media.h"

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#include <TargetConditionals.h>
#if TARGET_OS_OSX
#import <AppKit/AppKit.h>
#import <CoreAudio/CoreAudio.h>
#import <VideoToolbox/VideoToolbox.h>
#endif
#if TARGET_OS_IOS
#import <UIKit/UIKit.h>
#import <Photos/Photos.h>
#endif
#include <mach/mach_time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <functional>
#include <vector>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace blitz {
    void post_status(const std::string& msg);  // notices.cpp: a toast
}

namespace blitz::recorder {
    namespace {
        class CameraTrack;
    }
}

// The capture output's delegate (an Objective-C object), passing frames to the camera's track.
@interface BlitzCameraDelegate : NSObject <AVCaptureVideoDataOutputSampleBufferDelegate> {
@public
    std::weak_ptr<blitz::recorder::CameraTrack> track;
}
@end

namespace blitz::recorder {
    namespace {
        constexpr int max_queued = 6;
        constexpr int mic_rate = 48000;

        int64_t steady_ns() {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }

        // Float32 interleaved PCM at rate, for CMSampleBuffers of it.
        CMAudioFormatDescriptionRef pcm_format(int rate, int channels) {
            AudioChannelLayout layout{};
            layout.mChannelLayoutTag = channels == 1 ? kAudioChannelLayoutTag_Mono : kAudioChannelLayoutTag_Stereo;
            AudioStreamBasicDescription asbd{};
            asbd.mSampleRate = rate;
            asbd.mFormatID = kAudioFormatLinearPCM;
            asbd.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
            asbd.mChannelsPerFrame = (UInt32)channels;
            asbd.mBitsPerChannel = 32;
            asbd.mBytesPerFrame = 4 * (UInt32)channels;
            asbd.mFramesPerPacket = 1;
            asbd.mBytesPerPacket = asbd.mBytesPerFrame;
            CMAudioFormatDescriptionRef f = nullptr;
            if (CMAudioFormatDescriptionCreate(kCFAllocatorDefault, &asbd, sizeof layout, &layout, 0, nullptr, nullptr, &f) != noErr) return nullptr;
            return f;
        }

        // A CMSampleBuffer of frames of PCM (copied) at pts, or null.
        CMSampleBufferRef pcm_sample(const float* data, int frames, int channels, CMAudioFormatDescriptionRef format, CMTime pts) {
            const size_t bytes = size_t(frames) * size_t(channels) * sizeof(float);
            CMBlockBufferRef block = nullptr;
            if (CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault, nullptr, bytes, kCFAllocatorDefault, nullptr, 0, bytes, kCMBlockBufferAssureMemoryNowFlag, &block) != kCMBlockBufferNoErr) return nullptr;
            CMBlockBufferReplaceDataBytes(data, block, 0, bytes);
            CMSampleBufferRef sample = nullptr;
            const OSStatus st = CMAudioSampleBufferCreateReadyWithPacketDescriptions(kCFAllocatorDefault, block, format, frames, pts, nullptr, &sample);
            CFRelease(block);
            return st == noErr ? sample : nullptr;
        }

        // What the writer's queue and the mic's threads share: the mic can outlive the backend by a moment (a permission
        // answer after the clip's ended), so these are held by shared_ptr.
        struct WriterFlags {
            std::atomic<bool> session_started{false};  // set on the writer's queue at the first frame
            std::atomic<bool> finished{false};         // the inputs are marked finished: nothing more is appended
            std::atomic<int64_t> session_start_ns{0};  // the clip's time 0 (its first frame), on the clip's clock
            // Pause (recorder::pause, set_paused): the mic's and the camera's captures are placed as the core places the
            // game's, with the paused time taken out; what's captured while paused is left out.
            std::atomic<bool> mic_muted{false}, camera_hidden{false};
            void set_pause(bool paused, int64_t began_ns, int64_t resumed_ns, int64_t total_ns) {
                std::lock_guard lock(pause_mutex);
                pause_paused = paused;
                pause_began = began_ns;
                pause_resumed = resumed_ns;
                pause_total = total_ns;
            }
            // A capture at steady_ns: false if it's from a pause (going on, or the last one); else the paused time to take off.
            bool place(int64_t steady_ns_at, int64_t& take_off_ns) const {
                std::lock_guard lock(pause_mutex);
                if (pause_paused && steady_ns_at >= pause_began) return false;
                if (!pause_paused && pause_total > 0 && steady_ns_at >= pause_began && steady_ns_at < pause_resumed) return false;
                // Captured before the pause going on (or the last one) began but handed over after: the earlier total.
                take_off_ns = pause_paused ? pause_total : steady_ns_at < pause_began ? pause_total - (pause_resumed - pause_began) : pause_total;
                return true;
            }
            bool paused() const {
                std::lock_guard lock(pause_mutex);
                return pause_paused;
            }
        private:
            mutable std::mutex pause_mutex;
            bool pause_paused = false;
            int64_t pause_began = 0, pause_resumed = 0, pause_total = 0;
        };

        // mach_absolute_time in ns and steady_clock now, read together: AVFoundation's host times on the clip's clock.
        struct HostAnchor {
            double ns_per_tick = 1.0;
            int64_t steady = 0, host = 0;
            void take() {
                mach_timebase_info_data_t tb{};
                mach_timebase_info(&tb);
                ns_per_tick = tb.denom ? double(tb.numer) / double(tb.denom) : 1.0;
                steady = steady_ns();
                host = (int64_t)(double(mach_absolute_time()) * ns_per_tick);
            }
            int64_t steady_from_host_ns(int64_t host_ns) const { return steady + (host_ns - host); }
        };

        // The camera: capture, and its own clip (CameraMode::Clip) or the latest frame for PiP. begin, frame and end run on
        // queue (the capture output's), so a frame never meets an end half done.
        class CameraTrack : public std::enable_shared_from_this<CameraTrack> {
        public:
            Config config;
            std::shared_ptr<WriterFlags> flags;
            dispatch_queue_t queue = nil;
            HostAnchor anchor;
            std::atomic<bool> closed{false};
            std::atomic<uint64_t> frames{0}, written{0}, dropped{0};

            bool test_pattern = false;  // BLITZ_RECORD_CAMERA_TEST=1

            ~CameraTrack() {
                if (latest != nullptr) CVPixelBufferRelease(latest);
                if (test_pool != nullptr) CVPixelBufferPoolRelease(test_pool);
            }

            // queue: the device, the session, the output; started.
            bool begin() {
                if (closed) return false;
                if (test_pattern) return begin_test_pattern();
#if TARGET_OS_IOS
                {
                    // The pill's preview (before ●) is running: this clip carries it on, no second start.
                    void *s = nullptr, *d = nullptr, *l = nullptr;
                    if (blitz::recorder_ui::take_camera(&s, &d, &l)) {
                        return adopt((__bridge_transfer AVCaptureSession*)s, (__bridge_transfer AVCaptureDevice*)d, (__bridge_transfer AVCaptureVideoPreviewLayer*)l);
                    }
                }
#endif
                AVCaptureDevice* device = nil;
#if TARGET_OS_IOS
                device = [AVCaptureDevice defaultDeviceWithDeviceType:AVCaptureDeviceTypeBuiltInWideAngleCamera mediaType:AVMediaTypeVideo
                                                             position:AVCaptureDevicePositionFront];
#endif
                if (device == nil) device = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo];
                if (device == nil) {
                    fprintf(stderr, "[record] camera: none on this device: recording without it\n");
                    blitz::post_status("Creator Mode: No camera");
                    return false;
                }
                NSError* e = nil;
                session = [[AVCaptureSession alloc] init];
                [session beginConfiguration];
                if ([session canSetSessionPreset:AVCaptureSessionPreset1280x720]) session.sessionPreset = AVCaptureSessionPreset1280x720;
                AVCaptureDeviceInput* input = [AVCaptureDeviceInput deviceInputWithDevice:device error:&e];
                if (input == nil || ![session canAddInput:input]) {
                    [session commitConfiguration];
                    fprintf(stderr, "[record] camera: can't use %s (%s): recording without it\n", device.localizedName.UTF8String,
                            e ? e.localizedDescription.UTF8String : "the session won't take it");
                    session = nil;
                    return false;
                }
                [session addInput:input];
                output = [[AVCaptureVideoDataOutput alloc] init];
                output.videoSettings = @{
                    (__bridge NSString*)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA),
                    (__bridge NSString*)kCVPixelBufferMetalCompatibilityKey: @YES,
                };
                output.alwaysDiscardsLateVideoFrames = YES;
                delegate = [[BlitzCameraDelegate alloc] init];
                delegate->track = weak_from_this();
                [output setSampleBufferDelegate:delegate queue:queue];
                if (![session canAddOutput:output]) {
                    [session commitConfiguration];
                    fprintf(stderr, "[record] camera: the session won't give frames: recording without it\n");
                    session = nil;
                    return false;
                }
                [session addOutput:output];
                // 30 a second, the clip's rate, where the camera can.
                if ([device lockForConfiguration:&e]) {
                    for (AVFrameRateRange* r in device.activeFormat.videoSupportedFrameRateRanges) {
                        if (r.minFrameRate <= 30.0 && r.maxFrameRate >= 30.0) {
                            device.activeVideoMinFrameDuration = CMTimeMake(1, 30);
                            device.activeVideoMaxFrameDuration = CMTimeMake(1, 30);
                            break;
                        }
                    }
                    [device unlockForConfiguration];
                }
#if TARGET_OS_IOS
                // The picture upright in a landscape app, whichever way round the phone is held.
                rotation = [[AVCaptureDeviceRotationCoordinator alloc] initWithDevice:device previewLayer:nil];
                apply_rotation();
#endif
                [session commitConfiguration];
                observe();
                [session startRunning];
                camera_device = device;
                fprintf(stderr, "[record] camera started: %s, %s%s\n", device.localizedName.UTF8String,
                        config.camera == CameraMode::PiP ? "drawn into the clip" : "its own clip ", config.camera == CameraMode::PiP ? "" : config.camera_path.c_str());
                if (config.camera_preview) show_preview();
                return true;
            }

#if TARGET_OS_IOS
            // queue: the pill's running camera (session, device, its preview layer in the bubble) taken over: the frames'
            // output added to it (a moment's reconfiguration, not a restart); the bubble stays, or goes if this clip has none.
            bool adopt(AVCaptureSession* s, AVCaptureDevice* device, AVCaptureVideoPreviewLayer* layer) {
                session = s;
                [session beginConfiguration];
                output = [[AVCaptureVideoDataOutput alloc] init];
                output.videoSettings = @{
                    (__bridge NSString*)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA),
                    (__bridge NSString*)kCVPixelBufferMetalCompatibilityKey: @YES,
                };
                output.alwaysDiscardsLateVideoFrames = YES;
                delegate = [[BlitzCameraDelegate alloc] init];
                delegate->track = weak_from_this();
                [output setSampleBufferDelegate:delegate queue:queue];
                if (![session canAddOutput:output]) {
                    [session commitConfiguration];
                    [session stopRunning];
                    dispatch_async(dispatch_get_main_queue(), ^{ blitz::recorder_ui::remove_preview_layer((__bridge void*)layer); });
                    fprintf(stderr, "[record] camera: the pill's camera won't give frames: recording without it\n");
                    session = nil;
                    return false;
                }
                [session addOutput:output];
                rotation = [[AVCaptureDeviceRotationCoordinator alloc] initWithDevice:device previewLayer:nil];
                apply_rotation();
                [session commitConfiguration];
                observe();
                if (!session.isRunning) [session startRunning];
                camera_device = device;
                fprintf(stderr, "[record] camera started: %s, carried on from the pill's preview, %s%s\n", device.localizedName.UTF8String,
                        config.camera == CameraMode::PiP ? "drawn into the clip" : "its own clip ", config.camera == CameraMode::PiP ? "" : config.camera_path.c_str());
                std::weak_ptr<CameraTrack> weak = weak_from_this();
                const bool keep = config.camera_preview;
                dispatch_async(dispatch_get_main_queue(), ^{
                    auto m = weak.lock();
                    if (!keep || !m || m->closed) {
                        blitz::recorder_ui::remove_preview_layer((__bridge void*)layer);
                        return;
                    }
                    m->preview_layer = layer;
                    m->preview_rotation = [[AVCaptureDeviceRotationCoordinator alloc] initWithDevice:device previewLayer:layer];
                    m->turn_preview();
                    if (m->flags->camera_hidden) m->set_preview_hidden(true);
                });
                return true;
            }
#endif

            // queue: a frame from the camera.
            void frame(CMSampleBufferRef sb) {
                if (closed) return;
#if TARGET_OS_IOS
                if (((frames.load() + 1) % 15) == 0) apply_rotation();
#endif
                CVPixelBufferRef pb = CMSampleBufferGetImageBuffer(sb);
                if (pb == nullptr) return;
                CMTime t = CMSampleBufferGetPresentationTimeStamp(sb);
                if (@available(iOS 15.4, macOS 12.3, *)) {
                    if (session.synchronizationClock != nullptr) t = CMSyncConvertTime(t, session.synchronizationClock, CMClockGetHostTimeClock());
                }
                frame_pixels(pb, (int64_t)(CMTimeGetSeconds(t) * 1e9));
            }

            // BLITZ_RECORD_CAMERA_TEST=1: a made-up camera (a moving pattern, 1280x720 at 30 a second, no permission, no
            // device), to measure PiP's pass and the camera clip on a computer without a camera, or without asking.
            bool begin_test_pattern() {
                NSDictionary* attrs = @{
                    (__bridge NSString*)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA),
                    (__bridge NSString*)kCVPixelBufferWidthKey: @1280,
                    (__bridge NSString*)kCVPixelBufferHeightKey: @720,
                    (__bridge NSString*)kCVPixelBufferIOSurfacePropertiesKey: @{},
                    (__bridge NSString*)kCVPixelBufferMetalCompatibilityKey: @YES,
                };
                if (CVPixelBufferPoolCreate(kCFAllocatorDefault, nullptr, (__bridge CFDictionaryRef)attrs, &test_pool) != kCVReturnSuccess) return false;
                test_timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, queue);
                dispatch_source_set_timer(test_timer, dispatch_time(DISPATCH_TIME_NOW, 0), NSEC_PER_SEC / 30, NSEC_PER_MSEC);
                std::weak_ptr<CameraTrack> weak = weak_from_this();
                dispatch_source_set_event_handler(test_timer, ^{
                    auto m = weak.lock();
                    if (!m || m->closed) return;
                    CVPixelBufferRef pb = nullptr;
                    if (CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, m->test_pool, &pb) != kCVReturnSuccess) return;
                    CVPixelBufferLockBaseAddress(pb, 0);
                    uint8_t* base = (uint8_t*)CVPixelBufferGetBaseAddress(pb);
                    const size_t stride = CVPixelBufferGetBytesPerRow(pb);
                    const uint64_t n = m->frames.load();
                    std::memset(base, int(40 + (n % 60)), stride * 720);
                    const size_t bar = (size_t)((n * 8) % 720);
                    for (size_t y = bar; y < std::min<size_t>(720, bar + 40); y++) std::memset(base + y * stride, 230, 1280 * 4);
                    CVPixelBufferUnlockBaseAddress(pb, 0);
                    const int64_t host_ns = (int64_t)(double(mach_absolute_time()) * m->anchor.ns_per_tick);
                    m->frame_pixels(pb, host_ns);
                    CVPixelBufferRelease(pb);
                });
                dispatch_resume(test_timer);
                fprintf(stderr, "[record] camera started: a test pattern (BLITZ_RECORD_CAMERA_TEST), %s%s\n",
                        config.camera == CameraMode::PiP ? "drawn into the clip" : "its own clip ", config.camera == CameraMode::PiP ? "" : config.camera_path.c_str());
                return true;
            }

            // queue: one camera frame, captured at host_ns (mach time in ns).
            void frame_pixels(CVPixelBufferRef pb, int64_t host_ns) {
                frames++;
                if (config.camera == CameraMode::PiP) {
                    std::lock_guard lock(latest_mutex);
                    CVPixelBufferRetain(pb);
                    if (latest != nullptr) CVPixelBufferRelease(latest);
                    latest = pb;
                    return;
                }
                // Its own clip, from the game clip's first frame (its time 0) on. Turned off (the pill): no frames from here;
                // paused: none, and the paused time taken out after it, as the game clip's.
                if (!flags->session_started || failed || flags->camera_hidden) return;
                const int64_t steady_at = anchor.steady_from_host_ns(host_ns);
                int64_t take_off = 0;
                if (!flags->place(steady_at, take_off)) return;
                const int64_t clip_ns = steady_at - config.clock_start_ns - take_off;
                const int64_t start_ns = flags->session_start_ns.load();
                if (clip_ns < start_ns) return;
                int64_t tick = (int64_t)std::llround(double(clip_ns) * 90000.0 / 1e9);
                if (writer_started && tick <= last_tick) tick = last_tick + 1;
                if (writer == nil && !open_writer((int)CVPixelBufferGetWidth(pb), (int)CVPixelBufferGetHeight(pb))) {
                    failed = true;
                    return;
                }
                if (!writer_started) {
                    [writer startSessionAtSourceTime:CMTimeMake((int64_t)std::llround(double(start_ns) * 90000.0 / 1e9), 90000)];
                    writer_started = true;
                }
                last_tick = tick;
                if (input.readyForMoreMediaData && [adaptor appendPixelBuffer:pb withPresentationTime:CMTimeMake(tick, 90000)]) written++;
                else dropped++;
            }

            // Any thread: the latest frame (PiP), retained, or null.
            CVPixelBufferRef take_latest() {
                std::lock_guard lock(latest_mutex);
                if (latest != nullptr) CVPixelBufferRetain(latest);
                return latest;
            }

            // queue: stopped, and its own clip finished, ending with the game's (end: the game clip's last moment).
            void end(MediaTime end) {
                closed = true;
                if (test_timer != nil) dispatch_source_cancel(test_timer);
                test_timer = nil;
                hide_preview();
                for (id token in observers) [[NSNotificationCenter defaultCenter] removeObserver:token];
                [observers removeAllObjects];
                if (session != nil) [session stopRunning];
                session = nil;
                if (writer != nil) {
                    if (writer_started) {
                        [input markAsFinished];
                        [writer endSessionAtSourceTime:CMTimeMake(end.value * (90000 / std::max(1, end.scale)), 90000)];
                        dispatch_semaphore_t done = dispatch_semaphore_create(0);
                        [writer finishWritingWithCompletionHandler:^{ dispatch_semaphore_signal(done); }];
                        const bool in_time = dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC)) == 0;
                        fprintf(stderr, "[record] camera clip: %llu frames written, %llu dropped%s\n", (unsigned long long)written.load(),
                                (unsigned long long)dropped.load(), !in_time ? ", didn't finish in 10 s" :
                                writer.status == AVAssetWriterStatusCompleted ? "" : ", FAILED");
                    }
                    else {
                        [writer cancelWriting];
                    }
                    writer = nil;
                }
                fprintf(stderr, "[record] camera: %llu frames in all\n", (unsigned long long)frames.load());
            }

        private:
            bool open_writer(int w, int h) {
                NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:config.camera_path.c_str()]];
                [[NSFileManager defaultManager] removeItemAtURL:url error:nil];
                NSError* e = nil;
                writer = [AVAssetWriter assetWriterWithURL:url fileType:AVFileTypeQuickTimeMovie error:&e];
                if (writer == nil) {
                    fprintf(stderr, "[record] camera clip: no writer (%s)\n", e ? e.localizedDescription.UTF8String : "?");
                    return false;
                }
                writer.movieFragmentInterval = CMTimeMake(2, 1);
                const bool hevc = config.codec == Codec::HEVC;
                const double pixels = double(w) * double(h) / (1280.0 * 720.0);
                NSMutableDictionary* compression = [@{
                    AVVideoAverageBitRateKey: @((int)((hevc ? 3000000.0 : 5000000.0) * pixels)),
                    AVVideoExpectedSourceFrameRateKey: @30,
                    AVVideoMaxKeyFrameIntervalKey: @60,
                } mutableCopy];
                if (!hevc) compression[AVVideoProfileLevelKey] = AVVideoProfileLevelH264HighAutoLevel;
                NSDictionary* settings = @{
                    AVVideoCodecKey: hevc ? AVVideoCodecTypeHEVC : AVVideoCodecTypeH264,
                    AVVideoWidthKey: @(w),
                    AVVideoHeightKey: @(h),
                    AVVideoCompressionPropertiesKey: compression,
                };
                input = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:settings];
                input.expectsMediaDataInRealTime = YES;
                adaptor = [AVAssetWriterInputPixelBufferAdaptor assetWriterInputPixelBufferAdaptorWithAssetWriterInput:input sourcePixelBufferAttributes:nil];
                if (![writer canAddInput:input]) {
                    fprintf(stderr, "[record] camera clip: the writer won't take %dx%d\n", w, h);
                    writer = nil;
                    return false;
                }
                [writer addInput:input];
                if (![writer startWriting]) {
                    fprintf(stderr, "[record] camera clip: couldn't start (%s)\n", writer.error ? writer.error.localizedDescription.UTF8String : "?");
                    writer = nil;
                    return false;
                }
                fprintf(stderr, "[record] camera clip: %dx%d %s into %s\n", w, h, hevc ? "HEVC" : "H.264", config.camera_path.c_str());
                return true;
            }

            void observe() {
                NSNotificationCenter* center = [NSNotificationCenter defaultCenter];
                id t = [center addObserverForName:AVCaptureSessionRuntimeErrorNotification object:session queue:nil usingBlock:^(NSNotification* n) {
                    NSError* e = n.userInfo[AVCaptureSessionErrorKey];
                    fprintf(stderr, "[record] camera: the session failed (%s)\n", e ? e.localizedDescription.UTF8String : "?");
                }];
                if (t != nil) [observers addObject:t];
#if TARGET_OS_IOS
                t = [center addObserverForName:AVCaptureSessionWasInterruptedNotification object:session queue:nil usingBlock:^(NSNotification* n) {
                    // Another app has the camera, or the system's under pressure (heat): frames stop until it's back.
                    fprintf(stderr, "[record] camera: interrupted (reason %ld): no frames until it's back\n",
                            (long)[n.userInfo[AVCaptureSessionInterruptionReasonKey] integerValue]);
                }];
                if (t != nil) [observers addObject:t];
                t = [center addObserverForName:AVCaptureSessionInterruptionEndedNotification object:session queue:nil usingBlock:^(NSNotification*) {
                    fprintf(stderr, "[record] camera: back\n");
                }];
                if (t != nil) [observers addObject:t];
#endif
            }

#if TARGET_OS_IOS
            void apply_rotation() {
                if (rotation == nil || output == nil) return;
                AVCaptureConnection* c = [output connectionWithMediaType:AVMediaTypeVideo];
                if (c == nil) return;
                const CGFloat angle = rotation.videoRotationAngleForHorizonLevelCapture;
                // A landscape app: only the two landscape turns (the frames stay 16:9 for the writer).
                if ((angle == 0.0 || angle == 180.0) && c.videoRotationAngle != angle && [c isVideoRotationAngleSupported:angle]) c.videoRotationAngle = angle;
                const double now_angle = c.videoRotationAngle;
                if (now_angle != capture_angle.exchange(now_angle)) turn_preview();
            }

            // The bubble turned as the clip's camera is (the PiP drawn from those frames is upright; the bubble, turned by
            // its own coordinator's videoRotationAngleForHorizonLevelPreview, once, before it was in a window, was upside
            // down on the team's iPhone, 2026-11-29). The app's UI turns with the phone (landscape either way), so the angle
            // that makes the frames level makes the preview level too. Main thread; again at each turn of the phone.
            void turn_preview() {
                std::weak_ptr<CameraTrack> weak = weak_from_this();
                dispatch_async(dispatch_get_main_queue(), ^{
                    auto m = weak.lock();
                    if (!m || m->closed || m->preview_layer == nil) return;
                    AVCaptureConnection* pc = m->preview_layer.connection;
                    const double angle = m->capture_angle.load();
                    if (pc == nil || angle < 0 || ![pc isVideoRotationAngleSupported:angle]) return;
                    if (pc.videoRotationAngle != angle) pc.videoRotationAngle = angle;
                    const double guess = m->preview_rotation != nil ? m->preview_rotation.videoRotationAngleForHorizonLevelPreview : -1;
                    fprintf(stderr, "[record] camera preview: turned %.0f degrees, as the clip's camera (the system's guess for the preview: %.0f)\n", angle, guess);
                });
            }
#endif

            // The preview bubble: the system's preview layer in a rounded view over the game, in PiP's corner and size.
            void show_preview() {
                AVCaptureSession* s = session;
                AVCaptureDevice* device = camera_device;
                const int corner = config.pip_corner;
                const CGFloat size = config.pip_size;
                std::weak_ptr<CameraTrack> weak = weak_from_this();
                dispatch_async(dispatch_get_main_queue(), ^{
                    auto m = weak.lock();
                    if (!m || m->closed) return;
                    AVCaptureVideoPreviewLayer* layer = [AVCaptureVideoPreviewLayer layerWithSession:s];
                    layer.videoGravity = AVLayerVideoGravityResizeAspectFill;
                    const bool right = corner == 1 || corner == 3, bottom = corner >= 2;
#if TARGET_OS_IOS
                    // In the bubble (recorder_ui_ios.mm: where the player left it, dragged and pinched; the pill beside it).
                    (void)corner;
                    (void)size;
                    (void)right;
                    (void)bottom;
                    blitz::recorder_ui::set_preview_layer((__bridge void*)layer);
                    m->preview_layer = layer;
                    // Made once the layer's in its window (made before, its guess has nothing to go on); logged beside ours.
                    m->preview_rotation = [[AVCaptureDeviceRotationCoordinator alloc] initWithDevice:device previewLayer:layer];
                    m->turn_preview();
                    if (m->flags->camera_hidden) m->set_preview_hidden(true);
                    fprintf(stderr, "[record] camera preview on screen (not in the clip)\n");
                    return;
#else
                    (void)device;
                    NSWindow* window = [NSApp mainWindow] ?: [NSApp keyWindow] ?: [NSApp windows].firstObject;
                    NSView* host = window.contentView;
                    if (host == nil) return;
                    const NSRect b = host.bounds;
                    const CGFloat h = b.size.height * size, w = h * 16.0 / 9.0, margin = b.size.height * 0.03;
                    // AppKit's y runs up (unless the view is flipped).
                    const bool low = host.isFlipped ? !bottom : bottom;
                    const NSRect frame = NSMakeRect(right ? NSMaxX(b) - w - margin : NSMinX(b) + margin, low ? NSMinY(b) + margin : NSMaxY(b) - h - margin, w, h);
                    NSView* v = [[NSView alloc] initWithFrame:frame];
                    v.wantsLayer = YES;
                    v.layer.cornerRadius = h * 0.12;
                    v.layer.borderWidth = 2;
                    v.layer.borderColor = [NSColor colorWithWhite:1.0 alpha:0.85].CGColor;
                    v.layer.masksToBounds = YES;
                    v.autoresizingMask = (right ? NSViewMinXMargin : NSViewMaxXMargin) | (low ? NSViewMaxYMargin : NSViewMinYMargin);
                    layer.frame = v.bounds;
                    layer.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
                    [v.layer addSublayer:layer];
                    [host addSubview:v positioned:NSWindowAbove relativeTo:nil];
                    v.hidden = m->flags->camera_hidden;  // turned off before it showed (RECORD camoff)
                    m->preview_view = v;
                    fprintf(stderr, "[record] camera preview on screen (not in the clip)\n");
#endif
                });
            }

            // After closed is set: a show still queued on the main thread sees it and adds nothing.
            void hide_preview() {
                std::shared_ptr<CameraTrack> self = shared_from_this();
                dispatch_async(dispatch_get_main_queue(), ^{
#if TARGET_OS_IOS
                    if (self->preview_layer != nil) blitz::recorder_ui::remove_preview_layer((__bridge void*)self->preview_layer);
                    self->preview_layer = nil;
                    self->preview_rotation = nil;
#endif
                    [self->preview_view removeFromSuperview];
                    self->preview_view = nil;
                });
            }

        public:
            // The camera turned off or on for this clip (the pill): the bubble's picture goes (iOS: the bubble shows a
            // placeholder, recorder_ui_ios.mm reading the core) or comes back. Any thread.
            void set_preview_hidden(bool hidden) {
#if TARGET_OS_OSX
                std::weak_ptr<CameraTrack> weak = weak_from_this();
                dispatch_async(dispatch_get_main_queue(), ^{
                    auto m = weak.lock();
                    if (m && m->preview_view != nil) ((NSView*)m->preview_view).hidden = hidden;
                });
#else
                (void)hidden;
#endif
            }

        private:

            AVCaptureSession* session = nil;
            AVCaptureDevice* camera_device = nil;
            AVCaptureVideoDataOutput* output = nil;
            BlitzCameraDelegate* delegate = nil;
            NSMutableArray* observers = [NSMutableArray array];
            id preview_view = nil;  // the main thread's (set there, taken by hide_preview)
#if TARGET_OS_IOS
            AVCaptureDeviceRotationCoordinator* rotation = nil;
            AVCaptureDeviceRotationCoordinator* preview_rotation = nil;  // the main thread's, as preview_layer
            AVCaptureVideoPreviewLayer* preview_layer = nil;
            std::atomic<double> capture_angle{-1.0};  // the camera output's turn (apply_rotation), for the bubble's
#endif
            dispatch_source_t test_timer = nil;
            CVPixelBufferPoolRef test_pool = nullptr;
            std::mutex latest_mutex;
            CVPixelBufferRef latest = nullptr;  // PiP: the newest frame
            // Its own clip (queue).
            AVAssetWriter* writer = nil;
            AVAssetWriterInput* input = nil;
            AVAssetWriterInputPixelBufferAdaptor* adaptor = nil;
            bool writer_started = false, failed = false;
            int64_t last_tick = 0;
        };

        // PiP's pass: the camera's frame in a rounded rectangle with a thin light border, blended over the game's picture.
        const char* const pip_shader = R"(
#include <metal_stdlib>
using namespace metal;
struct P { float4 rect; float2 target; float radius; float border; };
struct V { float4 position [[position]]; float2 uv; };
vertex V pip_vs(uint vid [[vertex_id]], constant P& p [[buffer(0)]]) {
    float2 c = float2(float(vid & 1u), float(vid >> 1));
    float2 px = p.rect.xy + c * p.rect.zw;
    V o;
    o.position = float4(px.x / p.target.x * 2.0 - 1.0, 1.0 - px.y / p.target.y * 2.0, 0.0, 1.0);
    o.uv = c;
    return o;
}
fragment float4 pip_fs(V in [[stage_in]], constant P& p [[buffer(0)]], texture2d<float> cam [[texture(0)]]) {
    constexpr sampler s(filter::linear, address::clamp_to_edge);
    float2 half_size = p.rect.zw * 0.5;
    float2 q = abs(in.position.xy - (p.rect.xy + half_size)) - (half_size - p.radius);
    float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - p.radius;
    float alpha = clamp(0.5 - d, 0.0, 1.0);
    float3 rgb = cam.sample(s, in.uv).rgb;
    float ring = clamp(d + p.border + 0.5, 0.0, 1.0);
    rgb = mix(rgb, float3(1.0), ring * 0.85);
    return float4(rgb, alpha);
}
)";
        struct PipParams {
            float rect[4];
            float target[2];
            float radius;
            float border;
        };

        // The mic's cleanup (Config::mic_cleanup, Settings → Media → Mic Cleanup), on the tap's thread, 48 kHz mono: a high-pass
        // at 80 Hz (rumble, handling, the desk), a soft downward expander (below -50 dBFS, 2:1, at most -18 dB; opens in 5 ms,
        // closes over 150 ms, so words' ends aren't cut) and a gentle leveller (3:1 above -26 dBFS, 10 ms in, 150 ms out, +6 dB
        // after), the level measured and the gain set each 1 ms block and slid across it. A few microseconds a buffer.
        struct MicCleanup {
            float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
            float env_db = -90, gate_db = 0, comp_db = 0, gain = 1;
            float env_atk = 0, env_rel = 0, gate_open = 0, gate_close = 0, comp_atk = 0, comp_rel = 0;
            int block = 48;
            void init(float fs) {
                const float w = 2.0f * 3.14159265f * 80.0f / fs, cw = std::cos(w), alpha = std::sin(w) / (2.0f * 0.70710678f), a0 = 1.0f + alpha;
                b0 = (1.0f + cw) / 2.0f / a0;
                b1 = -(1.0f + cw) / a0;
                b2 = (1.0f + cw) / 2.0f / a0;
                a1 = -2.0f * cw / a0;
                a2 = (1.0f - alpha) / a0;
                block = std::max(1, int(fs / 1000.0f));
                auto coef = [](float ms) { return 1.0f - std::exp(-1.0f / ms); };  // per 1 ms block
                env_atk = coef(2.0f);
                env_rel = coef(60.0f);
                gate_open = coef(5.0f);
                gate_close = coef(150.0f);
                comp_atk = coef(10.0f);
                comp_rel = coef(150.0f);
            }
            void process(float* x, int n) {
                for (int start = 0; start < n; start += block) {
                    const int end = std::min(n, start + block);
                    float sum = 0;
                    for (int i = start; i < end; i++) {
                        const float in = x[i];
                        const float y = b0 * in + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
                        x2 = x1;
                        x1 = in;
                        y2 = y1;
                        y1 = y;
                        x[i] = y;
                        sum += y * y;
                    }
                    const float level_db = 10.0f * std::log10(sum / float(end - start) + 1e-12f);
                    env_db += (level_db > env_db ? env_atk : env_rel) * (level_db - env_db);
                    const float gate_target = env_db < -50.0f ? std::max(-18.0f, env_db + 50.0f) : 0.0f;  // 2:1 below
                    gate_db += (gate_target > gate_db ? gate_open : gate_close) * (gate_target - gate_db);
                    const float comp_target = env_db > -26.0f ? -(env_db + 26.0f) * (1.0f - 1.0f / 3.0f) : 0.0f;
                    comp_db += (comp_target < comp_db ? comp_atk : comp_rel) * (comp_target - comp_db);
                    const float next = std::pow(10.0f, (gate_db + comp_db + 6.0f) / 20.0f);
                    const float step = (next - gain) / float(end - start);
                    for (int i = start; i < end; i++) {
                        gain += step;
                        x[i] = std::clamp(x[i] * gain, -1.0f, 1.0f);
                    }
                    gain = next;
                }
            }
        };

        // The sound's going out of the device's own speaker (not headphones, AirPods, Bluetooth, AirPlay, a TV): the mic
        // will hear the game. iOS: the session's route; Mac: the default output, built in, its source the internal speakers.
        bool output_is_speaker() {
#if TARGET_OS_IOS
            AVAudioSessionRouteDescription* route = [AVAudioSession sharedInstance].currentRoute;
            bool speaker = false;
            for (AVAudioSessionPortDescription* out in route.outputs) {
                if ([out.portType isEqualToString:AVAudioSessionPortBuiltInSpeaker]) speaker = true;
                else return false;
            }
            return speaker;
#else
            AudioObjectPropertyAddress a{kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
            AudioDeviceID dev = 0;
            UInt32 size = sizeof dev;
            if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &size, &dev) != noErr || dev == 0) return false;
            UInt32 transport = 0;
            size = sizeof transport;
            a = {kAudioDevicePropertyTransportType, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
            if (AudioObjectGetPropertyData(dev, &a, 0, nullptr, &size, &transport) != noErr || transport != kAudioDeviceTransportTypeBuiltIn) return false;
            UInt32 source = 0;
            size = sizeof source;
            a = {kAudioDevicePropertyDataSource, kAudioDevicePropertyScopeOutput, kAudioObjectPropertyElementMain};
            if (AudioObjectGetPropertyData(dev, &a, 0, nullptr, &size, &source) != noErr) return true;  // built in, no sources: its speaker
            return source == 'ispk';  // internal speakers ('hdpn': headphones in the jack)
#endif
        }

        // The microphone's track. begin, restart and end run on mic_queue; tap on AVAudioEngine's tap thread.
        class MicTrack : public std::enable_shared_from_this<MicTrack> {
        public:
            AVAssetWriterInput* input = nil;
            CMAudioFormatDescriptionRef format = nullptr;
            dispatch_queue_t writer_queue = nil;
            dispatch_queue_t mic_queue = nil;
            std::shared_ptr<WriterFlags> flags;
            bool voice_processing = false;
            int64_t clock_start_ns = 0;
            std::atomic<bool> closed{false};
            std::atomic<bool> running{false};
            std::atomic<uint64_t> appended{0}, dropped{0}, resyncs{0};
            std::atomic<int64_t> drift_ms{0};
            std::atomic<bool> reanchor{false};  // set_paused(false): the next buffer goes exactly at its own time
            bool cleanup_on = true;  // Config::mic_cleanup
            MicCleanup cleanup;      // the tap thread's
            int64_t cleanup_ns = 0;
            int cleanup_buffers = 0;
            bool warned_echo = false;
            bool cleanup_ready = false;
            // The backend's mixer (on writer_queue): each buffer's samples at its place on the clip's 48 kHz clock.
            std::function<void(int64_t, const float*, int)> mix_sink;

            ~MicTrack() {
                if (format != nullptr) CFRelease(format);
            }

            // The clip's clock is steady_clock, AVAudioTime's mach_absolute_time: one moment read on both ties them.
            void anchor() {
                mach_timebase_info_data_t tb{};
                mach_timebase_info(&tb);
                ns_per_tick = tb.denom ? double(tb.numer) / double(tb.denom) : 1.0;
                anchor_steady_ns = steady_ns();
                anchor_host_ns = (int64_t)(double(mach_absolute_time()) * ns_per_tick);
            }

            // mic_queue: the session, the engine, the tap, the observers.
            void begin() {
                if (closed) return;
                NSError* e = nil;
#if TARGET_OS_IOS
                AVAudioSession* session = [AVAudioSession sharedInstance];
                saved_category = session.category;
                saved_mode = session.mode;
                saved_options = session.categoryOptions;
                // Mixing with others (SDL plays the game on its own queue), the speaker rather than the earpiece, and a
                // Bluetooth headset's mic (AirPods: the voice without the game's sound) or A2DP for the sound alone.
                const AVAudioSessionCategoryOptions options = AVAudioSessionCategoryOptionMixWithOthers | AVAudioSessionCategoryOptionDefaultToSpeaker |
                                                              AVAudioSessionCategoryOptionAllowBluetoothHFP | AVAudioSessionCategoryOptionAllowBluetoothA2DP;
                if (![session setCategory:AVAudioSessionCategoryPlayAndRecord mode:AVAudioSessionModeDefault options:options error:&e]) {
                    fprintf(stderr, "[record] mic: the audio session wouldn't take PlayAndRecord (%s): no mic in this clip\n",
                            e ? e.localizedDescription.UTF8String : "?");
                    return;
                }
                session_changed = true;
                [session setActive:YES error:nil];
#endif
                engine = [[AVAudioEngine alloc] init];
                if (voice_processing) {
                    // Echo cancelling, noise suppression, gain. Its echo reference is the engine's own output, not SDL's, so
                    // the game's sound from the speaker isn't taken out, and it can duck the game: off unless asked for
                    // (BLITZ_RECORD_MIC_VP=1). A headset's mic is the way to a voice without the game in it.
                    if (![engine.inputNode setVoiceProcessingEnabled:YES error:&e]) {
                        fprintf(stderr, "[record] mic: voice processing refused (%s)\n", e ? e.localizedDescription.UTF8String : "?");
                    }
                    else if (@available(iOS 17.0, macOS 14.0, *)) {
                        AVAudioVoiceProcessingOtherAudioDuckingConfiguration duck{};
                        duck.enableAdvancedDucking = NO;
                        duck.duckingLevel = AVAudioVoiceProcessingOtherAudioDuckingLevelMin;
                        engine.inputNode.voiceProcessingOtherAudioDuckingConfiguration = duck;
                    }
                }
                observe();
                if (!start_engine("started")) end_engine();
            }

            // mic_queue: after a configuration change (a route change: headphones, Bluetooth) or an interruption's end;
            // the input's format may be new.
            void restart(const char* why) {
                if (closed || engine == nil) return;
                [engine stop];
                [engine.inputNode removeTapOnBus:0];
                running = false;
#if TARGET_OS_IOS
                if (session_changed) [[AVAudioSession sharedInstance] setActive:YES error:nil];
#endif
                start_engine(why);
            }

            // mic_queue: everything put back. No more of the tap once this returns.
            void end() {
                closed = true;
                end_engine();
                unobserve();
#if TARGET_OS_IOS
                if (session_changed) {
                    NSError* e = nil;
                    if (![[AVAudioSession sharedInstance] setCategory:saved_category mode:saved_mode options:saved_options error:&e]) {
                        fprintf(stderr, "[record] mic: couldn't put the audio session back (%s)\n", e ? e.localizedDescription.UTF8String : "?");
                    }
                    else {
                        fprintf(stderr, "[record] mic: the audio session is back to %s\n", saved_category.UTF8String);
                    }
                    session_changed = false;
                }
#endif
            }

            // AVAudioEngine's tap thread.
            void tap(AVAudioPCMBuffer* buffer, AVAudioTime* when) {
                if (closed || buffer.frameLength == 0) return;
                std::lock_guard lock(tap_mutex);
                if (converter == nil || out_format == nil) return;
                if (!cleanup_ready) {
                    cleanup.init(float(mic_rate));
                    cleanup_ready = true;
                }
                const double ratio = double(mic_rate) / buffer.format.sampleRate;
                const AVAudioFrameCount capacity = (AVAudioFrameCount)std::ceil(double(buffer.frameLength) * ratio) + 64;
                AVAudioPCMBuffer* out = [[AVAudioPCMBuffer alloc] initWithPCMFormat:out_format frameCapacity:capacity];
                if (out == nil) return;
                __block bool given = false;
                NSError* e = nil;
                const AVAudioConverterOutputStatus st = [converter convertToBuffer:out error:&e
                                                                withInputFromBlock:^AVAudioBuffer*(AVAudioPacketCount, AVAudioConverterInputStatus* status) {
                    if (given) {
                        *status = AVAudioConverterInputStatus_NoDataNow;
                        return nil;
                    }
                    given = true;
                    *status = AVAudioConverterInputStatus_HaveData;
                    return buffer;
                }];
                int frames = (int)out.frameLength;
                if (st == AVAudioConverterOutputStatus_Error || frames <= 0) return;
                float* mono = (float*)out.audioBufferList->mBuffers[0].mData;
                // Where it goes: its capture time on the clip's clock, then on sample by sample.
                // Paused: left out (captured from the pause's start on), and after it the paused time taken off, as the core does.
                int64_t expected;
                if (when != nil && when.hostTimeValid) {
                    const int64_t host_ns = (int64_t)(double(when.hostTime) * ns_per_tick);
                    const int64_t steady_at = anchor_steady_ns + (host_ns - anchor_host_ns);
                    int64_t take_off = 0;
                    if (!flags->place(steady_at, take_off)) return;
                    expected = (int64_t)std::llround(double(steady_at - clock_start_ns - take_off) * mic_rate / 1e9);
                }
                else {
                    if (flags->paused()) return;
                    expected = started ? origin + written : -1;
                }
                if (!started) {
                    if (expected < 0) return;
                    started = true;
                    origin = expected;
                }
                int64_t pos = origin + written;
                if (reanchor && when != nil && when.hostTimeValid) {
                    // The first buffer after a pause: exactly at its own time, as the core places the game's (behind it,
                    // silence up to it on its own track: the mix's ring fills its own gaps; ahead of it, its start left out).
                    const int64_t d = pos - expected;
                    if (d >= frames) return;  // all of it before where the track's got to: the next one
                    reanchor = false;
                    if (d > 0) {
                        mono += d;
                        frames -= (int)d;
                    }
                    else if (d < 0 && -d <= mic_rate) {
                        std::vector<float> silence(size_t(-d), 0.0f);
                        CMSampleBufferRef gap = input != nil ? pcm_sample(silence.data(), (int)-d, 1, format, CMTimeMake(pos, mic_rate)) : nullptr;
                        if (gap != nullptr) {
                            std::shared_ptr<MicTrack> self = shared_from_this();
                            dispatch_async(writer_queue, ^{
                                if (self->flags->session_started && !self->flags->finished && self->input.readyForMoreMediaData) [self->input appendSampleBuffer:gap];
                                CFRelease(gap);
                            });
                        }
                        written += -d;
                    }
                    else if (d < 0) {
                        origin += -d;
                    }
                    fprintf(stderr, "[record] mic after the pause: %s %.1f ms\n", d > 0 ? "trimmed" : "silence", double(d > 0 ? d : -d) * 1000.0 / mic_rate);
                    pos = origin + written;
                }
                int64_t drift = pos - expected;
                const int64_t slack = mic_rate / 10;  // 100 ms
                if (drift < -slack) {  // behind (a pause: an interruption, a route change): a gap, then on from here
                    origin += -drift;
                    pos = expected;
                    resyncs++;
                    fprintf(stderr, "[record] mic re-placed: %lld ms behind\n", (long long)(-drift * 1000 / mic_rate));
                    drift = 0;
                }
                else if (drift > slack) {  // ahead: left out until the clock catches up (never back in time: the writer fails)
                    dropped++;
                    return;
                }
                drift_ms = drift * 1000 / mic_rate;
                written += frames;
                // Our cleanup (Settings → Media → Mic Cleanup): rumble out, the room quieter between words, the voice evened.
                if (cleanup_on) {
                    const int64_t t0 = steady_ns();
                    cleanup.process(mono, frames);
                    cleanup_ns += steady_ns() - t0;
                    if (++cleanup_buffers == 60) {
                        fprintf(stderr, "[record] mic cleanup: %.1f us a buffer (%.0f ms of sound) on the mic's thread: high-pass 80 Hz, gate below -50 dB, "
                                        "leveller 3:1 above -26 dB, +6 dB\n", double(cleanup_ns) / 60.0 / 1000.0, double(frames) * 1000.0 / mic_rate);
                    }
                }
                // Muted (the pill): silence in its place, so its track and the mix go on in step and unmuting is at once.
                if (flags->mic_muted) std::memset(mono, 0, size_t(frames) * sizeof(float));
                CMSampleBufferRef sample = input != nil ? pcm_sample(mono, frames, 1, format, CMTimeMake(pos, mic_rate)) : nullptr;
                if (sample == nullptr && input != nil) return;
                std::shared_ptr<MicTrack> self = shared_from_this();
                auto copy = mix_sink ? std::make_shared<std::vector<float>>(mono, mono + frames) : nullptr;
                dispatch_async(writer_queue, ^{
                    if (copy && self->mix_sink) self->mix_sink(pos, copy->data(), (int)copy->size());
                    // Before the first frame there's no session (that sound isn't in the clip); after close's finish, nothing.
                    // Added mid-clip: no track of its own, only the mix.
                    if (self->flags->session_started && !self->flags->finished) {
                        if (sample == nullptr) self->appended++;
                        else if (self->input.readyForMoreMediaData && [self->input appendSampleBuffer:sample]) self->appended++;
                        else self->dropped++;
                    }
                    if (sample != nullptr) CFRelease(sample);
                });
            }

        private:
            bool start_engine(const char* why) {
                AVAudioInputNode* node = engine.inputNode;
                AVAudioFormat* in_format = [node outputFormatForBus:0];
                if (in_format == nil || in_format.sampleRate <= 0 || in_format.channelCount == 0) {
                    fprintf(stderr, "[record] mic: no input to record from\n");
                    return false;
                }
                {
                    std::lock_guard lock(tap_mutex);
                    out_format = [[AVAudioFormat alloc] initWithCommonFormat:AVAudioPCMFormatFloat32 sampleRate:mic_rate channels:1 interleaved:YES];
                    converter = [[AVAudioConverter alloc] initFromFormat:in_format toFormat:out_format];
                    if (converter == nil) {
                        fprintf(stderr, "[record] mic: no converter from %.0f Hz %u ch\n", in_format.sampleRate, (unsigned)in_format.channelCount);
                        return false;
                    }
                    // Mono from the first channel (a multi-mic input's first), not a mix whose channels could cancel.
                    if (in_format.channelCount > 1) converter.channelMap = @[ @0 ];
                }
                std::weak_ptr<MicTrack> weak = weak_from_this();
                [node installTapOnBus:0 bufferSize:(AVAudioFrameCount)(in_format.sampleRate / 20) format:in_format
                                block:^(AVAudioPCMBuffer* buffer, AVAudioTime* when) {
                    if (auto m = weak.lock()) m->tap(buffer, when);
                }];
                [engine prepare];
                NSError* e = nil;
                if (![engine startAndReturnError:&e]) {
                    fprintf(stderr, "[record] mic: the engine wouldn't start (%s)\n", e ? e.localizedDescription.UTF8String : "?");
                    [node removeTapOnBus:0];
                    return false;
                }
                running = true;
                NSString* port = @"the default input";
#if TARGET_OS_IOS
                AVAudioSessionPortDescription* in_port = [AVAudioSession sharedInstance].currentRoute.inputs.firstObject;
                if (in_port != nil) port = in_port.portName;
#endif
                fprintf(stderr, "[record] mic %s: %.0f Hz %u ch from %s, to AAC 48000 Hz mono%s%s\n", why, in_format.sampleRate,
                        (unsigned)in_format.channelCount, port.UTF8String, voice_processing ? ", voice processing on" : "", cleanup_on ? ", our cleanup on" : "");
                if (@available(iOS 15.0, macOS 12.0, *)) {
                    // Voice Isolation and the like (Control Center's Mic Mode; the pill's mic held, on an iPhone).
                    const AVCaptureMicrophoneMode mode = AVCaptureDevice.activeMicrophoneMode;
                    fprintf(stderr, "[record] mic mode: %s (preferred: %ld)\n", mode == AVCaptureMicrophoneModeVoiceIsolation ? "Voice Isolation" :
                            mode == AVCaptureMicrophoneModeWideSpectrum ? "Wide Spectrum" : "Standard", (long)AVCaptureDevice.preferredMicrophoneMode);
                }
                // The game out of the phone's or the Mac's own speaker goes into the mic (and round): say so, once a clip.
                if (!warned_echo && output_is_speaker()) {
                    warned_echo = true;
                    fprintf(stderr, "[record] mic: the sound's coming out of the speaker: echo; toast\n");
                    blitz::post_status("Creator Mode: use headphones or turn the sound down (echo)");
                }
                return true;
            }

            void end_engine() {
                if (engine == nil) return;
                [engine stop];
                [engine.inputNode removeTapOnBus:0];
                running = false;
                engine = nil;
                std::lock_guard lock(tap_mutex);
                converter = nil;
            }

            void unobserve() {
                for (id token in observers) [[NSNotificationCenter defaultCenter] removeObserver:token];
                [observers removeAllObjects];
            }

            void observe() {
                std::weak_ptr<MicTrack> weak = weak_from_this();
                dispatch_queue_t q = mic_queue;
                NSNotificationCenter* center = [NSNotificationCenter defaultCenter];
                NSMutableArray* list = observers;
                auto on = [center, list](NSNotificationName name, id object, void (^block)(NSNotification*)) {
                    id token = [center addObserverForName:name object:object queue:nil usingBlock:block];
                    if (token != nil) [list addObject:token];
                };
                // A route or format change stops the engine; it's started again with the new input.
                on(AVAudioEngineConfigurationChangeNotification, engine, ^(NSNotification*) {
                    dispatch_async(q, ^{ if (auto m = weak.lock()) m->restart("started again after a configuration change"); });
                });
#if TARGET_OS_IOS
                AVAudioSession* session = [AVAudioSession sharedInstance];
                on(AVAudioSessionInterruptionNotification, session, ^(NSNotification* n) {
                    const NSUInteger type = [n.userInfo[AVAudioSessionInterruptionTypeKey] unsignedIntegerValue];
                    if (type == AVAudioSessionInterruptionTypeBegan) {
                        fprintf(stderr, "[record] mic: interrupted (a call, Siri, an alarm): paused, the picture goes on\n");
                        if (auto m = weak.lock()) m->running = false;
                    }
                    else {
                        dispatch_async(q, ^{ if (auto m = weak.lock()) m->restart("back after an interruption"); });
                    }
                });
                on(AVAudioSessionRouteChangeNotification, session, ^(NSNotification* n) {
                    const NSUInteger reason = [n.userInfo[AVAudioSessionRouteChangeReasonKey] unsignedIntegerValue];
                    AVAudioSessionRouteDescription* route = [AVAudioSession sharedInstance].currentRoute;
                    fprintf(stderr, "[record] audio route changed (reason %lu): in %s, out %s\n", (unsigned long)reason,
                            route.inputs.firstObject ? route.inputs.firstObject.portName.UTF8String : "none",
                            route.outputs.firstObject ? route.outputs.firstObject.portName.UTF8String : "none");
                });
                on(AVAudioSessionMediaServicesWereResetNotification, session, ^(NSNotification*) {
                    fprintf(stderr, "[record] mic: the system's media services were reset: starting the mic again\n");
                    dispatch_async(q, ^{
                        auto m = weak.lock();
                        if (!m || m->closed) return;
                        m->end_engine();
                        m->unobserve();
                        m->session_changed = false;
                        m->begin();
                    });
                });
#endif
            }

            AVAudioEngine* engine = nil;
            AVAudioConverter* converter = nil;  // tap_mutex
            AVAudioFormat* out_format = nil;    // tap_mutex
            std::mutex tap_mutex;
            NSMutableArray* observers = [NSMutableArray array];
            double ns_per_tick = 1.0;
            int64_t anchor_steady_ns = 0, anchor_host_ns = 0;
            bool started = false;  // the tap thread's, as are origin and written
            int64_t origin = 0, written = 0;
#if TARGET_OS_IOS
            bool session_changed = false;
            AVAudioSessionCategory saved_category = nil;
            AVAudioSessionMode saved_mode = nil;
            AVAudioSessionCategoryOptions saved_options = 0;
#endif
        };

        class AppleBackend : public Backend {
        public:
            ~AppleBackend() override {
                stop_thermal();
                if (cam_cache != nullptr) CFRelease(cam_cache);
                if (pool != nullptr) CVPixelBufferPoolRelease(pool);
                if (audio_format != nullptr) CFRelease(audio_format);
            }

            const char* name() const override { return codec_name; }

            bool open(const Config& c, std::string& error) override {
                config = c;
                codec_name = "AVFoundation on VideoToolbox";
                queue = dispatch_queue_create("blitz.recorder", DISPATCH_QUEUE_SERIAL);
                NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:c.path.c_str()]];
                [[NSFileManager defaultManager] removeItemAtURL:url error:nil];
                NSError* err = nil;
                writer = [AVAssetWriter assetWriterWithURL:url fileType:AVFileTypeQuickTimeMovie error:&err];
                if (writer == nil) {
                    error = err ? std::string(err.localizedDescription.UTF8String) : "AVAssetWriter";
                    return false;
                }
                // A fragment every 2 s: a clip cut off (the app killed, a crash, iOS ending it) still plays up to there.
                writer.movieFragmentInterval = CMTimeMake(2, 1);

                const double pixels = double(c.width) * double(c.height) / (1920.0 * 1080.0);
                const int kbps = c.video_kbps > 0 ? c.video_kbps : std::max(2000, int((c.codec == Codec::HEVC ? 5000.0 : 8000.0) * pixels));
                NSMutableDictionary* compression = [@{
                    AVVideoAverageBitRateKey: @(kbps * 1000),
                    AVVideoExpectedSourceFrameRateKey: @(c.fps),
                    AVVideoMaxKeyFrameIntervalKey: @(c.fps * 2),
                } mutableCopy];
                if (c.codec == Codec::H264) compression[AVVideoProfileLevelKey] = AVVideoProfileLevelH264HighAutoLevel;
                NSMutableDictionary* settings = [@{
                    AVVideoCodecKey: c.codec == Codec::HEVC ? AVVideoCodecTypeHEVC : AVVideoCodecTypeH264,
                    AVVideoWidthKey: @(c.width),
                    AVVideoHeightKey: @(c.height),
                    AVVideoCompressionPropertiesKey: compression,
                    AVVideoColorPropertiesKey: @{
                        AVVideoColorPrimariesKey: AVVideoColorPrimaries_ITU_R_709_2,
                        AVVideoTransferFunctionKey: AVVideoTransferFunction_ITU_R_709_2,
                        AVVideoYCbCrMatrixKey: AVVideoYCbCrMatrix_ITU_R_709_2,
                    },
                } mutableCopy];
#if TARGET_OS_OSX
                settings[AVVideoEncoderSpecificationKey] = @{ (__bridge NSString*)kVTVideoEncoderSpecification_EnableHardwareAcceleratedVideoEncoder: @YES };
#endif
                video = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:settings];
                video.expectsMediaDataInRealTime = YES;
                NSDictionary* buffer_attrs = @{
                    (__bridge NSString*)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA),
                    (__bridge NSString*)kCVPixelBufferWidthKey: @(c.width),
                    (__bridge NSString*)kCVPixelBufferHeightKey: @(c.height),
                    (__bridge NSString*)kCVPixelBufferIOSurfacePropertiesKey: @{},
                    (__bridge NSString*)kCVPixelBufferMetalCompatibilityKey: @YES,
                };
                adaptor = [AVAssetWriterInputPixelBufferAdaptor assetWriterInputPixelBufferAdaptorWithAssetWriterInput:video sourcePixelBufferAttributes:buffer_attrs];
                if (![writer canAddInput:video]) {
                    error = "the writer won't take this video format";
                    return false;
                }
                [writer addInput:video];

                AudioChannelLayout layout{};
                layout.mChannelLayoutTag = c.audio_channels == 1 ? kAudioChannelLayoutTag_Mono : kAudioChannelLayoutTag_Stereo;
                NSDictionary* audio_settings = @{
                    AVFormatIDKey: @(kAudioFormatMPEG4AAC),
                    AVSampleRateKey: @(c.audio_rate),
                    AVNumberOfChannelsKey: @(c.audio_channels),
                    AVEncoderBitRateKey: @(192000),
                    AVChannelLayoutKey: [NSData dataWithBytes:&layout length:sizeof layout],
                };
                audio = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio outputSettings:audio_settings];
                audio.expectsMediaDataInRealTime = YES;
                if ([writer canAddInput:audio]) [writer addInput:audio];
                else audio = nil;
                audio_format = pcm_format(c.audio_rate, c.audio_channels);
                if (audio_format == nullptr) audio = nil;

                // The microphone: its own track, added now (no input can be added once writing has started); its engine
                // starts once the player has allowed it (asked the first time, the clip already going).
                if (c.mic) open_mic(c);
                if (c.camera != CameraMode::Off) open_camera(c);

                NSDictionary* pool_attrs = @{ (__bridge NSString*)kCVPixelBufferPoolMinimumBufferCountKey: @(4) };
                if (CVPixelBufferPoolCreate(kCFAllocatorDefault, (__bridge CFDictionaryRef)pool_attrs, (__bridge CFDictionaryRef)buffer_attrs, &pool) != kCVReturnSuccess) {
                    error = "no pixel buffer pool";
                    return false;
                }

                if (![writer startWriting]) {
                    error = writer.error ? std::string(writer.error.localizedDescription.UTF8String) : "startWriting";
                    return false;
                }
                watch_thermal();
                if (mic) start_mic(false);
                if (camera) start_camera();
#if TARGET_OS_IOS
                blitz::recorder_ui::clip_started();  // the pill (and the bubble, once the camera's on)
#endif
                return true;
            }

            bool has_gpu_path(const char* api) const override { return api != nullptr && std::strcmp(api, "Metal") == 0; }

            bool acquire_surface(const char* api, void* native_device, GpuSurface& out) override {
                if (!has_gpu_path(api) || native_device == nullptr) return false;
                if (busy()) {
                    dropped++;
                    return false;
                }
                CVPixelBufferRef pb = new_buffer();
                if (pb == nullptr) return false;
                {
                    std::lock_guard lock(textures_mutex);
                    if (device == nil) device = (__bridge id<MTLDevice>)native_device;
                }
                id<MTLTexture> texture = texture_for(pb);
                if (texture == nil) {
                    CVPixelBufferRelease(pb);
                    return false;
                }
                out.native = (__bridge void*)texture;
                out.handle = pb;  // our reference, given back to push_surface or release_surface
                return true;
            }

            void push_surface(const GpuSurface& s, MediaTime pts) override {
                deliver((CVPixelBufferRef)s.handle, pts);
            }

            void release_surface(const GpuSurface& s) override {
                if (s.handle != nullptr) CVPixelBufferRelease((CVPixelBufferRef)s.handle);
            }

            void push_video_cpu(const uint8_t* bgra, int stride, MediaTime pts) override {
                if (busy()) {
                    dropped++;
                    return;
                }
                CVPixelBufferRef pb = new_buffer();
                if (pb == nullptr) return;
                CVPixelBufferLockBaseAddress(pb, 0);
                uint8_t* dst = (uint8_t*)CVPixelBufferGetBaseAddress(pb);
                const size_t dst_stride = CVPixelBufferGetBytesPerRow(pb);
                const size_t row = size_t(config.width) * 4;
                for (int y = 0; y < config.height; y++) std::memcpy(dst + dst_stride * size_t(y), bgra + size_t(stride) * size_t(y), row);
                CVPixelBufferUnlockBaseAddress(pb, 0);
                deliver(pb, pts);
            }

            void push_audio(const float* interleaved, int frames, MediaTime pts) override {
                if (audio == nil || audio_format == nullptr || frames <= 0) return;
                if (mixing) {
                    // Held on the writer queue until the mic has the same moment (mix_flush), then written with the voice in.
                    auto held = std::make_shared<HeldAudio>();
                    held->samples.assign(interleaved, interleaved + size_t(frames) * size_t(config.audio_channels));
                    held->pos = pts.value;
                    held->frames = frames;
                    held->since_ns = steady_ns();
                    // Not counted in depth: busy() reads it to drop video frames, and the held ~150 ms isn't the encoder's.
                    dispatch_async(queue, ^{
                        held_audio.push_back(std::move(*held));
                        mix_flush(false);
                    });
                    return;
                }
                CMSampleBufferRef sample = pcm_sample(interleaved, frames, config.audio_channels, audio_format, CMTimeMake(pts.value, pts.scale));
                if (sample == nullptr) return;
                depth++;
                std::shared_ptr<WriterFlags> f = flags;
                dispatch_async(queue, ^{
                    // Before the first frame there's no session: that sound isn't in the clip.
                    const bool started = f->session_started && !f->finished;
                    if (started && audio.readyForMoreMediaData) {
                        if (![audio appendSampleBuffer:sample]) audio_dropped++;
                    }
                    else if (started) {
                        audio_dropped++;
                    }
                    CFRelease(sample);
                    depth--;
                });
            }

            void set_paused(bool paused, int64_t began_ns, int64_t resumed_ns, int64_t total_ns) override {
                flags->set_pause(paused, began_ns, resumed_ns, total_ns);
                if (!paused && mic) mic->reanchor = true;
                if (!paused && queue != nil) {
                    // The game's sound held for the mix (mix_flush) waited the pause out: its 400 ms is from now, so the
                    // voice after the resume (placed where the pause began) still goes into it.
                    dispatch_async(queue, ^{
                        const int64_t now = steady_ns();
                        for (HeldAudio& h : held_audio) h.since_ns = now;
                    });
                }
            }

            void set_mic_muted(bool muted) override { flags->mic_muted = muted; }

            void discard() override { discarding = true; }  // the pill's trash: not into Photos

            void set_camera_hidden(bool hidden) override {
                flags->camera_hidden = hidden;
                if (camera) camera->set_preview_hidden(hidden);
            }

            bool mic_running() const override { return mic != nullptr; }
            bool camera_running() const override { return camera != nullptr; }
            bool mic_asking() const override { return mic != nullptr && mic_status == AVAuthorizationStatusNotDetermined; }
            bool camera_asking() const override { return camera != nullptr && camera_status == AVAuthorizationStatusNotDetermined; }

            Stats stats() const override {
                Stats s;
                s.video_written = written.load();
                s.video_dropped = dropped.load();
                s.audio_dropped = audio_dropped.load();
                s.queue_depth = depth.load();
                if (mic) {
                    s.mic_written = mic->appended.load();
                    s.mic_dropped = mic->dropped.load();
                    s.mic_drift_ms = mic->drift_ms.load();
                }
                if (camera) {
                    s.camera_frames = camera->frames.load();
                    if (config.camera == CameraMode::PiP) {
                        const uint64_t n = overlays_drawn.load(), cpu_n = overlays_set_up.load();
                        s.camera_written = n;
                        s.overlay_gpu_ms = n ? double(overlay_gpu_ns.load()) / double(n) / 1e6 : 0.0;
                        s.overlay_cpu_ms = cpu_n ? double(overlay_cpu_ns.load()) / double(cpu_n) / 1e6 : 0.0;
                    }
                    else {
                        s.camera_written = camera->written.load();
                    }
                }
                return s;
            }

            void will_close() override {
#if TARGET_OS_IOS
                // Leaving the app ends the clip: the file's finished before iOS suspends it. Asked for here, on the thread
                // that stops the clip (SDL's willResignActive), not later on the finishing one, so iOS can't suspend between.
                blitz::recorder_ui::clip_ended();
                std::lock_guard lock(bg_mutex);
                if (bg_task != UIBackgroundTaskInvalid) return;
                bg_task = [[UIApplication sharedApplication] beginBackgroundTaskWithName:@"Finish the clip" expirationHandler:^{
                    fprintf(stderr, "[record] iOS ended the background time before the clip was finished (it plays to its last fragment)\n");
                    end_background();
                }];
#endif
            }

            bool close(MediaTime end, std::string& error) override {
                if (writer == nil) return false;
                will_close();  // begun when the clip was stopped; here if it wasn't
                stop_thermal();
                // The mic first: its engine stopped, its tap gone and the audio session put back, so nothing more of it comes;
                // what it's handed over is on the writer's queue already, ahead of the finish below.
                if (mic) {
                    std::shared_ptr<MicTrack> m = mic;
                    m->closed = true;
                    dispatch_sync(m->mic_queue, ^{ m->end(); });
                    fprintf(stderr, "[record] mic: %llu buffers written, %llu dropped, %llu re-placed\n", (unsigned long long)m->appended.load(),
                            (unsigned long long)m->dropped.load(), (unsigned long long)m->resyncs.load());
                }
                // PiP frames still on the GPU: their completions append them (before the finish below).
                for (int i = 0; i < 400 && (overlays_in_flight.load() > 0 || pip_setup.load() == 1); i++) usleep(5000);
                if (camera) {
                    std::shared_ptr<CameraTrack> cam = camera;
                    cam->closed = true;
                    dispatch_sync(cam->queue, ^{ cam->end(end); });
                }
                __block bool started = false;
                AVAssetWriterInput* mic_input = mic ? mic->input : nil;
                dispatch_sync(queue, ^{
                    mix_flush(true);
                    started = flags->session_started;
                    if (started) {
                        [video markAsFinished];
                        if (audio != nil) [audio markAsFinished];
                        if (mic_input != nil) [mic_input markAsFinished];
                        [writer endSessionAtSourceTime:CMTimeMake(end.value, end.scale)];
                    }
                    flags->finished = true;
                });
                bool ok = false;
                if (!started) {
                    [writer cancelWriting];
                    error = "no frames came (is the game showing anything?)";
                }
                else {
                    dispatch_semaphore_t done = dispatch_semaphore_create(0);
                    [writer finishWritingWithCompletionHandler:^{ dispatch_semaphore_signal(done); }];
                    if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC)) != 0) {
                        error = "the writer didn't finish in 20 s";
                    }
                    else if (writer.status != AVAssetWriterStatusCompleted) {
                        error = writer.error ? std::string(writer.error.localizedDescription.UTF8String) : "the writer failed";
                    }
                    else {
                        ok = true;
                    }
                }
                {
                    std::lock_guard lock(textures_mutex);
                    textures.clear();
                }
#if TARGET_OS_IOS
                if (ok && config.photos && !discarding) save_to_photos();
                end_background();
#endif
                return ok;
            }

        private:
            bool busy() const { return depth.load() >= max_queued || !video.readyForMoreMediaData; }

            CVPixelBufferRef new_buffer() {
                CVPixelBufferRef pb = nullptr;
                NSDictionary* aux = @{ (__bridge NSString*)kCVPixelBufferPoolAllocationThresholdKey: @(max_queued + 4) };
                if (CVPixelBufferPoolCreatePixelBufferWithAuxAttributes(kCFAllocatorDefault, pool, (__bridge CFDictionaryRef)aux, &pb) != kCVReturnSuccess) {
                    dropped++;
                    return nullptr;
                }
                return pb;
            }

            // The MTLTexture over a pool buffer's IOSurface, made once per surface (on the renderer's device, or our own).
            id<MTLTexture> texture_for(CVPixelBufferRef pb) {
                IOSurfaceRef surface = CVPixelBufferGetIOSurface(pb);
                if (surface == nullptr) return nil;
                std::lock_guard lock(textures_mutex);
                if (device == nil) device = MTLCreateSystemDefaultDevice();  // the CPU path's PiP
                if (device == nil) return nil;
                auto it = textures.find(surface);
                if (it != textures.end()) return it->second;
                MTLTextureDescriptor* desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                                width:(NSUInteger)config.width
                                                                                               height:(NSUInteger)config.height
                                                                                            mipmapped:NO];
                desc.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
#if TARGET_OS_OSX
                desc.storageMode = device.hasUnifiedMemory ? MTLStorageModeShared : MTLStorageModeManaged;  // an Intel Mac's IOSurface
#else
                desc.storageMode = MTLStorageModeShared;
#endif
                id<MTLTexture> texture = [device newTextureWithDescriptor:desc iosurface:surface plane:0];
                if (texture == nil) return nil;
                if (textures.size() >= 16) textures.clear();  // the pool's moved on to new surfaces
                textures[surface] = texture;
                return texture;
            }

            // A finished game frame (takes pb's reference): with PiP and a camera frame to show, drawn over first.
            void deliver(CVPixelBufferRef pb, MediaTime pts) {
                if (pb == nullptr) return;
                if (camera && config.camera == CameraMode::PiP && !pip_failed) {
                    if (!pip_route) {
                        // Until the camera's first frame and the pass is ready, straight on; from then every frame goes
                        // through the overlay's command queue (drawn or not), so none overtakes another still on the GPU.
                        // The pass is made on a queue of its own: compiling its shader took 170 ms, a hitch here.
                        const int state = pip_setup.load();
                        if (state == 2) pip_route = true;
                        else if (state == 3) pip_failed = true;
                        else if (state == 0) {
                            CVPixelBufferRef first = camera->take_latest();
                            if (first != nullptr) {
                                CVPixelBufferRelease(first);
                                pip_setup = 1;
                                dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ pip_setup = setup_overlay() ? 2 : 3; });
                            }
                        }
                    }
                    if (pip_route) {
                        overlay(pb, pts);
                        return;
                    }
                }
                append(pb, pts);
            }

            // The mic's engine, once allowed (asked the first time; the clip goes on meanwhile). mid: added mid-clip (the
            // writer's queue running: the mixer's set up there, and the mic has no track of its own).
            void start_mic(bool mid) {
                std::shared_ptr<MicTrack> m = mic;
                m->writer_queue = queue;
                m->anchor();
                // The voice mixed into the game's track (team, 2026-11-29: Photos and the apps clips get posted to play
                // only a clip's first sound track, so a voice on its own track went unheard). Its own track stays in the
                // file, disabled, for an editor (BLITZ_RECORD_MIC_TRACK=own: only there, enabled, as before).
                const char* own = getenv("BLITZ_RECORD_MIC_TRACK");
                const bool mix = (audio != nil) && config.audio_rate == mic_rate && (mid || !(own != nullptr && std::strcmp(own, "own") == 0));
                if (mix) {
                    m->mix_sink = [this](int64_t pos, const float* data, int n) { mix_take(pos, data, n); };
                    if (mid) {
                        dispatch_sync(queue, ^{
                            mix_ring.assign(size_t(mic_rate) * 2, 0.0f);
                            mix_start = -1;
                            mix_end = 0;
                            mixing = true;
                        });
                    }
                    else {
                        mix_ring.assign(size_t(mic_rate) * 2, 0.0f);
                        mixing = true;
                    }
                    fprintf(stderr, "[record] mic: mixed into the game's track%s\n", mid ? " (added mid-clip: no track of its own)" : " (its own track kept, disabled)");
                }
                void (^begin)(void) = ^{ dispatch_async(m->mic_queue, ^{ m->begin(); }); };
                if (mic_status == AVAuthorizationStatusAuthorized) {
                    begin();
                }
                else {
                    fprintf(stderr, "[record] mic: asking the player for it\n");
                    [AVCaptureDevice requestAccessForMediaType:AVMediaTypeAudio completionHandler:^(BOOL granted) {
                        fprintf(stderr, "[record] mic: %s\n", granted ? "allowed" : "not allowed: no mic in this clip");
                        blitz::post_status(granted ? "Creator Mode: Mic on" : "Creator Mode: No mic access");
                        if (granted && !m->closed) begin();
                    }];
                }
            }

            // The camera's capture, once allowed (asked the first time).
            void start_camera() {
                std::shared_ptr<CameraTrack> cam = camera;
                cam->anchor.take();
                void (^begin)(void) = ^{ dispatch_async(cam->queue, ^{ cam->begin(); }); };
                if (camera_status == AVAuthorizationStatusAuthorized) {
                    begin();
                }
                else {
                    fprintf(stderr, "[record] camera: asking the player for it\n");
                    [AVCaptureDevice requestAccessForMediaType:AVMediaTypeVideo completionHandler:^(BOOL granted) {
                        fprintf(stderr, "[record] camera: %s\n", granted ? "allowed" : "not allowed: no camera in this clip");
                        blitz::post_status(granted ? "Creator Mode: Camera on" : "Creator Mode: No camera access");
                        if (granted && !cam->closed) begin();
                    }];
                }
            }

        public:
            // Mid-clip (the core's lock held): the mic, mixed in from now; no track of its own (none can be added now).
            bool add_mic() override {
                if (mic || audio == nil || config.audio_rate != mic_rate) return false;
                mic_status = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
                if (mic_status == AVAuthorizationStatusDenied || mic_status == AVAuthorizationStatusRestricted) {
                    fprintf(stderr, "[record] mic: not allowed: can't add it\n");
                    blitz::post_status("Creator Mode: No mic access");
                    return false;
                }
                auto m = std::make_shared<MicTrack>();
                m->flags = flags;
                m->voice_processing = config.mic_voice_processing;
                m->cleanup_on = config.mic_cleanup;
                m->clock_start_ns = config.clock_start_ns;
                m->mic_queue = dispatch_queue_create("blitz.recorder.mic", DISPATCH_QUEUE_SERIAL);
                m->format = pcm_format(mic_rate, 1);
                config.mic = true;
                dispatch_sync(queue, ^{ mic = m; });  // the mixer reads it on the writer's queue
                start_mic(true);
                return true;
            }

            // Mid-clip (the core's lock held): the camera, drawn into the picture from now.
            bool add_camera(bool preview) override {
                if (camera) return false;
                Config c = config;
                c.camera = CameraMode::PiP;
                c.camera_preview = preview;
                open_camera(c);
                if (!camera) return false;
                config.camera = CameraMode::PiP;
                config.camera_preview = preview;
                pip_route = pip_failed = false;
                pip_setup = 0;
                start_camera();
                return true;
            }

        private:
            bool setup_overlay() {
                id<MTLDevice> dev;
                {
                    std::lock_guard lock(textures_mutex);
                    if (device == nil) device = MTLCreateSystemDefaultDevice();
                    dev = device;
                }
                if (dev == nil) return false;
                NSError* e = nil;
                id<MTLLibrary> library = [dev newLibraryWithSource:[NSString stringWithUTF8String:pip_shader] options:nil error:&e];
                if (library == nil) {
                    fprintf(stderr, "[record] camera PiP: the shader didn't compile (%s): the clip goes on without it\n", e ? e.localizedDescription.UTF8String : "?");
                    return false;
                }
                MTLRenderPipelineDescriptor* desc = [[MTLRenderPipelineDescriptor alloc] init];
                desc.vertexFunction = [library newFunctionWithName:@"pip_vs"];
                desc.fragmentFunction = [library newFunctionWithName:@"pip_fs"];
                desc.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
                desc.colorAttachments[0].blendingEnabled = YES;
                desc.colorAttachments[0].sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
                desc.colorAttachments[0].destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
                desc.colorAttachments[0].sourceAlphaBlendFactor = MTLBlendFactorZero;
                desc.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOne;
                overlay_pipeline = [dev newRenderPipelineStateWithDescriptor:desc error:&e];
                overlay_queue = [dev newCommandQueue];
                if (overlay_pipeline == nil || overlay_queue == nil ||
                    CVMetalTextureCacheCreate(kCFAllocatorDefault, nullptr, dev, nullptr, &cam_cache) != kCVReturnSuccess) {
                    fprintf(stderr, "[record] camera PiP: no pipeline (%s): the clip goes on without it\n", e ? e.localizedDescription.UTF8String : "?");
                    return false;
                }
                fprintf(stderr, "[record] camera PiP: drawn in the %s corner, %.0f%% of the height\n",
                        config.pip_corner == 0 ? "top left" : config.pip_corner == 1 ? "top right" : config.pip_corner == 2 ? "bottom left" : "bottom right",
                        config.pip_size * 100.0f);
                return true;
            }

            // The present thread: the camera's latest frame drawn into pb's surface on our own command queue; the command
            // buffer's completion appends pb (they complete in order, so the frames stay in order).
            void overlay(CVPixelBufferRef pb, MediaTime pts) {
                const int64_t t0 = steady_ns();
                depth++;
                overlays_in_flight++;
                id<MTLCommandBuffer> cb = [overlay_queue commandBuffer];
                // Turned off (the pill): still through this queue, in order, but nothing drawn in.
                CVPixelBufferRef cam = flags->camera_hidden ? nullptr : camera->take_latest();
                CVMetalTextureRef cam_ref = nullptr;
                id<MTLTexture> cam_texture = nil;
                if (cam != nullptr) {
                    const size_t cw = CVPixelBufferGetWidth(cam), ch = CVPixelBufferGetHeight(cam);
                    if (CVMetalTextureCacheCreateTextureFromImage(kCFAllocatorDefault, cam_cache, cam, nullptr, MTLPixelFormatBGRA8Unorm, cw, ch, 0, &cam_ref) == kCVReturnSuccess) {
                        cam_texture = CVMetalTextureGetTexture(cam_ref);
                    }
                }
                id<MTLTexture> target = texture_for(pb);
                bool drawn = false;
                if (cb != nil && cam_texture != nil && target != nil) {
                    const float W = (float)config.width, H = (float)config.height;
                    const float h = H * config.pip_size;
                    const float w = h * float(cam_texture.width) / float(std::max<NSUInteger>(1, cam_texture.height));
                    const float margin = H * 0.03f;
                    const bool right = config.pip_corner == 1 || config.pip_corner == 3, bottom = config.pip_corner >= 2;
                    PipParams p{};
                    p.rect[0] = right ? W - w - margin : margin;
                    p.rect[1] = bottom ? H - h - margin : margin;
                    p.rect[2] = w;
                    p.rect[3] = h;
                    p.target[0] = W;
                    p.target[1] = H;
                    p.radius = h * 0.12f;
                    p.border = std::max(2.0f, H / 360.0f);
                    MTLRenderPassDescriptor* pass = [MTLRenderPassDescriptor renderPassDescriptor];
                    pass.colorAttachments[0].texture = target;
                    pass.colorAttachments[0].loadAction = MTLLoadActionLoad;
                    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
                    id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:pass];
                    if (enc != nil) {
                        [enc setRenderPipelineState:overlay_pipeline];
                        [enc setVertexBytes:&p length:sizeof p atIndex:0];
                        [enc setFragmentBytes:&p length:sizeof p atIndex:0];
                        [enc setFragmentTexture:cam_texture atIndex:0];
                        [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
                        [enc endEncoding];
                        drawn = true;
                    }
                }
                if (cb == nil) {  // no command buffer at all: on as it is
                    if (cam_ref) CFRelease(cam_ref);
                    if (cam) CVPixelBufferRelease(cam);
                    append(pb, pts, true);
                    overlays_in_flight--;
                    return;
                }
                [cb addCompletedHandler:^(id<MTLCommandBuffer> done) {
                    if (cam_ref) CFRelease(cam_ref);
                    if (cam) CVPixelBufferRelease(cam);
                    if (drawn && done.status == MTLCommandBufferStatusCompleted) {
                        overlays_drawn++;
                        overlay_gpu_ns += (uint64_t)std::max(0.0, (done.GPUEndTime - done.GPUStartTime) * 1e9);
                    }
                    append(pb, pts, true);
                    overlays_in_flight--;
                }];
                [cb commit];
                if ((++overlays_set_up % 300) == 0) CVMetalTextureCacheFlush(cam_cache, 0);
                overlay_cpu_ns += (uint64_t)(steady_ns() - t0);
            }

            void open_camera(const Config& c) {
                const char* test = getenv("BLITZ_RECORD_CAMERA_TEST");
                const bool test_pattern = test != nullptr && test[0] == '1';
                camera_status = test_pattern ? AVAuthorizationStatusAuthorized : [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo];
                if (camera_status == AVAuthorizationStatusDenied || camera_status == AVAuthorizationStatusRestricted) {
#if TARGET_OS_IOS
                    fprintf(stderr, "[record] camera: not allowed (Settings → Privacy & Security → Camera): recording without it\n");
#else
                    fprintf(stderr, "[record] camera: not allowed (System Settings → Privacy & Security → Camera): recording without it\n");
#endif
                    blitz::post_status("Creator Mode: No camera access");
                    return;
                }
                auto cam = std::make_shared<CameraTrack>();
                cam->config = c;
                cam->flags = flags;
                cam->queue = dispatch_queue_create("blitz.recorder.camera", DISPATCH_QUEUE_SERIAL);
                cam->test_pattern = test_pattern;
                camera = cam;
            }

            // Takes pb's reference. counted: depth was already counted for it (overlay).
            void append(CVPixelBufferRef pb, MediaTime pts, bool counted = false) {
                if (pb == nullptr) return;
                const CMTime t = CMTimeMake(pts.value, pts.scale);
                if (!counted) depth++;
                std::shared_ptr<WriterFlags> f = flags;
                const int64_t t_ns = pts.scale > 0 ? pts.value * (int64_t)1000000000 / pts.scale : 0;
                dispatch_async(queue, ^{
                    if (!f->finished) {
                        if (!f->session_started) {
                            [writer startSessionAtSourceTime:t];
                            f->session_start_ns = t_ns;
                            f->session_started = true;
                        }
                        if (video.readyForMoreMediaData && [adaptor appendPixelBuffer:pb withPresentationTime:t]) written++;
                        else dropped++;
                    }
                    CVPixelBufferRelease(pb);
                    depth--;
                });
            }

            void open_mic(const Config& c) {
                mic_status = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeAudio];
                if (mic_status == AVAuthorizationStatusDenied || mic_status == AVAuthorizationStatusRestricted) {
#if TARGET_OS_IOS
                    fprintf(stderr, "[record] mic: not allowed (Settings → Privacy & Security → Microphone): recording without it\n");
#else
                    fprintf(stderr, "[record] mic: not allowed (System Settings → Privacy & Security → Microphone): recording without it\n");
#endif
                    return;
                }
                auto m = std::make_shared<MicTrack>();
                m->flags = flags;
                m->voice_processing = c.mic_voice_processing;
                m->cleanup_on = c.mic_cleanup;
                m->clock_start_ns = c.clock_start_ns;
                m->mic_queue = dispatch_queue_create("blitz.recorder.mic", DISPATCH_QUEUE_SERIAL);
                m->format = pcm_format(mic_rate, 1);
                AudioChannelLayout layout{};
                layout.mChannelLayoutTag = kAudioChannelLayoutTag_Mono;
                NSDictionary* settings = @{
                    AVFormatIDKey: @(kAudioFormatMPEG4AAC),
                    AVSampleRateKey: @(mic_rate),
                    AVNumberOfChannelsKey: @1,
                    AVEncoderBitRateKey: @(96000),
                    AVChannelLayoutKey: [NSData dataWithBytes:&layout length:sizeof layout],
                };
                m->input = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio outputSettings:settings];
                m->input.expectsMediaDataInRealTime = YES;
                {
                    const char* own = getenv("BLITZ_RECORD_MIC_TRACK");
                    if (!(own != nullptr && std::strcmp(own, "own") == 0)) m->input.marksOutputTrackAsEnabled = NO;  // mixed in (open)
                }
                if (m->format == nullptr || ![writer canAddInput:m->input]) {
                    fprintf(stderr, "[record] mic: the writer won't take a second audio track: recording without it\n");
                    return;
                }
                [writer addInput:m->input];
                mic = m;
            }

            // The device's heat, logged as it changes; at critical the clip is ended (and finished, so it plays) before the
            // system slows everything right down.
            static const char* thermal_name(NSProcessInfoThermalState s) {
                switch (s) {
                    case NSProcessInfoThermalStateNominal: return "nominal";
                    case NSProcessInfoThermalStateFair: return "fair";
                    case NSProcessInfoThermalStateSerious: return "SERIOUS";
                    case NSProcessInfoThermalStateCritical: return "CRITICAL";
                }
                return "?";
            }

            void watch_thermal() {
                fprintf(stderr, "[record] thermal state: %s\n", thermal_name([NSProcessInfo processInfo].thermalState));
                thermal_token = [[NSNotificationCenter defaultCenter] addObserverForName:NSProcessInfoThermalStateDidChangeNotification object:nil queue:nil
                                                                              usingBlock:^(NSNotification*) {
                    const NSProcessInfoThermalState s = [NSProcessInfo processInfo].thermalState;
                    fprintf(stderr, "[record] thermal state: %s%s\n", thermal_name(s),
                            s == NSProcessInfoThermalStateSerious ? " (the device is hot: the system may slow it, frames may drop)" :
                            s == NSProcessInfoThermalStateCritical ? ": ending the clip" : "");
                    if (s == NSProcessInfoThermalStateCritical) {
                        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{ blitz::recorder::stop("the device is too hot"); });
                    }
                }];
            }

            void stop_thermal() {
                if (thermal_token != nil) [[NSNotificationCenter defaultCenter] removeObserver:thermal_token];
                thermal_token = nil;
            }

#if TARGET_OS_IOS
            void end_background() {
                std::lock_guard lock(bg_mutex);
                if (bg_task != UIBackgroundTaskInvalid) [[UIApplication sharedApplication] endBackgroundTask:bg_task];
                bg_task = UIBackgroundTaskInvalid;
            }

            // Into Photos too (Settings → Media's Clips to Photos, on unless turned off; BLITZ_RECORD_PHOTOS): media_ios.mm's
            // add-only access, asked the first time. The file stays in Recordings.
            void save_to_photos() {
                blitz::ios_save_clip_to_photos(config.path, [](bool ok, const std::string& why) {
                    fprintf(stderr, "[record] Photos: %s%s\n", ok ? "the clip is in the library" : "couldn't add the clip: ", why.c_str());
                    blitz::post_status(ok ? "Media: saved to Photos" : "Media: not saved to Photos");
                });
            }
#endif

            Config config;
            const char* codec_name = "AVFoundation";
            AVAssetWriter* writer = nil;
            AVAssetWriterInput* video = nil;
            AVAssetWriterInputPixelBufferAdaptor* adaptor = nil;
            AVAssetWriterInput* audio = nil;
            CMAudioFormatDescriptionRef audio_format = nullptr;
            CVPixelBufferPoolRef pool = nullptr;
            dispatch_queue_t queue = nil;
            std::shared_ptr<WriterFlags> flags = std::make_shared<WriterFlags>();
            std::shared_ptr<MicTrack> mic;  // null without the mic (not asked for, or not allowed)
            AVAuthorizationStatus mic_status = AVAuthorizationStatusNotDetermined;
            id thermal_token = nil;
            // The camera, and PiP's pass (the present thread's, but for the counters).
            std::shared_ptr<CameraTrack> camera;  // null without it (not asked for, or not allowed)
            AVAuthorizationStatus camera_status = AVAuthorizationStatusNotDetermined;
            bool pip_route = false, pip_failed = false;  // the present thread's
            std::atomic<int> pip_setup{0};               // the pass: 0 not begun, 1 being made, 2 ready, 3 failed
            id<MTLCommandQueue> overlay_queue = nil;
            id<MTLRenderPipelineState> overlay_pipeline = nil;
            CVMetalTextureCacheRef cam_cache = nullptr;
            std::atomic<int> overlays_in_flight{0};
            std::atomic<uint64_t> overlays_drawn{0}, overlays_set_up{0}, overlay_gpu_ns{0}, overlay_cpu_ns{0};
#if TARGET_OS_IOS
            std::mutex bg_mutex;
            UIBackgroundTaskIdentifier bg_task = UIBackgroundTaskInvalid;
#endif
            std::mutex textures_mutex;
            id<MTLDevice> device = nil;
            std::unordered_map<IOSurfaceRef, id<MTLTexture>> textures;
            std::atomic<int> depth{0};

            // The mic mixed into the game's track. All on the writer queue (queue): the game's buffers wait in held_audio
            // until the mic's samples reach their end (the game's are stamped when they'll be heard, ~100 ms ahead; the
            // mic's when captured, arriving ~20 ms after), at most 400 ms, and not at all while the mic isn't running (not
            // allowed yet, refused, interrupted). The mic's last 2 s are in mix_ring, by their place on the clip's clock.
            struct HeldAudio {
                std::vector<float> samples;
                int64_t pos = 0;
                int frames = 0;
                int64_t since_ns = 0;
            };
            std::atomic<bool> mixing{false};  // push_audio reads it on the audio thread
            std::deque<HeldAudio> held_audio;
            std::vector<float> mix_ring;
            int64_t mix_start = -1, mix_end = 0;  // the mic's samples in the ring: [mix_start, mix_end), the last 2 s of it

            void mix_take(int64_t pos, const float* data, int n) {
                const int64_t ring = (int64_t)mix_ring.size();
                if (ring == 0 || n <= 0) return;
                if (mix_start < 0) mix_start = mix_end = pos;
                if (pos < mix_end) {  // never back in time (the tap doesn't go back; this is for safety)
                    const int64_t skip = mix_end - pos;
                    if (skip >= n) return;
                    data += skip;
                    n -= (int)skip;
                    pos = mix_end;
                }
                for (int64_t q = std::max(mix_end, pos - ring); q < pos; q++) mix_ring[size_t(q % ring)] = 0.0f;  // a gap: silence
                for (int i = 0; i < n; i++) mix_ring[size_t((pos + i) % ring)] = data[i];
                mix_end = pos + n;
                mix_flush(false);
            }

            void mix_flush(bool all) {
                const int64_t ring = (int64_t)mix_ring.size();
                const bool live = mic && mic->running.load();
                const int64_t now = steady_ns();
                const int ch = config.audio_channels;
                while (!held_audio.empty()) {
                    HeldAudio& h = held_audio.front();
                    // Paused: held without the 400 ms (set_paused starts it again at the resume): the voice placed after the
                    // resume, where the pause began, is the same moment as this sound's.
                    const bool ready = all || mix_end >= h.pos + h.frames || (!flags->paused() && (!live || now - h.since_ns > 400000000));
                    if (!ready) break;
                    for (int i = 0; i < h.frames; i++) {
                        const int64_t q = h.pos + i;
                        if (q < mix_start || q >= mix_end || q < mix_end - ring) continue;
                        const float v = mix_ring[size_t(q % ring)];
                        for (int c = 0; c < ch; c++) {
                            float& x = h.samples[size_t(i) * size_t(ch) + size_t(c)];
                            x = std::clamp(x + v, -1.0f, 1.0f);
                        }
                    }
                    CMSampleBufferRef sample = pcm_sample(h.samples.data(), h.frames, ch, audio_format, CMTimeMake(h.pos, config.audio_rate));
                    if (sample != nullptr) {
                        const bool started = flags->session_started && !flags->finished;
                        if (started && audio.readyForMoreMediaData) {
                            if (![audio appendSampleBuffer:sample]) audio_dropped++;
                        }
                        else if (started) {
                            audio_dropped++;
                        }
                        CFRelease(sample);
                    }
                    held_audio.pop_front();
                }
            }
            std::atomic<uint64_t> written{0}, dropped{0}, audio_dropped{0};
            std::atomic<bool> discarding{false};
        };
    }

    std::unique_ptr<Backend> make_platform_backend() { return std::make_unique<AppleBackend>(); }
}

@implementation BlitzCameraDelegate
- (void)captureOutput:(AVCaptureOutput*)output didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer fromConnection:(AVCaptureConnection*)connection {
    if (auto t = track.lock()) t->frame(sampleBuffer);
}
- (void)captureOutput:(AVCaptureOutput*)output didDropSampleBuffer:(CMSampleBufferRef)sampleBuffer fromConnection:(AVCaptureConnection*)connection {
    if (auto t = track.lock()) t->dropped++;
}
@end
