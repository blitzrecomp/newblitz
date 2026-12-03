// Settings → Media on an iPhone or iPad (src/main/media.cpp): a recorded clip played, put in Photos or shared. UIKit and
// Photos only run in here; media.cpp and the recorder call these through blitz_media.h. Every call may come from any
// thread: the UI parts go to the main queue.
#import <AVFoundation/AVFoundation.h>
#import <AVKit/AVKit.h>
#import <Photos/Photos.h>
#import <UIKit/UIKit.h>

#include "blitz_media.h"

namespace {
    NSURL* clip_url(const std::string& path) { return [NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()]]; }

    // The view controller on top: the game's own (SDL's), or whatever is already presented over it.
    UIViewController* top_controller() {
        UIWindow* window = nil;
        for (UIScene* scene in [UIApplication sharedApplication].connectedScenes) {
            if (![scene isKindOfClass:[UIWindowScene class]]) continue;
            for (UIWindow* w in ((UIWindowScene*)scene).windows) {
                if (w.isKeyWindow) window = w;
            }
            if (window == nil) window = ((UIWindowScene*)scene).windows.firstObject;
            if (window != nil) break;
        }
        UIViewController* vc = window.rootViewController;
        while (vc.presentedViewController != nil) vc = vc.presentedViewController;
        return vc;
    }
}

namespace blitz {
    // Add-only access to the library, asked the first time; the file stays where it is. Runs in a background task so a clip
    // finished as the app leaves the screen still gets in.
    void ios_save_clip_to_photos(const std::string& path, std::function<void(bool ok, const std::string& why)> done) {
        NSURL* url = clip_url(path);
        __block UIBackgroundTaskIdentifier task = UIBackgroundTaskInvalid;
        auto finish = [done](bool ok, const std::string& why) {
            if (done) done(ok, why);
        };
        void (^end)(void) = ^{
            if (task != UIBackgroundTaskInvalid) [[UIApplication sharedApplication] endBackgroundTask:task];
            task = UIBackgroundTaskInvalid;
        };
        task = [[UIApplication sharedApplication] beginBackgroundTaskWithName:@"Clip to Photos" expirationHandler:end];
        [PHPhotoLibrary requestAuthorizationForAccessLevel:PHAccessLevelAddOnly handler:^(PHAuthorizationStatus status) {
            if (status != PHAuthorizationStatusAuthorized && status != PHAuthorizationStatusLimited) {
                finish(false, "Photos isn't allowed (Settings, New Blitz)");
                end();
                return;
            }
            [[PHPhotoLibrary sharedPhotoLibrary] performChanges:^{
                [PHAssetChangeRequest creationRequestForAssetFromVideoAtFileURL:url];
            } completionHandler:^(BOOL success, NSError* e) {
                finish(success, success ? "" : (e ? e.localizedDescription.UTF8String : "?"));
                end();
            }];
        }];
    }

    // A screenshot (capture.cpp) into Photos, as a clip goes: add-only, asked the first time; the PNG stays in Files.
    void ios_save_image_to_photos(const std::string& path, std::function<void(bool ok, const std::string& why)> done) {
        NSURL* url = clip_url(path);
        [PHPhotoLibrary requestAuthorizationForAccessLevel:PHAccessLevelAddOnly handler:^(PHAuthorizationStatus status) {
            if (status != PHAuthorizationStatusAuthorized && status != PHAuthorizationStatusLimited) {
                if (done) done(false, "Photos isn't allowed (Settings, New Blitz)");
                return;
            }
            [[PHPhotoLibrary sharedPhotoLibrary] performChanges:^{
                [PHAssetChangeRequest creationRequestForAssetFromImageAtFileURL:url];
            } completionHandler:^(BOOL success, NSError* e) {
                if (done) done(success, success ? "" : (e ? e.localizedDescription.UTF8String : "?"));
            }];
        }];
    }

    void ios_play_clip(const std::string& path) {
        NSURL* url = clip_url(path);
        dispatch_async(dispatch_get_main_queue(), ^{
            UIViewController* top = top_controller();
            if (top == nil) return;
            AVPlayerViewController* player = [[AVPlayerViewController alloc] init];
            player.player = [AVPlayer playerWithURL:url];
            [top presentViewController:player animated:YES completion:^{ [player.player play]; }];
        });
    }

    void ios_share_clip(const std::string& path) {
        NSURL* url = clip_url(path);
        dispatch_async(dispatch_get_main_queue(), ^{
            UIViewController* top = top_controller();
            if (top == nil) return;
            UIActivityViewController* sheet = [[UIActivityViewController alloc] initWithActivityItems:@[url] applicationActivities:nil];
            // An iPad shows it as a popover, which needs somewhere to point (an iPhone ignores this).
            UIPopoverPresentationController* pop = sheet.popoverPresentationController;
            if (pop != nil) {
                pop.sourceView = top.view;
                pop.sourceRect = CGRectMake(CGRectGetMidX(top.view.bounds), CGRectGetMidY(top.view.bounds), 1, 1);
                pop.permittedArrowDirections = 0;
            }
            [top presentViewController:sheet animated:YES completion:nil];
        });
    }
}
