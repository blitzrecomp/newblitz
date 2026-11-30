// The recorder's pill on Android (recorder_ui.h, docs/RECORDER.md "The pill on Android"): the views are Java's
// (platform/android/java/.../BlitzRecorderPill.java, over SDL's surface), driven from here: the core tells the activity the
// shortcut was held or a clip started or ended, and the pill asks the core what the clip is doing and works its buttons
// through the natives below. No mic, camera or bubble: Android's recorder hasn't got them.
#include <cstdio>
#include <cstring>
#include <string>

#include <jni.h>

#include "SDL2/SDL_system.h"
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
    // A static method of the activity's class (FindClass from a thread SDL started finds only system classes, so it's reached
    // through the activity object, as platform_android.cpp does). Returns the jboolean, or fallback if it isn't there.
    bool call_activity(const char* name, const char* sig, bool has_arg, bool arg, bool fallback) {
        JNIEnv* env = (JNIEnv*)SDL_AndroidGetJNIEnv();
        if (env == nullptr) return fallback;
        jobject activity = (jobject)SDL_AndroidGetActivity();
        if (activity == nullptr) return fallback;
        jclass cls = env->GetObjectClass(activity);
        bool result = fallback;
        jmethodID m = cls ? env->GetStaticMethodID(cls, name, sig) : nullptr;
        if (m == nullptr) {
            env->ExceptionClear();
        }
        else if (sig[std::strlen(sig) - 1] == 'Z') {  // returns a boolean
            result = has_arg ? env->CallStaticBooleanMethod(cls, m, (jboolean)arg) : env->CallStaticBooleanMethod(cls, m);
        }
        else {
            if (has_arg) env->CallStaticVoidMethod(cls, m, (jboolean)arg);
            else env->CallStaticVoidMethod(cls, m);
        }
        if (env->ExceptionCheck()) {
            env->ExceptionDescribe();
            env->ExceptionClear();
            fprintf(stderr, "[record] %s threw\n", name);
            result = fallback;
        }
        if (cls) env->DeleteLocalRef(cls);
        env->DeleteLocalRef(activity);
        return result;
    }
}

namespace blitz::recorder_ui {
    // True: the activity has the pill (a touch screen) and takes the hold from here. False (an Android TV): the caller toggles.
    bool hold() { return call_activity("recorderHold", "()Z", false, false, false); }

    void clip_started() { call_activity("recorderClip", "(Z)V", true, true, false); }

    void clip_ended() { call_activity("recorderClip", "(Z)V", true, false, false); }
}

// ---- The pill's natives (BlitzRecorderPill, the main thread) ------------------------------------------------------------

extern "C" JNIEXPORT jint JNICALL Java_com_blitzrecomp_newblitz_BlitzRecorderPill_nativeState(JNIEnv*, jclass) {
    // BlitzRecorderPill's ACTIVE, PAUSED, TRIP, SETTINGS, TOUCH_MODE, IDLE.
    int st = 0;
    if (blitz::recorder::active()) st |= 1;
    if (blitz::recorder::paused()) st |= 2;
    if (blitz::media_recorder_in_settings()) st |= 4;
    if (blitz::media_settings_open()) st |= 8;
    if (blitz::touch_controls_touch_mode()) st |= 16;
    if (blitz::recorder::status() == "idle") st |= 32;
    return st;
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_blitzrecomp_newblitz_BlitzRecorderPill_nativeAction(JNIEnv*, jclass, jint what) {
    switch (what) {
        case 0: {  // ● Record: Settings → Media's options, without the mic and the camera (none here yet)
            if (blitz::recorder::active()) return JNI_FALSE;
            blitz::recorder::Options o = blitz::recorder::options_from_env();
            o.mic = false;
            o.camera = "off";
            o.camera_preview = false;
            fprintf(stderr, "[record] the pill's record\n");
            if (blitz::recorder::start(o)) return JNI_TRUE;
            blitz::post_status("Creator Mode: not started, try again in a moment");
            return JNI_FALSE;
        }
        case 1:  // ⏸ / ▶
            return (blitz::recorder::paused() ? blitz::recorder::resume() : blitz::recorder::pause()) ? JNI_TRUE : JNI_FALSE;
        case 2:
            blitz::recorder::stop("the pill's stop");
            return JNI_TRUE;
        case 3:  // the trash, once the player said Throw Away
            blitz::recorder::discard("the pill's trash");
            return JNI_TRUE;
        case 4:  // the gear: paused (if recording) and Settings → Media, on the next UI tick (media.cpp)
            blitz::media_recorder_settings();
            return JNI_TRUE;
        case 5:  // Back: Settings closed and the clip resumed
            blitz::media_recorder_back();
            return JNI_TRUE;
        case 6:  // the shortcut held while recording: stopped and saved
            blitz::recorder::stop("the shortcut held");
            return JNI_TRUE;
        default:
            return JNI_FALSE;
    }
}

extern "C" JNIEXPORT jboolean JNICALL Java_com_blitzrecomp_newblitz_BlitzRecorderPill_nativeOverlap(JNIEnv*, jclass, jfloat x0, jfloat y0, jfloat x1, jfloat y1) {
    return blitz::touch_controls_overlap(x0, y0, x1, y1) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jfloat JNICALL Java_com_blitzrecomp_newblitz_BlitzRecorderPill_nativeBandTop(JNIEnv*, jclass) {
    float top = 0.14f, bottom = 0.40f;
    blitz::touch_controls_right_band(&top, &bottom);
    return top;
}
