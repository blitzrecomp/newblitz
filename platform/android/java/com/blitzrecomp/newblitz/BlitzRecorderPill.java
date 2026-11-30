package com.blitzrecomp.newblitz;

import android.app.AlertDialog;
import android.content.Context;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.drawable.GradientDrawable;
import android.os.Handler;
import android.os.Looper;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.ViewGroup;
import android.widget.RelativeLayout;
import java.util.Locale;

/**
 * The recorder's pill on an Android screen (docs/RECORDER.md "The pill on Android"), the iPhone's (recorder_ui_ios.mm) without
 * the mic, the camera and the camera's bubble, which Android's recorder hasn't got. Native views over SDL's surface, so never
 * in the clip (the recorder takes RT64's frames, not the screen).
 *
 * - Brought up by the recorder's shortcut held (☰ 3 s, hotkey + Select 3 s, live RECORD hold: recorder::hold →
 *   recorder_ui_android.cpp → BlitzActivity.recorderHold), not recording yet: ● Record, the gear (Settings → Media), ✕.
 *   While recording: ⏸ Pause / ▶ Resume, ■ Stop (saved; the pill stays), the trash (asks "Throw this clip away?", then the
 *   clip's thrown away, nothing to the gallery), the gear (the clip paused, Settings → Media; the pill a Back button that
 *   closes Settings and resumes). Held again: put away, or, while recording, stopped and saved (and put away). A clip started
 *   some other way (live RECORD start) brings it up too, and it goes when that clip ends.
 * - On the game's own window (SDL's surface, where the touch controls are), so on a Surface Duo or a BLITZ DS it's on the
 *   panel with the controls and never over the hinge; positions are fractions of that window.
 * - Dragged by a finger; where it was left is remembered twice (SharedPreferences), one spot for when the touch controls
 *   are what's played with and one for a controller (touch_controls_touch_mode). By default on the right under the touch
 *   controls' top row, moved left until it covers none of their buttons (touch_controls_overlap).
 * - Its buttons 44 dp, icons drawn here (no resources). Not focusable: a controller's D-pad stays the game's.
 *
 * All on the main thread; the core is asked what the clip is doing 4 times a second (live commands show on it too).
 */
final class BlitzRecorderPill {
    // nativeState's bits (recorder_ui_android.cpp).
    static final int ACTIVE = 1, PAUSED = 2, TRIP = 4, SETTINGS = 8, TOUCH_MODE = 16, IDLE = 32;
    // nativeAction's.
    static final int RECORD = 0, PAUSE_RESUME = 1, STOP = 2, DISCARD = 3, OPEN_SETTINGS = 4, BACK = 5, STOP_HELD = 6;

    static native int nativeState();
    static native boolean nativeAction(int what);
    static native boolean nativeOverlap(float x0, float y0, float x1, float y1);
    static native float nativeBandTop();

    private static final String PREFS = "BlitzRecorderPill";
    private static final String[] MODES = {"controller", "touch"};
    private static final float BUTTON_DP = 44;

    private final BlitzActivity activity;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final float density;

    private Pill pill;
    private Icon rec, stop, trash, gear, close, back;
    private boolean open;        // the player brought it up (the shortcut held); a clip shows it anyway
    private boolean seenActive;  // it has seen its clip recording (until then a start may be on its way)
    private boolean asking;      // the trash's question is up
    private int mode = -1;       // 0 a controller, 1 the touch controls
    private int shown = -1;      // the state refresh last showed
    private boolean told;
    private View watched;        // the surface whose layout changes move it
    private final View.OnLayoutChangeListener relayout = (v, l, t, r, b, ol, ot, or, ob) -> place();
    // Each mode's spot: the pill's centre, fractions of the game's window; set once it's been dragged.
    private final float[] spotX = new float[2], spotY = new float[2];
    private final boolean[] spotSet = new boolean[2];
    private boolean loaded;

    BlitzRecorderPill(BlitzActivity activity) {
        this.activity = activity;
        this.density = activity.getResources().getDisplayMetrics().density;
    }

    /** No touch screen (an Android TV): no pill, the hold starts and stops a clip itself. */
    static boolean touchScreen(Context c) {
        return c.getPackageManager().hasSystemFeature(PackageManager.FEATURE_TOUCHSCREEN);
    }

