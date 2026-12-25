package org.realgamers.ut99;

import android.view.KeyEvent;

/** Android key codes -> SDL2 scancodes and keycodes (what the engine's SDL driver maps to its own input keys), and Android meta state -> SDL modifier bits. */
final class SdlKeys {
    private static final int MASK = 1 << 30;                       // SDLK_SCANCODE_MASK
    private SdlKeys() { }

    /** {scancode, keycode} or null for keys the engine has no use for. */
    static int[] map(int k) {
        if (k >= KeyEvent.KEYCODE_A && k <= KeyEvent.KEYCODE_Z) { int i = k - KeyEvent.KEYCODE_A; return new int[] { 4 + i, 'a' + i }; }
        if (k >= KeyEvent.KEYCODE_1 && k <= KeyEvent.KEYCODE_9) { int i = k - KeyEvent.KEYCODE_1; return new int[] { 30 + i, '1' + i }; }
        if (k >= KeyEvent.KEYCODE_F1 && k <= KeyEvent.KEYCODE_F12) { int sc = 58 + (k - KeyEvent.KEYCODE_F1); return new int[] { sc, sc | MASK }; }
        if (k >= KeyEvent.KEYCODE_NUMPAD_1 && k <= KeyEvent.KEYCODE_NUMPAD_9) { int sc = 89 + (k - KeyEvent.KEYCODE_NUMPAD_1); return new int[] { sc, sc | MASK }; }
        switch (k) {
            case KeyEvent.KEYCODE_0: return new int[] { 39, '0' };
            case KeyEvent.KEYCODE_ENTER: return new int[] { 40, 13 };
            case KeyEvent.KEYCODE_ESCAPE: return new int[] { 41, 27 };
            case KeyEvent.KEYCODE_DEL: return new int[] { 42, 8 };                    // Android's DEL is backspace
            case KeyEvent.KEYCODE_TAB: return new int[] { 43, 9 };
            case KeyEvent.KEYCODE_SPACE: return new int[] { 44, 32 };
            case KeyEvent.KEYCODE_MINUS: return new int[] { 45, '-' };
            case KeyEvent.KEYCODE_EQUALS: return new int[] { 46, '=' };
            case KeyEvent.KEYCODE_LEFT_BRACKET: return new int[] { 47, '[' };
            case KeyEvent.KEYCODE_RIGHT_BRACKET: return new int[] { 48, ']' };
            case KeyEvent.KEYCODE_BACKSLASH: return new int[] { 49, '\\' };
            case KeyEvent.KEYCODE_SEMICOLON: return new int[] { 51, ';' };
            case KeyEvent.KEYCODE_APOSTROPHE: return new int[] { 52, '\'' };
            case KeyEvent.KEYCODE_GRAVE: return new int[] { 53, '`' };                // the console key
            case KeyEvent.KEYCODE_COMMA: return new int[] { 54, ',' };
            case KeyEvent.KEYCODE_PERIOD: return new int[] { 55, '.' };
            case KeyEvent.KEYCODE_SLASH: return new int[] { 56, '/' };
            case KeyEvent.KEYCODE_CAPS_LOCK: return sc(57);
            case KeyEvent.KEYCODE_SCROLL_LOCK: return sc(71);
            case KeyEvent.KEYCODE_BREAK: return sc(72);
            case KeyEvent.KEYCODE_INSERT: return sc(73);
            case KeyEvent.KEYCODE_MOVE_HOME: return sc(74);
            case KeyEvent.KEYCODE_PAGE_UP: return sc(75);
            case KeyEvent.KEYCODE_FORWARD_DEL: return new int[] { 76, 127 };
            case KeyEvent.KEYCODE_MOVE_END: return sc(77);
            case KeyEvent.KEYCODE_PAGE_DOWN: return sc(78);
            case KeyEvent.KEYCODE_DPAD_RIGHT: return sc(79);
            case KeyEvent.KEYCODE_DPAD_LEFT: return sc(80);
            case KeyEvent.KEYCODE_DPAD_DOWN: return sc(81);
            case KeyEvent.KEYCODE_DPAD_UP: return sc(82);
            case KeyEvent.KEYCODE_NUM_LOCK: return sc(83);
            case KeyEvent.KEYCODE_NUMPAD_DIVIDE: return sc(84);
            case KeyEvent.KEYCODE_NUMPAD_MULTIPLY: return sc(85);
            case KeyEvent.KEYCODE_NUMPAD_SUBTRACT: return sc(86);
            case KeyEvent.KEYCODE_NUMPAD_ADD: return sc(87);
            case KeyEvent.KEYCODE_NUMPAD_ENTER: return sc(88);
            case KeyEvent.KEYCODE_NUMPAD_0: return sc(98);
            case KeyEvent.KEYCODE_NUMPAD_DOT: return sc(99);
            case KeyEvent.KEYCODE_MENU: return sc(101);
            case KeyEvent.KEYCODE_CTRL_LEFT: return sc(224);
            case KeyEvent.KEYCODE_SHIFT_LEFT: return sc(225);
            case KeyEvent.KEYCODE_ALT_LEFT: return sc(226);
            case KeyEvent.KEYCODE_META_LEFT: return sc(227);
            case KeyEvent.KEYCODE_CTRL_RIGHT: return sc(228);
            case KeyEvent.KEYCODE_SHIFT_RIGHT: return sc(229);
            case KeyEvent.KEYCODE_ALT_RIGHT: return sc(230);
            case KeyEvent.KEYCODE_META_RIGHT: return sc(231);
            default: return null;
        }
    }
    private static int[] sc(int scancode) { return new int[] { scancode, scancode | MASK }; }

    /** SDL_Keymod bits from an Android meta state. */
    static int mods(int meta) {
        int m = 0;
        if ((meta & KeyEvent.META_SHIFT_LEFT_ON) != 0) m |= 0x0001;
        if ((meta & KeyEvent.META_SHIFT_RIGHT_ON) != 0) m |= 0x0002;
        if ((meta & KeyEvent.META_CTRL_LEFT_ON) != 0) m |= 0x0040;
        if ((meta & KeyEvent.META_CTRL_RIGHT_ON) != 0) m |= 0x0080;
        if ((meta & KeyEvent.META_ALT_LEFT_ON) != 0) m |= 0x0100;
        if ((meta & KeyEvent.META_ALT_RIGHT_ON) != 0) m |= 0x0200;
        if ((meta & KeyEvent.META_META_LEFT_ON) != 0) m |= 0x0400;
        if ((meta & KeyEvent.META_META_RIGHT_ON) != 0) m |= 0x0800;
        if ((meta & KeyEvent.META_NUM_LOCK_ON) != 0) m |= 0x1000;
        if ((meta & KeyEvent.META_CAPS_LOCK_ON) != 0) m |= 0x2000;
        return m;
    }
}
