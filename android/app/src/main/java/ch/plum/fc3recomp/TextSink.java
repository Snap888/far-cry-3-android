package ch.plum.fc3recomp;

import android.content.Context;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.text.InputType;
import android.view.KeyEvent;
import android.view.View;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;

/**
 * Invisible text target for the Android soft keyboard. The game reads text the Windows way
 * (WM_KEYDOWN + ToUnicode, e.g. the profile name on the first start), so every committed
 * character becomes a Windows key press (with Shift for capitals), Backspace and Enter included.
 * Presses are paced (one every ~80 ms, held ~40 ms): the game inserts one character per frame at
 * its cursor, so a burst within one frame came out reversed.
 */
final class TextSink extends View {
    interface Keys { void key(int vk, boolean down); }
    private final Keys keys;
    private final Handler h = new Handler(Looper.getMainLooper());
    private long next;                       // uptime when the next press may start
    static final long HOLD_MS = 40, GAP_MS = 80;

    TextSink(Context c, Keys keys) {
        super(c);
        this.keys = keys;
        setFocusable(true);
        setFocusableInTouchMode(true);
    }

    @Override public boolean onCheckIsTextEditor() { return true; }

    @Override public InputConnection onCreateInputConnection(EditorInfo out) {
        out.inputType = InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS;
        out.imeOptions = EditorInfo.IME_ACTION_DONE | EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_FLAG_NO_FULLSCREEN;
        return new BaseInputConnection(this, false) {
            @Override public boolean commitText(CharSequence text, int pos) {
                for (int i = 0; i < text.length(); i++) type(text.charAt(i));
                return true;
            }
            @Override public boolean deleteSurroundingText(int before, int after) {
                for (int i = 0; i < Math.max(1, before); i++) tap(0x08);
                return true;
            }
            @Override public boolean performEditorAction(int action) { tap(0x0D); return true; }
            @Override public boolean sendKeyEvent(KeyEvent e) {
                if (e.getAction() != KeyEvent.ACTION_DOWN) return true;
                if (e.getKeyCode() == KeyEvent.KEYCODE_DEL) tap(0x08);
                else if (e.getKeyCode() == KeyEvent.KEYCODE_ENTER) tap(0x0D);
                else if (e.getUnicodeChar() != 0) type((char) e.getUnicodeChar());
                return true;
            }
        };
    }

    private void at(long t, int vk, boolean down) { h.postAtTime(() -> keys.key(vk, down), t); }
    private void press(int vk, boolean shift) {
        long t = Math.max(SystemClock.uptimeMillis(), next);
        if (shift) at(t, 0x10, true);
        at(t + 5, vk, true);
        at(t + 5 + HOLD_MS, vk, false);
        if (shift) at(t + 10 + HOLD_MS, 0x10, false);
        next = t + GAP_MS;
    }
    private void tap(int vk) { press(vk, false); }

    private void type(char ch) {
        int vk = 0; boolean shift = false;
        if (ch >= 'a' && ch <= 'z') vk = 'A' + (ch - 'a');
        else if (ch >= 'A' && ch <= 'Z') { vk = ch; shift = true; }
        else if (ch >= '0' && ch <= '9') vk = ch;
        else if (ch == ' ') vk = 0x20;
        else if (ch == '-') vk = 0xBD;
        else if (ch == '_') { vk = 0xBD; shift = true; }
        else if (ch == '.') vk = 0xBE;
        if (vk == 0) return;
        press(vk, shift);
    }

    void toggle() {
        InputMethodManager imm = (InputMethodManager) getContext().getSystemService(Context.INPUT_METHOD_SERVICE);
        if (imm == null) return;
        if (isFocused() && imm.isActive(this)) { imm.hideSoftInputFromWindow(getWindowToken(), 0); clearFocus(); }
        else { requestFocus(); imm.showSoftInput(this, InputMethodManager.SHOW_FORCED); }
    }
}