    private static void log(String line) {
        try { BlitzActivity.nativeLog(line); } catch (UnsatisfiedLinkError e) { /* the game isn't loaded */ }
    }

    // ---- From native code, on the main thread -------------------------------------------------------------------------

    /** The shortcut held: up (not recording yet), put away, or, while recording, stopped and saved and put away. */
    void hold() {
        final int st = state();
        if ((st & ACTIVE) != 0) {
            open = false;
            nativeAction(STOP_HELD);
            refresh();
        } else if (pill != null) {
            open = false;
            log("[record] the pill put away");
            teardown();
        } else {
            open = true;
            ensure();
            log("[record] the pill is up (not recording yet)");
        }
    }

    /** A clip started (shown, whoever started it) or ended (gone unless the player brought it up). */
    void clip(boolean started) {
        if (started) {
            ensure();
            shown = -1;
            refresh();
        } else if (pill != null) {
            if (!open) teardown();
            else {
                told = false;
                shown = -1;
                refresh();
            }
        }
    }

    // ---- The views ------------------------------------------------------------------------------------------------------

    private static int state() {
        try { return nativeState(); } catch (UnsatisfiedLinkError e) { return IDLE; }
    }

    private int px(float dp) { return Math.round(dp * density); }

    private void ensure() {
        if (pill != null) return;
        ViewGroup layout = BlitzActivity.gameLayout();
        if (layout == null) return;
        load();
        pill = new Pill(activity);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0x9E000000);  // black at 0.62
        bg.setStroke(Math.max(1, px(1)), 0x59FFFFFF);  // white at 0.35
        pill.setBackground(bg);
        rec = new Icon(activity, Icon.RECORD, "Record", v -> record());
        stop = new Icon(activity, Icon.STOP, "Stop and save the clip", v -> { nativeAction(STOP); refresh(); });
        trash = new Icon(activity, Icon.TRASH, "Throw the clip away", v -> trash());
        gear = new Icon(activity, Icon.GEAR, "Media settings", v -> { nativeAction(OPEN_SETTINGS); refresh(); });
        close = new Icon(activity, Icon.CLOSE, "Close Creator Mode", v -> {
            if ((state() & ACTIVE) != 0) return;
            open = false;
            log("[record] the pill closed");
            teardown();
        });
        back = new Icon(activity, Icon.BACK, "Back to the game", v -> { nativeAction(BACK); refresh(); });
        for (Icon i : new Icon[] {rec, stop, trash, gear, close, back}) pill.addView(i);
        RelativeLayout.LayoutParams p = new RelativeLayout.LayoutParams(px(100), px(BUTTON_DP));
        p.addRule(RelativeLayout.ALIGN_PARENT_LEFT);
        p.addRule(RelativeLayout.ALIGN_PARENT_TOP);
        layout.addView(pill, p);
        pill.bringToFront();
        watch();
        told = false;
        shown = -1;
        mode = -1;
        seenActive = false;
        refresh();
        ui.postDelayed(tick, 250);
    }

    private final Runnable tick = new Runnable() {
        @Override public void run() {
            if (pill == null) return;
            refresh();
            if (pill != null) ui.postDelayed(this, 250);
        }
    };

    private void watch() {
        View s = BlitzActivity.gameSurface();
        if (s == watched) return;
        if (watched != null) watched.removeOnLayoutChangeListener(relayout);
        watched = s;
        if (s != null) s.addOnLayoutChangeListener(relayout);
    }

    private void teardown() {
        ui.removeCallbacks(tick);
        if (watched != null) watched.removeOnLayoutChangeListener(relayout);
        watched = null;
        if (pill != null && pill.getParent() instanceof ViewGroup) ((ViewGroup) pill.getParent()).removeView(pill);
        pill = null;
        rec = stop = trash = gear = close = back = null;
        asking = false;
        seenActive = false;
    }

    /** What the clip is doing now: the buttons shown, their looks, the mode's spot. */
    private void refresh() {
        if (pill == null) return;
        final int st = state();
        final boolean active = (st & ACTIVE) != 0;
        if (active) seenActive = true;
        if (!active && !open && seenActive) {  // a clip started some other way has ended
            teardown();
            return;
        }
        watch();
        final int m = (st & TOUCH_MODE) != 0 ? 1 : 0;
        if (m != mode) {
            mode = m;
            told = false;
            shown = -1;
        }
        final boolean trip = (st & TRIP) != 0, paused = (st & PAUSED) != 0;
        final int now = (trip ? 1 : 0) | (active ? 2 : 0) | (paused ? 4 : 0) | (mode << 8);
        if (now == shown) {
            if (mode == 1) place();  // the touch controls' buttons come and go (team select)
            return;
        }
        shown = now;
        show(back, trip);
        show(rec, !trip);
        show(stop, !trip && active);
        show(trash, !trip && active);
        show(gear, !trip);
        show(close, !trip && !active);
        rec.set(!active ? Icon.RECORD : paused ? Icon.PLAY : Icon.PAUSE, !active ? "Record" : paused ? "Resume the clip" : "Pause the clip");
        place();
    }

    private static void show(View v, boolean on) { v.setVisibility(on ? View.VISIBLE : View.GONE); }

    private void record() {
        if ((state() & ACTIVE) != 0) nativeAction(PAUSE_RESUME);
        else nativeAction(RECORD);  // Settings → Media's options; says so if it couldn't start
        refresh();
    }

    private void trash() {
        if ((state() & ACTIVE) == 0 || asking) return;
        asking = true;
        AlertDialog d = new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("Throw this clip away?")
                .setPositiveButton("Throw Away", (dlg, w) -> { asking = false; nativeAction(DISCARD); refresh(); })
                .setNegativeButton("Keep", (dlg, w) -> asking = false)
                .setOnCancelListener(dlg -> asking = false)
                .create();
        d.show();
    }

    // ---- Where it goes --------------------------------------------------------------------------------------------------

    private void load() {
        if (loaded) return;
        loaded = true;
        SharedPreferences p = activity.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        for (int m = 0; m < 2; m++) {
            spotSet[m] = p.getBoolean(MODES[m] + "_set", false);
            spotX[m] = p.getFloat(MODES[m] + "_x", 0);
            spotY[m] = p.getFloat(MODES[m] + "_y", 0);
        }
    }

    private void save() {
        final int m = mode == 1 ? 1 : 0;
        activity.getSharedPreferences(PREFS, Context.MODE_PRIVATE).edit()
                .putBoolean(MODES[m] + "_set", spotSet[m]).putFloat(MODES[m] + "_x", spotX[m]).putFloat(MODES[m] + "_y", spotY[m]).apply();
    }

    private int buttonPx() { return px(BUTTON_DP); }
    private int padPx() { return Math.max(px(3), Math.round(buttonPx() * 0.14f)); }
    private int gapPx() { return Math.round(buttonPx() * 0.06f); }

    private int contentWidth() {
        final int s = buttonPx();
        if (back != null && back.getVisibility() == View.VISIBLE) return s * 3 + 2 * padPx();
        int n = 0;
        for (Icon i : new Icon[] {rec, stop, trash, gear, close}) if (i != null && i.getVisibility() == View.VISIBLE) n++;
        n = Math.max(n, 1);
        return n * s + (n - 1) * gapPx() + 2 * padPx();
    }

    private boolean covers(float x, float y, float w, float h, float W, float H) {
        if (mode != 1) return false;
        try { return nativeOverlap(x / W, y / H, (x + w) / W, (y + h) / H); }
        catch (UnsatisfiedLinkError e) { return false; }
    }

    /** From this mode's spot (or the default), kept inside the game's window; the spot follows what was kept. */
    private void place() {
        if (pill == null) return;
        View s = BlitzActivity.gameSurface();
        if (s == null) return;
        final float W = s.getWidth(), H = s.getHeight();
        if (W < 2 || H < 2) return;
        if (mode < 0) mode = (state() & TOUCH_MODE) != 0 ? 1 : 0;
        final int pw = contentWidth(), ph = buttonPx() + 2 * padPx();
        final float in = px(4);
        float x, y;
        final boolean set = spotSet[mode];
        if (set) {
            x = spotX[mode] * W - pw / 2f;
            y = spotY[mode] * H - ph / 2f;
        } else {
            // The right, under the touch controls' top row; moved left (to 45% of the width at most) until it covers none.
            float bandTop = 0.14f;
            try { bandTop = nativeBandTop(); } catch (UnsatisfiedLinkError e) { /* the default */ }
            final float right = W - Math.max(in, 0.03f * H);
            y = bandTop * H + 0.02f * H;
            x = right - pw;
            for (float tx = right - pw; tx >= 0.45f * W; tx -= px(8)) {
                if (!covers(tx, y, pw, ph, W, H)) { x = tx; break; }
            }
        }
        x = Math.max(in, Math.min(x, W - in - pw));
        y = Math.max(in, Math.min(y, H - in - ph));
        if (set) {
            spotX[mode] = (x + pw / 2f) / W;
            spotY[mode] = (y + ph / 2f) / H;
        }
        ViewGroup.LayoutParams lp = pill.getLayoutParams();
        if (lp.width != pw || lp.height != ph) {
            lp.width = pw;
            lp.height = ph;
            pill.setLayoutParams(lp);
        }
        // The pill sits at the layout's corner; moved onto the game's window, wherever that is in the layout.
        pill.setTranslationX(s.getLeft() + x);
        pill.setTranslationY(s.getTop() + y);
        if (!told) {
            told = true;
            log(String.format(Locale.US, "[record] on screen (%s): the pill at %.0f,%.0f %dx%d of the game's %.0fx%.0f px window at %d,%d (%s), buttons %.0f dp",
                    mode == 1 ? "touch controls" : "a controller", x, y, pw, ph, W, H, s.getLeft(), s.getTop(), set ? "where it was left" : "its default spot", BUTTON_DP));
        }
    }

    // A finger on the pill (a button included, once it's moved past the slop) drags it.
    private void dragBy(float dx, float dy, boolean end) {
        View s = BlitzActivity.gameSurface();
        if (pill == null || s == null || s.getWidth() < 2 || s.getHeight() < 2) return;
        final float W = s.getWidth(), H = s.getHeight();
        final float cx = pill.getTranslationX() - s.getLeft() + pill.getWidth() / 2f, cy = pill.getTranslationY() - s.getTop() + pill.getHeight() / 2f;
        spotX[mode] = (cx + dx) / W;
        spotY[mode] = (cy + dy) / H;
        spotSet[mode] = true;
        place();
        if (end) {
            save();
            told = false;
            place();
        }
    }

    /** The row of buttons, centred, each 44 dp square (Back three wide). */
    private final class Pill extends ViewGroup {
        private final int slop;
        private float downX, downY, lastX, lastY;
        private boolean dragging;

        Pill(Context c) {
            super(c);
            slop = ViewConfiguration.get(c).getScaledTouchSlop();
            setFocusable(false);
            setFocusableInTouchMode(false);
            setClipChildren(false);
        }

        @Override protected void onMeasure(int w, int h) {
            setMeasuredDimension(MeasureSpec.getSize(w), MeasureSpec.getSize(h));
            final int s = buttonPx();
            for (int i = 0; i < getChildCount(); i++) {
                View v = getChildAt(i);
                if (v.getVisibility() == GONE) continue;
                v.measure(MeasureSpec.makeMeasureSpec(v == back ? s * 3 : s, MeasureSpec.EXACTLY), MeasureSpec.makeMeasureSpec(s, MeasureSpec.EXACTLY));
            }
        }

        @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
            final int s = buttonPx(), gap = gapPx();
            int total = 0, n = 0;
            for (int i = 0; i < getChildCount(); i++) {
                View v = getChildAt(i);
                if (v.getVisibility() == GONE) continue;
                total += v == back ? s * 3 : s;
                n++;
            }
            total += gap * Math.max(0, n - 1);
            int x = (r - l - total) / 2;
            final int y = (b - t - s) / 2;
            for (int i = 0; i < getChildCount(); i++) {
                View v = getChildAt(i);
                if (v.getVisibility() == GONE) continue;
                final int w = v == back ? s * 3 : s;
                v.layout(x, y, x + w, y + s);
                x += w + gap;
            }
            if (getBackground() instanceof GradientDrawable) ((GradientDrawable) getBackground()).setCornerRadius((b - t) / 2f);
        }

        @Override public boolean onInterceptTouchEvent(MotionEvent e) {
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    downX = lastX = e.getRawX();
                    downY = lastY = e.getRawY();
                    dragging = false;
                    return false;
                case MotionEvent.ACTION_MOVE:
                    if (Math.abs(e.getRawX() - downX) > slop || Math.abs(e.getRawY() - downY) > slop) {
                        dragging = true;
                        return true;  // the button under the finger gets a cancel, not a tap
                    }
                    return false;
                default:
                    return false;
            }
        }

        @Override public boolean onTouchEvent(MotionEvent e) {
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    downX = lastX = e.getRawX();
                    downY = lastY = e.getRawY();
                    dragging = false;
                    return true;  // swallowed: the touch controls never see a finger on the pill
                case MotionEvent.ACTION_MOVE:
                    if (!dragging && (Math.abs(e.getRawX() - downX) > slop || Math.abs(e.getRawY() - downY) > slop)) dragging = true;
                    if (dragging) {
                        dragBy(e.getRawX() - lastX, e.getRawY() - lastY, false);
                        lastX = e.getRawX();
                        lastY = e.getRawY();
                    }
                    return true;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    if (dragging) dragBy(e.getRawX() - lastX, e.getRawY() - lastY, true);
                    dragging = false;
                    return true;
                default:
                    return true;
            }
        }
    }

    /** One of the pill's buttons, its icon drawn (white, the record dot red; dimmed while pressed). */
    private static final class Icon extends View {
        static final int RECORD = 0, PAUSE = 1, PLAY = 2, STOP = 3, TRASH = 4, GEAR = 5, CLOSE = 6, BACK = 7;
        private int kind;
        private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG), text = new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path path = new Path();
        private final RectF r = new RectF();

        Icon(Context c, int kind, String label, View.OnClickListener click) {
            super(c);
            this.kind = kind;
            setContentDescription(label);
            setOnClickListener(click);
            setFocusable(false);  // after the listener: clickable views are focusable by default, and would take the D-pad
            setFocusableInTouchMode(false);
            setSoundEffectsEnabled(false);
            fill.setStyle(Paint.Style.FILL);
            line.setStyle(Paint.Style.STROKE);
            line.setStrokeCap(Paint.Cap.ROUND);
            line.setStrokeJoin(Paint.Join.ROUND);
            text.setColor(0xFFFFFFFF);
            text.setTextAlign(Paint.Align.LEFT);
            text.setFakeBoldText(true);
        }

        void set(int k, String label) {
            setContentDescription(label);
            if (k == kind) return;
            kind = k;
            invalidate();
        }

        @Override protected void drawableStateChanged() {
            super.drawableStateChanged();
            invalidate();
        }

        @Override protected void onDraw(Canvas c) {
            final float h = getHeight(), w = getWidth();
            final float s = h, cx = kind == BACK ? w / 2f : w / 2f, cy = h / 2f;
            final int white = isPressed() ? 0x80FFFFFF : 0xFFFFFFFF;
            fill.setColor(white);
            line.setColor(white);
            line.setStrokeWidth(s * 0.075f);
            final float u = s * 0.23f;  // the icon's half size: 46% of the button, as on the iPhone
            path.reset();
            switch (kind) {
                case RECORD: {
                    final int red = isPressed() ? 0x80FF3B30 : 0xFFFF3B30;
                    fill.setColor(red);
                    c.drawCircle(cx, cy, u * 0.72f, fill);
                    line.setColor(red);
                    line.setStrokeWidth(s * 0.05f);
                    c.drawCircle(cx, cy, u, line);
                    break;
                }
                case PAUSE:
                    r.set(cx - u * 0.72f, cy - u * 0.85f, cx - u * 0.22f, cy + u * 0.85f);
                    c.drawRoundRect(r, u * 0.12f, u * 0.12f, fill);
                    r.set(cx + u * 0.22f, cy - u * 0.85f, cx + u * 0.72f, cy + u * 0.85f);
                    c.drawRoundRect(r, u * 0.12f, u * 0.12f, fill);
                    break;
                case PLAY:
                    path.moveTo(cx - u * 0.6f, cy - u * 0.9f);
                    path.lineTo(cx + u * 0.9f, cy);
                    path.lineTo(cx - u * 0.6f, cy + u * 0.9f);
                    path.close();
                    c.drawPath(path, fill);
                    break;
                case STOP:
                    r.set(cx - u * 0.75f, cy - u * 0.75f, cx + u * 0.75f, cy + u * 0.75f);
                    c.drawRoundRect(r, u * 0.18f, u * 0.18f, fill);
                    break;
                case TRASH: {
                    // The lid and its handle, then the can, narrowing, with two slits.
                    line.setStrokeWidth(s * 0.06f);
                    c.drawLine(cx - u * 0.95f, cy - u * 0.62f, cx + u * 0.95f, cy - u * 0.62f, line);
                    r.set(cx - u * 0.32f, cy - u * 0.98f, cx + u * 0.32f, cy - u * 0.62f);
                    c.drawRoundRect(r, u * 0.12f, u * 0.12f, line);
                    path.moveTo(cx - u * 0.75f, cy - u * 0.42f);
                    path.lineTo(cx + u * 0.75f, cy - u * 0.42f);
                    path.lineTo(cx + u * 0.6f, cy + u);
                    path.lineTo(cx - u * 0.6f, cy + u);
                    path.close();
                    c.drawPath(path, fill);
                    line.setColor(0xFF000000);
                    line.setStrokeWidth(s * 0.035f);
                    c.drawLine(cx - u * 0.22f, cy - u * 0.18f, cx - u * 0.18f, cy + u * 0.72f, line);
                    c.drawLine(cx + u * 0.22f, cy - u * 0.18f, cx + u * 0.18f, cy + u * 0.72f, line);
                    break;
                }
                case GEAR: {
                    // Eight teeth around a ring, its hole cut out.
                    final int teeth = 8;
                    final float outer = u, inner = u * 0.74f;
                    for (int i = 0; i < teeth * 2; i++) {
                        final double a0 = Math.PI * 2 * i / (teeth * 2) - Math.PI / (teeth * 2) * 0.55;
                        final double a1 = Math.PI * 2 * (i + 1) / (teeth * 2) - Math.PI / (teeth * 2) * 0.55;
                        final float rr = (i % 2 == 0) ? outer : inner;
                        if (i == 0) path.moveTo(cx + (float) Math.cos(a0) * rr, cy + (float) Math.sin(a0) * rr);
                        else path.lineTo(cx + (float) Math.cos(a0) * rr, cy + (float) Math.sin(a0) * rr);
                        path.lineTo(cx + (float) Math.cos(a1) * rr, cy + (float) Math.sin(a1) * rr);
                    }
                    path.close();
                    path.addCircle(cx, cy, u * 0.32f, Path.Direction.CW);
                    path.setFillType(Path.FillType.EVEN_ODD);
                    c.drawPath(path, fill);
                    break;
                }
                case CLOSE: {
                    final float k = u * 0.62f;  // smaller, as the iPhone's ✕ (36%)
                    c.drawLine(cx - k, cy - k, cx + k, cy + k, line);
                    c.drawLine(cx + k, cy - k, cx - k, cy + k, line);
                    break;
                }
                case BACK: {
                    text.setTextSize(s * 0.42f);
                    text.setColor(white);
                    final String label = "Back";
                    final float tw = text.measureText(label), gap = s * 0.1f, chev = u * 0.55f;
                    final float x0 = cx - (chev + gap + tw) / 2f;
                    path.moveTo(x0 + chev, cy - u * 0.75f);
                    path.lineTo(x0, cy);
                    path.lineTo(x0 + chev, cy + u * 0.75f);
                    c.drawPath(path, line);
                    Paint.FontMetrics fm = text.getFontMetrics();
                    c.drawText(label, x0 + chev + gap, cy - (fm.ascent + fm.descent) / 2f, text);
                    break;
                }
                default:
                    break;
            }
        }
    }
}
