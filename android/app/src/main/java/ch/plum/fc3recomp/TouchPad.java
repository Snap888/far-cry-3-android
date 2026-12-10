package ch.plum.fc3recomp;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.Typeface;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;

/**
 * On-screen Xbox-style FPS gamepad overlay for Far Cry 2:
 *   - left: floating analog stick (move / drive), wherever the thumb drags in the lower-left area
 *   - right: dragging on free screen turns the camera (right stick, proportional to drag speed);
 *     dragging while holding FIRE or AIM also steers the camera for effortless one-thumb shooting
 *   - smart menu tap-through: short taps anywhere on free screen (not on a button) are forwarded
 *     as Windows mouse clicks so Far Cry 2's PC menus can be tapped directly
 *   - FPS controls: FIRE (RT, momentary hold), AIM (LT, momentary hold), A (Jump / Menu OK),
 *     B (Crouch), X (Reload / Use), Y (Weapon), LB (Heal), RB (Grenade), L3 (Sprint),
 *     D-pad (Menu nav / Weapons), BACK (Map), START (Pause / Back)
 */
public class TouchPad extends View {
    public interface Listener {
        void onPad(int buttons, int lt, int rt, int lx, int ly, int rx, int ry);
        void onTap(float nx, float ny);
    }

    static final int DUP = 0x0001, DDOWN = 0x0002, DLEFT = 0x0004, DRIGHT = 0x0008,
            START = 0x0010, BACK = 0x0020, L3 = 0x0040, R3 = 0x0080,
            LB = 0x0100, RB = 0x0200, A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000;
    static final int LT = -1, RT = -2;

    /** A round button: centre and radius as fractions of the view height; x from the right edge when right=true. */
    static final class Btn {
        String label; final int bit; final boolean right; final float fx, fy, fr; final int color;
        float cx, cy, r; int pointer = -1;
        Btn(String label, int bit, boolean right, float fx, float fy, float fr, int color) {
            this.label = label; this.bit = bit; this.right = right; this.fx = fx; this.fy = fy; this.fr = fr; this.color = color;
        }
    }

    private static final int GREEN = Color.rgb(96, 186, 70), RED = Color.rgb(220, 68, 56),
            BLUE = Color.rgb(64, 128, 222), YELLOW = Color.rgb(232, 190, 40),
            ORANGE = Color.rgb(240, 146, 36), GREY = Color.rgb(200, 204, 212);

    private final Btn[] btns = {
            new Btn("A", A, true, 0.30f, 0.82f, 0.070f, GREEN),
            new Btn("B", B, true, 0.14f, 0.68f, 0.070f, RED),
            new Btn("X", X, true, 0.45f, 0.68f, 0.070f, BLUE),
            new Btn("Y", Y, true, 0.30f, 0.54f, 0.070f, YELLOW),
            new Btn(S.t(R.string.touch_high), RT, true, 0.14f, 0.34f, 0.088f, ORANGE),
            new Btn(S.t(R.string.touch_lock), LT, true, 0.36f, 0.30f, 0.072f, GREY),
            new Btn("RB", RB, true, 0.14f, 0.13f, 0.052f, GREY),
            new Btn("LB", LB, true, 0.36f, 0.11f, 0.052f, GREY),
            new Btn("☰", START, true, 0.62f, 0.08f, 0.046f, GREY),
            new Btn("◫", BACK, false, 0.62f, 0.08f, 0.046f, GREY),
            new Btn("L3", L3, false, 0.14f, 0.48f, 0.050f, GREY),
            new Btn("▲", DUP, false, 0.22f, 0.12f, 0.048f, GREY),
            new Btn("▼", DDOWN, false, 0.22f, 0.32f, 0.048f, GREY),
            new Btn("◀", DLEFT, false, 0.11f, 0.22f, 0.048f, GREY),
            new Btn("▶", DRIGHT, false, 0.33f, 0.22f, 0.048f, GREY),
    };

    void refreshLabels() {
        for (Btn b : btns) {
            if (b.bit == RT) b.label = S.t(R.string.touch_high);
            else if (b.bit == LT) b.label = S.t(R.string.touch_lock);
        }
        invalidate();
    }

    private final Listener listener;
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), ring = new Paint(Paint.ANTI_ALIAS_FLAG), text = new Paint(Paint.ANTI_ALIAS_FLAG);

    private int stickPointer = -1, camPointer = -1;
    // Pending free-screen touch that becomes either a menu tap (short lift) or stick/camera drag
    private int pendingPointer = -1;
    private float pendingX0, pendingY0;
    private long pendingDownAt;
    // Optional drag-to-aim while holding FIRE (RT) or AIM (LT)
    private int fireAimPointer = -1;
    private float fireAimX, fireAimY;
    private long fireAimLast;

    private float stickX0, stickY0, stickX, stickY, camX, camY;
    private float camDx, camDy;                 // smoothed drag speed -> right stick
    private long camLast;
    private int lastButtons, lastLt, lastRt, lastLx, lastLy, lastRx, lastRy;

    public TouchPad(Context c, Listener l) {
        super(c);
        listener = l;
        ring.setStyle(Paint.Style.STROKE);
        text.setTextAlign(Paint.Align.CENTER);
        text.setTypeface(Typeface.create(Typeface.DEFAULT_BOLD, Typeface.BOLD));
        setHapticFeedbackEnabled(true);
    }

    private float controlScale() { return getContext().getSharedPreferences("launcher", Context.MODE_PRIVATE).getInt("touch_size", 100) / 100f; }
    private int controlOpacity() { return getContext().getSharedPreferences("launcher", Context.MODE_PRIVATE).getInt("touch_opacity", 55); }
    private float stickRadius() { return getHeight() * 0.13f * controlScale(); }
    private float tapSlop() { return Math.max(14f, getHeight() * 0.018f); }
    private boolean inStickZone(float x, float y) { return x < getWidth() * 0.42f && y > getHeight() * 0.42f; }

    @Override protected void onSizeChanged(int w, int h, int ow, int oh) {
        for (Btn b : btns) { b.r = b.fr * h; b.cx = b.right ? w - b.fx * h : b.fx * h; b.cy = b.fy * h; }
        ring.setStrokeWidth(Math.max(2f, h * 0.004f));
    }

    private Btn hit(float x, float y) {
        for (Btn b : btns) {
            float dx = x - b.cx, dy = y - b.cy, rr = b.r * controlScale() * 1.22f;
            if (dx * dx + dy * dy <= rr * rr) return b;
        }
        return null;
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        int act = e.getActionMasked(), idx = e.getActionIndex(), id = e.getPointerId(idx);
        switch (act) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                float x = e.getX(idx), y = e.getY(idx);
                Btn b = hit(x, y);
                if (b != null && b.pointer < 0) {
                    b.pointer = id;
                    // Allow drag-to-aim while holding FIRE (RT) or AIM (LT) if camera isn't already held
                    if ((b.bit == RT || b.bit == LT) && camPointer < 0 && fireAimPointer < 0) {
                        fireAimPointer = id; fireAimX = x; fireAimY = y; fireAimLast = e.getEventTime();
                    }
                    performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY);
                } else if (b == null) {
                    if (pendingPointer < 0) {
                        pendingPointer = id;
                        pendingX0 = x; pendingY0 = y;
                        pendingDownAt = e.getEventTime();
                    } else if (stickPointer < 0 && inStickZone(x, y)) {
                        stickPointer = id; stickX0 = stickX = x; stickY0 = stickY = y;
                    } else if (camPointer < 0 && !inStickZone(x, y)) {
                        camPointer = id; camX = x; camY = y; camDx = camDy = 0; camLast = e.getEventTime();
                    }
                }
                break;
            }
            case MotionEvent.ACTION_MOVE: {
                float slop = tapSlop();
                for (int i = 0; i < e.getPointerCount(); i++) {
                    int pid = e.getPointerId(i);
                    float x = e.getX(i), y = e.getY(i);
                    if (pid == pendingPointer) {
                        float dx = x - pendingX0, dy = y - pendingY0;
                        if (dx * dx + dy * dy >= slop * slop) {
                            pendingPointer = -1;
                            if (inStickZone(pendingX0, pendingY0) && stickPointer < 0) {
                                stickPointer = pid; stickX0 = pendingX0; stickY0 = pendingY0; stickX = x; stickY = y;
                            } else if (camPointer < 0) {
                                camPointer = pid; camX = x; camY = y; camDx = camDy = 0; camLast = e.getEventTime();
                                if (fireAimPointer >= 0) { fireAimPointer = -1; }
                            }
                        }
                    } else if (pid == stickPointer) {
                        stickX = x; stickY = y;
                    } else if (pid == camPointer) {
                        float dt = Math.max(6f, e.getEventTime() - camLast);
                        float vx = (x - camX) / dt, vy = (y - camY) / dt;   // px per ms
                        camDx = camDx * 0.45f + vx * 0.55f; camDy = camDy * 0.45f + vy * 0.55f;
                        camX = x; camY = y; camLast = e.getEventTime();
                    } else if (pid == fireAimPointer && camPointer < 0) {
                        float dt = Math.max(6f, e.getEventTime() - fireAimLast);
                        float vx = (x - fireAimX) / dt, vy = (y - fireAimY) / dt;
                        camDx = camDx * 0.45f + vx * 0.55f; camDy = camDy * 0.45f + vy * 0.55f;
                        fireAimX = x; fireAimY = y; fireAimLast = e.getEventTime();
                    }
                }
                break;
            }
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
            case MotionEvent.ACTION_CANCEL:
                if (act == MotionEvent.ACTION_CANCEL) { reset(); break; }
                if (id == pendingPointer) {
                    pendingPointer = -1;
                    long held = e.getEventTime() - pendingDownAt;
                    if (held <= 260 && getWidth() > 0 && getHeight() > 0) {
                        listener.onTap(e.getX(idx) / getWidth(), e.getY(idx) / getHeight());
                    }
                }
                if (id == stickPointer) stickPointer = -1;
                if (id == camPointer) { camPointer = -1; camDx = camDy = 0; }
                if (id == fireAimPointer) { fireAimPointer = -1; if (camPointer < 0) { camDx = camDy = 0; } }
                for (Btn b : btns) if (b.pointer == id) b.pointer = -1;
                break;
        }
        report();
        invalidate();
        return true;
    }

    void reset() {
        stickPointer = camPointer = pendingPointer = fireAimPointer = -1;
        camDx = camDy = 0;
        for (Btn b : btns) b.pointer = -1;
        report();
        invalidate();
    }

    private static int clamp(float v) { return Math.max(-32767, Math.min(32767, Math.round(v))); }

    private void report() {
        int buttons = 0, lt = 0, rt = 0, lx = 0, ly = 0, rx = 0, ry = 0;
        for (Btn b : btns) {
            if (b.pointer < 0) continue;
            if (b.bit == LT) lt = 255;
            else if (b.bit == RT) rt = 255;
            else buttons |= b.bit;
        }
        if (stickPointer >= 0) {
            float r = stickRadius(), dx = (stickX - stickX0) / r, dy = (stickY - stickY0) / r;
            float len = (float) Math.hypot(dx, dy);
            if (len > 1f) { dx /= len; dy /= len; }
            lx = clamp(dx * 32767f); ly = clamp(-dy * 32767f);
        }
        if (camPointer >= 0 || fireAimPointer >= 0) {   // ~0.85 px/ms of drag = full deflection
            rx = clamp(camDx / 0.85f * 32767f); ry = clamp(-camDy / 0.85f * 32767f);
        }
        if (buttons != lastButtons || lt != lastLt || rt != lastRt || lx != lastLx || ly != lastLy || rx != lastRx || ry != lastRy) {
            lastButtons = buttons; lastLt = lt; lastRt = rt; lastLx = lx; lastLy = ly; lastRx = rx; lastRy = ry;
            listener.onPad(buttons, lt, rt, lx, ly, rx, ry);
        }
        // a camera drag that stops moving must stop turning: decay while the finger rests
        if ((camPointer >= 0 || fireAimPointer >= 0) && (camDx != 0 || camDy != 0)) {
            removeCallbacks(decay); postDelayed(decay, 35);
        }
    }

    private final Runnable decay = () -> {
        if (camPointer < 0 && fireAimPointer < 0) return;
        camDx *= 0.55f; camDy *= 0.55f;
        if (Math.abs(camDx) < 0.02f && Math.abs(camDy) < 0.02f) { camDx = camDy = 0; }
        report();
    };

    @Override protected void onDraw(Canvas c) {
        float h = getHeight();
        float scale = controlScale();
        int opacity = controlOpacity();
        for (Btn b : btns) {
            boolean on = b.pointer >= 0;
            int aFill = (on ? 165 : 46) * opacity / 100;
            int aRing = (on ? 235 : 125) * opacity / 100;
            int aText = (on ? 255 : 210) * opacity / 100;
            float radius = b.r * scale;
            fill.setColor(on ? Color.argb(aFill, Color.red(b.color), Color.green(b.color), Color.blue(b.color)) : Color.argb(aFill, 255, 255, 255));
            c.drawCircle(b.cx, b.cy, radius, fill);
            ring.setColor(Color.argb(aRing, Color.red(b.color), Color.green(b.color), Color.blue(b.color)));
            c.drawCircle(b.cx, b.cy, radius, ring);
            text.setColor(Color.argb(aText, 255, 255, 255));
            text.setTextSize(h * scale * (b.label.length() > 2 ? 0.024f : 0.038f));
            c.drawText(b.label, b.cx, b.cy + text.getTextSize() * 0.36f, text);
        }
        if (stickPointer >= 0) {
            float r = stickRadius();
            fill.setColor(Color.argb(40, 255, 255, 255)); c.drawCircle(stickX0, stickY0, r, fill);
            ring.setColor(Color.argb(140, 255, 255, 255)); c.drawCircle(stickX0, stickY0, r, ring);
            float dx = stickX - stickX0, dy = stickY - stickY0, len = (float) Math.hypot(dx, dy);
            if (len > r) { dx = dx / len * r; dy = dy / len * r; }
            fill.setColor(Color.argb(150, 255, 255, 255)); c.drawCircle(stickX0 + dx, stickY0 + dy, r * 0.42f, fill);
        } else {
            // faint anchor circle showing where the left stick lives
            float r = stickRadius() * 0.85f, cx = h * 0.25f, cy = h * 0.78f;
            int stickOpacity = opacity;
            ring.setColor(Color.argb(55 * stickOpacity / 100, 255, 255, 255)); c.drawCircle(cx, cy, r, ring);
            fill.setColor(Color.argb(45 * stickOpacity / 100, 255, 255, 255)); c.drawCircle(cx, cy, r * 0.35f, fill);
        }
    }
}
