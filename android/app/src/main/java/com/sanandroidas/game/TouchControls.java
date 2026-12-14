package com.sanandroidas.game;

// Touch overlay state machine: a fixed, DuckStation-style gamepad with one
// layout always. Pointer ids own the fixed stick, the camera drag (right
// stick) and each button; the composed snapshot is pure pad state. No Rockstar
// or DuckStation code or assets are used: every shape is drawn by
// TouchOverlayView.
//
// Mirrors host/src/input/touch_map.hpp one-to-one: same button table, drag
// math and double-tap rule; tested there in tests/input/test_touch_map.cpp.
// The snapshot feeds GameActivity.sendPad(), i.e. the same nativePad() ->
// set_device_pad() path a physical gamepad uses.
final class TouchControls {
    // Layout (fractions of width for x, of height for y, radii of min(w, h)).
    // Must match kTouchButtons in touch_map.hpp.
    static final String[] IDS =
        {"l2", "l1", "r2", "r1", "tri", "sq", "cir", "cross", "select", "center", "start", "pause"};
    static final String[] LABELS =
        {"L2", "L1", "R2", "R1", null, null, null, null, null, null, null, null};
    // PadButton bit indices (host/src/input/input_state.hpp order).
    static final int[] BITS = {6, 4, 7, 5, 3, 2, 1, 0, 8, 10, 9, 9};
    static final float[] CX =
        {0.081f, 0.081f, 0.905f, 0.905f, 0.875f, 0.815f, 0.935f, 0.875f, 0.410f, 0.500f, 0.590f, 0.962f};
    static final float[] CY =
        {0.231f, 0.393f, 0.231f, 0.393f, 0.600f, 0.735f, 0.735f, 0.870f, 0.935f, 0.935f, 0.935f, 0.090f};
    static final float[] CR =
        {0.045f, 0.045f, 0.045f, 0.045f, 0.063f, 0.063f, 0.063f, 0.063f, 0.045f, 0.045f, 0.045f, 0.035f};
    static final int COUNT = 12;

    // Context buttons (kContextButtons in touch_map.hpp), indices COUNT..:
    // prev/next tab arrows cycle weapons on foot (bottom) and tune the radio in
    // a vehicle (top center); SKIP is the only control during a cutscene and
    // sends a left click (CCutsceneMgr skip check), not a pad bit.
    static final String[] CTX_IDS = {"prev", "next", "skip"};
    static final float[] CTX_FOOT_X = {0.300f, 0.700f, 0.875f};
    static final float[] CTX_FOOT_Y = {0.935f, 0.935f, 0.870f};
    static final float[] CTX_CAR_X = {0.400f, 0.600f, 0.875f};  // radio: small, centered, well apart
    static final float[] CTX_CAR_Y = {0.090f, 0.090f, 0.870f};
    static final float[] CTX_R = {0.050f, 0.050f, 0.055f};
    static final float CTX_CAR_R = 0.032f;  // radio tabs in a vehicle
    static final int[] CTX_FOOT_BIT = {6, 7, -1};
    static final int[] CTX_CAR_BIT = {12, 13, -1};
    static final int SKIP = COUNT + 2;
    static final int TOTAL = COUNT + 3;
    static final int CTX_FOOT = 0, CTX_VEHICLE = 1, CTX_CUTSCENE = 2;

    // NPC answers (kNpcButtons in touch_map.hpp): YES/NO + RECRUIT/DISBAND,
    // a 2x2 cluster right of center; wide rects with text labels, same style
    // as the shoulders. Pad bits are the physical d-pad's (right/left/up/down
    // = bits 15/14/12/13: CONVERSATION_YES/NO and GROUP_CONTROL_FWD/BWD).
    // Shown only while the game says an answer applies (nativeTouchNpc
    // mirror): YES/NO on foot or in a vehicle, RECRUIT/DISBAND on foot
    // only; never in menus or cutscenes.
    static final String[] NPC_IDS = {"yes", "no", "rec", "dis"};
    static final String[] NPC_LABELS = {"YES", "NO", "RECRUIT", "DISBAND"};
    static final int[] NPC_BITS = {15, 14, 12, 13};
    static final float[] NPC_X = {0.620f, 0.724f, 0.620f, 0.724f};
    static final float[] NPC_Y = {0.530f, 0.530f, 0.630f, 0.630f};
    static final float NPC_R = 0.038f;
    static final int NPC0 = TOTAL;
    static final int NPCTOTAL = TOTAL + 4;
    static final int NPC_YESNO = 1, NPC_RECRUIT = 2;

    // Faces (tri/sq/cir/cross, indices 4..7): invisible extra hit margin so
    // fat fingers land them; the drawn disc does not grow. Overlaps resolve
    // to the nearest centre, so gap touches never double-trigger.
    static final float FACE_HIT_EXTRA = 0.060f; // fraction of min(w, h): ~65 px on the V2244
    static final float STICK_GRAB = 1.2f; // grab radius, multiple of the base radius
    static final float STICK_HOME_X = 0.160f; // fixed, always-visible base
    static final float STICK_HOME_Y = 0.800f; // raised so the bigger base stays fully on-screen
    static final float STICK_BASE_R = 0.182f; // +30%: ~34% of the height, was 0.140
    static final float CAM_RANGE = 0.22f; // camera full deflection, fraction of min(w, h)
    static final float DEADZONE = 0.08f; // same 8% as the physical-pad Java path
    static final long DOUBLE_TAP_MS = 350;
    static final float DOUBLE_TAP_PX = 60.0f;

    private static final int MAX_SLOTS = 16;
    private static final int CLAIM_NONE = 0, CLAIM_BUTTON = 1, CLAIM_STICK = 2, CLAIM_CAM = 3;

    private int width, height;
    private float size = 1.0f;
    // Frontend menu / loading screen: only buttons and the stick are claimed
    // (pad navigation: stick up/down, cross select, triangle back); every
    // other touch falls through to the mouse bridge so menu taps still work.
    private boolean menu;
    private int context = CTX_FOOT;
    private boolean armedInVehicle;  // drive-by weapon current (vehicle context)
    private boolean armedOnFoot;  // current weapon not unarmed (foot context)
    private boolean vehicleRadio;    // current vehicle has a tunable radio
    private boolean loadingScreen;   // host bit 6: loading screen, no menu (overlay hidden)
    private boolean menuMap;         // host bit 7: pause map (Circle waypoint, L2/R2 zoom)

    // Horn / siren on the stick (vehicle only). Horn = ls bit (DI 10,
    // VEHICLE_HORN). Holding the stick still sounds the horn; a quick double
    // tap sends a short horn pulse, which the game turns into a siren toggle
    // in vehicles that have one (CVehicle horn history, Vehicle.cpp:7040).
    static final long HORN_HOLD_MS = 300, HORN_PULSE_MS = 80, DOUBLE_TAP_STICK_MS = 350, SHORT_TAP_MS = 250;
    static final float HORN_STILL = 0.25f;
    private long stickDownMs = -1, lastStickUpMs = -1, hornPulseUntil = 0;
    private boolean stickMoved, lastTapShort, hornHeld;

    // Timer-driven part of the horn (no touch events while the finger rests):
    // returns true when the pad state changed.
    boolean tick(long now) {
        boolean held = context == CTX_VEHICLE && !menu && stickPid != -1 && !stickMoved
                && now - stickDownMs >= HORN_HOLD_MS;
        boolean before = hornHeld || pulseOn;
        hornHeld = held;
        pulseOn = now < hornPulseUntil;
        if ((hornHeld || pulseOn) != before) {
            recompute();
            return true;
        }
        return false;
    }

    boolean needsTick(long now) {
        return context == CTX_VEHICLE && (stickPid != -1 || now < hornPulseUntil || hornHeld || pulseOn);
    }

    private boolean pulseOn;
    private int npc;  // game mirror bitmask (nativeTouchNpc): 1 = YES/NO, 2 = RECRUIT/DISBAND

    // Returns true when the visible layout changed (caller redraws).
    boolean setContext(int raw) {
        // raw bit 3: armed in a vehicle, bit 5: armed on foot (host graphics_tick); bits 0-1: context.
        int c = raw & 3;
        boolean armed = (raw & 8) != 0;
        boolean footArmed = (raw & 32) != 0;
        vehicleRadio = (raw & 16) != 0;  // radio tabs only in vehicles with a radio
        loadingScreen = (raw & 64) != 0;
        boolean map = (raw & 128) != 0;
        if (map != menuMap) {
            menuMap = map;
            if (c == context) {
                return true;  // map buttons appear/disappear: redraw
            }
        }
        if (armed != armedInVehicle) {
            armedInVehicle = armed;
            recompute();
        }
        if (footArmed != armedOnFoot) {
            armedOnFoot = footArmed;
            recompute();
        }
        if (c == context) {
            return false;
        }
        context = c;
        // Foot <-> vehicle keeps the held stick, camera and still-active
        // buttons: a physical pad never lifts when CJ gets in or out, and the
        // game reads held levels (GetAccelerate/GetHorn/GetExitVehicle all
        // read NewState, Pad.cpp), so no fresh press is needed. Only controls
        // that stop being active are released (radio tabs on radio-less
        // vehicles, RECRUIT/DISBAND on foot only, NPC answers, menu/cutscene
        // transitions); the cutscene drops the stick and camera too.
        for (int i = 0; i < NPCTOTAL; i++) {
            if (buttonPid[i] != -1 && !active(i)) {
                int slot = find(buttonPid[i]);
                if (slot >= 0) {
                    slotClaim[slot] = CLAIM_NONE;
                }
                buttonPid[i] = -1;
            }
        }
        if (context == CTX_CUTSCENE) {
            stickPid = -1;
            camPid = -1;
            r3Pid = -1;
            lx = ly = rx = ry = 0;
        }
        if (context == CTX_VEHICLE && stickPid != -1) {
            // A stick already held while getting in must not horn: treat the
            // carried hold as steering so the 0.3 s timer only arms on a
            // fresh press, and drop a foot tap leaking into the double-tap
            // siren. Steering itself is unaffected (deflection still reads).
            stickMoved = true;
            lastTapShort = false;
            lastStickUpMs = -1;
        }
        hornHeld = pulseOn = false;
        hornPulseUntil = 0;
        recompute();
        return true;
    }

    boolean setNpc(int n) {
        if (n == npc) {
            return false;
        }
        npc = n;
        // Release only the answer buttons: locking onto a ped (R2) while
        // steering must not drop the stick or the aim.
        for (int i = NPC0; i < NPCTOTAL; i++) {
            if (buttonPid[i] != -1) {
                int slot = find(buttonPid[i]);
                if (slot >= 0) {
                    slotClaim[slot] = CLAIM_NONE;
                }
                buttonPid[i] = -1;
            }
        }
        recompute();
        return true;
    }

    boolean cutscene() { return context == CTX_CUTSCENE; }

    // Loading screens (boot, save load): the whole overlay hides.
    boolean loading() { return loadingScreen; }

    // Visible + hittable in the current context.
    boolean active(int i) {
        if (i < COUNT) {
            // Pause icon removed: pausing stays possible through START
            // (touch or physical, bit 9 opens the menu) and the Android back
            // key; the slot stays reserved so no index moves.
            if (i == 11) {
                return false;
            }
            // Menus show only what the frontend reads (Frontend_PC.cpp:2048/
            // 2134: Cross accepts, Triangle goes back; START resumes): the
            // stick and the prev/next arrows navigate. On the pause map it
            // also reads Circle (waypoint) and L2/R2 (zoom), Frontend.cpp:
            // 2729/2758/2825.
            if (menu) {
                return i == 4 || i == 7 || i == 10 || (menuMap && (i == 0 || i == 2 || i == 6));
            }
            // L2/R2 only exist in a vehicle (look around, drive-by). On foot
            // the bottom weapon tabs already send those bits (CTX_FOOT_BIT),
            // so the shoulders would only cover the radar's new home above L1.
            if (i == 0 || i == 2) {
                return menu || context == CTX_VEHICLE;
            }
            return context != CTX_CUTSCENE;
        }
        if (i < NPC0) {
            if (menu) {
                return i != SKIP;  // prev/next = Left/Right arrow keys (adjust values)
            }
            if (context == CTX_VEHICLE && i != SKIP && !vehicleRadio) {
                return false;  // bikes, police scanners, tanks: no station to change
            }
            return (i == SKIP) == (context == CTX_CUTSCENE);
        }
        // NPC answers: never in menus or cutscenes; RECRUIT/DISBAND on foot only.
        if (menu || context == CTX_CUTSCENE) {
            return false;
        }
        int j = i - NPC0;
        if (j >= 2) {
            return context == CTX_FOOT && (npc & NPC_RECRUIT) != 0;
        }
        return (npc & NPC_YESNO) != 0;
    }

    boolean skipDown() { return buttonPid[SKIP] != -1; }

    // Menus: prev/next press the Left/Right arrow keys ("LEFT / RIGHT /
    // MOUSEWHEEL - ADJUST": resolution, draw distance, volumes...).
    boolean menuLeftDown() { return menu && buttonPid[COUNT] != -1; }

    boolean menuRightDown() { return menu && buttonPid[COUNT + 1] != -1; }

    // Returns true when the visible layout changed (caller redraws).
    boolean setMenu(boolean m) {
        if (m == menu) {
            return false;
        }
        menu = m;
        camPid = -1;
        r3Pid = -1;
        // Menus show a smaller set: drop held buttons that just vanished.
        for (int i = 0; i < NPCTOTAL; i++) {
            if (buttonPid[i] != -1 && !active(i)) {
                int slot = find(buttonPid[i]);
                if (slot >= 0) {
                    slotClaim[slot] = CLAIM_NONE;
                }
                buttonPid[i] = -1;
            }
        }
        recompute();
        return true;
    }

    private final int[] slotPid = new int[MAX_SLOTS];
    private final int[] slotClaim = new int[MAX_SLOTS];
    private final int[] slotButton = new int[MAX_SLOTS];
    private final int[] buttonPid = new int[NPCTOTAL];

    private int stickPid = -1, camPid = -1, r3Pid = -1;
    private float stickAx, stickAy;
    private float stickX, stickY, camX, camY, camAx, camAy;
    private long lastCamDownMs = -1;
    private float lastCamDownX, lastCamDownY;

    private float lx, ly, rx, ry;
    private int buttons;

    TouchControls() {
        for (int i = 0; i < MAX_SLOTS; i++) {
            slotPid[i] = -1;
        }
        reset();
    }

    void configure(int w, int h, float s) {
        width = w;
        height = h;
        size = s < 0.75f ? 0.75f : (s > 1.5f ? 1.5f : s);
    }

    void reset() {
        for (int i = 0; i < MAX_SLOTS; i++) {
            slotPid[i] = -1;
            slotClaim[i] = CLAIM_NONE;
        }
        for (int i = 0; i < NPCTOTAL; i++) {
            buttonPid[i] = -1;
        }
        stickPid = -1;
        camPid = -1;
        r3Pid = -1;
        lx = ly = rx = ry = 0;
        buttons = 0;
        hornHeld = pulseOn = false;
        hornPulseUntil = 0;
    }

    // Returns true when the touch is claimed (stick, camera, R3 double-tap,
    // button or an already-claimed one): the Activity must not run the mouse
    // bridge for it. nowMs is uptimeMillis for the double-tap detector.
    boolean onDown(int pid, float x, float y, long nowMs) {
        int b = buttonAt(x, y);
        if (b >= 0) {
            // Shoulders first (they sit above the stick/camera zones).
            if (buttonPid[b] == -1) {
                buttonPid[b] = pid;
                claim(pid, CLAIM_BUTTON, b);
            } else {
                claim(pid, CLAIM_NONE, -1);
            }
            recompute();
            return true;
        }
        if (context == CTX_CUTSCENE) {
            claim(pid, CLAIM_NONE, -1);
            return true;  // only SKIP acts in a cutscene; swallow stray taps
        }
        // Physical-stick feel: only a finger that lands ON the stick (base
        // plus a small margin) grabs it; deflection is the drag from that
        // landing point, so an off-center press never jumps the knob.
        float gx = x - stickBaseX(), gy = y - stickBaseY(), gr = stickBaseR() * STICK_GRAB;
        if (gx * gx + gy * gy <= gr * gr && stickPid == -1) {
            stickPid = pid;
            if (context == CTX_VEHICLE && lastTapShort && lastStickUpMs >= 0
                    && nowMs - lastStickUpMs <= DOUBLE_TAP_STICK_MS) {
                hornPulseUntil = nowMs + HORN_PULSE_MS;  // double tap: siren toggle
                lastTapShort = false;
            }
            stickDownMs = nowMs;
            stickMoved = false;
            stickAx = x;  // relative stick: deflection = finger travel from here,
            stickAy = y;  // so pressing never teleports the knob
            stickX = x;
            stickY = y;
            claim(pid, CLAIM_STICK, -1);
            recompute();
            return true;
        }
        if (menu) {
            return false;  // mouse bridge: menu taps
        }
        if (camPid == -1) {
            // Double-tap on the camera zone (no drag): hold R3 (look behind)
            // until release, like clicking the right stick.
            float dx = x - lastCamDownX;
            float dy = y - lastCamDownY;
            long dt = nowMs - lastCamDownMs;
            if (lastCamDownMs >= 0 && dt >= 0 && dt <= DOUBLE_TAP_MS
                    && dx * dx + dy * dy <= DOUBLE_TAP_PX * DOUBLE_TAP_PX) {
                lastCamDownMs = -1;
                r3Pid = pid;
                buttons |= 1 << 11;
                claim(pid, CLAIM_BUTTON, -1);
                recompute();
                return true;
            }
            lastCamDownMs = nowMs;
            lastCamDownX = x;
            lastCamDownY = y;
            camPid = pid;
            camAx = x;
            camAy = y;
            camX = x;
            camY = y;
            claim(pid, CLAIM_CAM, -1);
            recompute();
            return true;
        }
        claim(pid, CLAIM_NONE, -1);
        return true;
    }

    boolean onMove(int pid, float x, float y) {
        int slot = find(pid);
        if (slot < 0) {
            return false;
        }
        if (slotClaim[slot] == CLAIM_STICK) {
            stickX = x;
            stickY = y;
            recompute();
            if (lx * lx + ly * ly > HORN_STILL * HORN_STILL && !stickMoved) {
                stickMoved = true;  // steering: no horn
                if (hornHeld) {
                    hornHeld = false;
                    recompute();
                }
            }
            return true;
        }
        if (slotClaim[slot] == CLAIM_CAM) {
            camX = x;
            camY = y;
            recompute();
            return true;
        }
        return slotClaim[slot] != CLAIM_NONE;
    }

    boolean onUp(int pid) {
        int slot = find(pid);
        if (slot < 0) {
            return false;
        }
        boolean claimed = slotClaim[slot] != CLAIM_NONE;
        if (slotClaim[slot] == CLAIM_BUTTON && slotButton[slot] >= 0) {
            buttonPid[slotButton[slot]] = -1;
        }
        if (pid == stickPid) {
            stickPid = -1;
            long now = android.os.SystemClock.uptimeMillis();
            lastTapShort = !stickMoved && stickDownMs >= 0 && now - stickDownMs < SHORT_TAP_MS;
            lastStickUpMs = now;
            hornHeld = false;
        }
        if (pid == camPid) {
            camPid = -1;
        }
        if (pid == r3Pid) {
            r3Pid = -1;
        }
        slotPid[slot] = -1;
        slotClaim[slot] = CLAIM_NONE;
        recompute();
        return claimed;
    }

    int padButtons() { return buttons; }

    float stickX() { return lx; }

    float stickY() { return ly; }

    float camX() { return rx; }

    float camY() { return ry; }

    boolean hasStick() { return stickPid != -1; }

    boolean hasCam() { return camPid != -1 || r3Pid != -1; }

    // Draw accessors (pixels).
    int buttonCount() { return NPCTOTAL; }

    float buttonX(int i) {
        if (i < COUNT) return CX[i] * width;
        if (i < NPC0) return (context == CTX_VEHICLE && !menu ? CTX_CAR_X : CTX_FOOT_X)[i - COUNT] * width;
        return NPC_X[i - NPC0] * width;
    }

    float buttonY(int i) {
        if (i < COUNT) return CY[i] * height;
        if (i < NPC0) return (context == CTX_VEHICLE && !menu ? CTX_CAR_Y : CTX_FOOT_Y)[i - COUNT] * height;
        return NPC_Y[i - NPC0] * height;
    }

    float buttonR(int i) {
        float r;
        if (i < COUNT) {
            r = CR[i];
        } else if (i < NPC0) {
            r = context == CTX_VEHICLE && !menu && i != SKIP ? CTX_CAR_R : CTX_R[i - COUNT];
        } else {
            r = NPC_R;
        }
        return r * Math.min(width, height) * size;
    }

    boolean buttonDown(int i) { return buttonPid[i] != -1; }

    String buttonId(int i) {
        if (i < COUNT) return IDS[i];
        if (i < NPC0) return CTX_IDS[i - COUNT];
        return NPC_IDS[i - NPC0];
    }

    String buttonLabel(int i) {
        if (i < COUNT) return LABELS[i];
        if (i < NPC0) return i == SKIP ? "SKIP" : null;
        return NPC_LABELS[i - NPC0];
    }

    // Face buttons (tri/sq/cir/cross): drawn discs with an invisible extra
    // hit margin (fat fingers); see FACE_HIT_EXTRA.
    static boolean isFace(int i) { return i >= 4 && i < 8; }

    // L1/L2/R1/R2, SKIP and the NPC answers: wide rounded rectangles (half width 2r, half height r).
    static boolean isShoulder(int i) {
        if (i >= NPC0) return true;
        return i < COUNT ? LABELS[i] != null : i == SKIP;
    }

    // select/center/start are bare glyphs (no disc or ring); pause keeps its
    // slot (index 11) but is never drawn or hit, see active().
    static boolean isBare(int i) { return i >= 8 && i < COUNT; }

    // prev/next: pointed tab outlines.
    static boolean isTab(int i) { return i == COUNT || i == COUNT + 1; }

    float stickBaseX() { return STICK_HOME_X * width; }

    float stickBaseY() { return STICK_HOME_Y * height; }

    float stickBaseR() { return STICK_BASE_R * Math.min(width, height) * size; }

    float stickKnobX() { return stickBaseX() + lx * stickBaseR(); }

    float stickKnobY() { return stickBaseY() - ly * stickBaseR(); }

    private void claim(int pid, int kind, int button) {
        for (int i = 0; i < MAX_SLOTS; i++) {
            if (slotPid[i] == -1) {
                slotPid[i] = pid;
                slotClaim[i] = kind;
                slotButton[i] = button;
                return;
            }
        }
    }

    private int find(int pid) {
        for (int i = 0; i < MAX_SLOTS; i++) {
            if (slotPid[i] == pid) {
                return i;
            }
        }
        return -1;
    }

    private int buttonAt(float x, float y) {
        if (width <= 0 || height <= 0) {
            return -1;
        }
        // Single winner: nearest centre among all in-range hits, so enlarged
        // face areas never double-trigger in the gaps between them.
        int best = -1;
        float bestD2 = Float.MAX_VALUE;
        for (int i = 0; i < NPCTOTAL; i++) {
            if (!active(i)) {
                continue;
            }
            float dx = x - buttonX(i);
            float dy = y - buttonY(i);
            float r = buttonR(i);
            boolean box = isShoulder(i) || isTab(i);
            float hw = isShoulder(i) ? 2 * r : (isTab(i) ? 1.4f * r : 0);
            boolean hit;
            if (box) {
                hit = Math.abs(dx) <= hw && Math.abs(dy) <= r;
            } else {
                float hr = r + (isFace(i) ? FACE_HIT_EXTRA * Math.min(width, height) * size : 0);
                hit = dx * dx + dy * dy <= hr * hr;
            }
            if (hit) {
                float d2 = dx * dx + dy * dy;
                if (d2 < bestD2) {
                    bestD2 = d2;
                    best = i;
                }
            }
        }
        return best;
    }

    private void recompute() {
        int mask = r3Pid != -1 ? 1 << 11 : 0;
        for (int i = 0; i < NPCTOTAL; i++) {
            if (buttonPid[i] == -1) {
                continue;
            }
            int bit;
            if (i < COUNT) {
                bit = BITS[i];
            } else if (i < NPC0) {
                bit = menu ? -1 : (context == CTX_VEHICLE ? CTX_CAR_BIT : CTX_FOOT_BIT)[i - COUNT];
            } else {
                bit = menu ? -1 : npcBit(i - NPC0);
            }
            if (bit >= 0) {
                mask |= 1 << bit;
            }
        }
        if (hornHeld || pulseOn) {
            mask |= 1 << 10;  // horn (ls = DI 10)
        }
        // Drive-by: in a vehicle with a weapon, holding L2/R2 (look left/right)
        // also fires (VEHICLE_FIREWEAPON = DI 2 = south bit), touch only.
        if (context == CTX_VEHICLE && armedInVehicle && !menu && (buttonPid[0] != -1 || buttonPid[2] != -1)) {
            mask |= 1 << 0;
        }
        // On foot while armed, Circle (button 6, east = fire: CPad::GetWeapon
        // reads ButtonCircle in modes 0/1, Pad.cpp:910) also holds R1 (bit 5
        // = target lock: CPad::GetTarget reads RightShoulder1, Pad.cpp:1116),
        // so one tap locks on and fires; unarmed (fists) sends Circle alone.
        if (context == CTX_FOOT && armedOnFoot && !menu && buttonPid[6] != -1) {
            mask |= 1 << 5;
        }
        buttons = mask;
        lx = ly = rx = ry = 0;
        float m = Math.min(width, height);
        if (m <= 0) {
            return;
        }
        if (stickPid != -1) {
            float[] v = dragVec(stickX - stickAx, stickY - stickAy,
                    STICK_BASE_R * m * size);
            lx = v[0];
            ly = v[1];
        }
        if (camPid != -1) {
            float[] v = dragVec(camX - camBaseX(), camY - camBaseY(), CAM_RANGE * m);
            rx = v[0];
            ry = v[1];
        }
    }

    float camBaseX() { return camAx; }

    float camBaseY() { return camAy; }

    // NPC pad bit when the mirror says it applies here, else -1. YES/NO ride
    // along in a vehicle too (a solicit can reach CJ in his car); RECRUIT /
    // DISBAND need CJ on foot (ProcessGroupBehaviour ignores them in a car).
    private int npcBit(int j) {
        if (j < 2) {
            return (npc & NPC_YESNO) != 0 && context != CTX_CUTSCENE ? NPC_BITS[j] : -1;
        }
        return (npc & NPC_RECRUIT) != 0 && context == CTX_FOOT ? NPC_BITS[j] : -1;
    }

    // Same math as touch_map.hpp drag_vector (dx right-positive, dy
    // down-positive): unit-circle clamp + deadzone, +y up output.
    static float[] dragVec(float dx, float dy, float range) {
        float[] out = {0, 0};
        if (!(range > 0)) {
            return out;
        }
        float x = dx / range;
        float y = -dy / range;
        float len = (float) Math.sqrt(x * x + y * y);
        if (len > 1.0f) {
            x /= len;
            y /= len;
            len = 1.0f;
        }
        if (len < DEADZONE) {
            return out;
        }
        out[0] = x < -1 ? -1 : (x > 1 ? 1 : x);
        out[1] = y < -1 ? -1 : (y > 1 ? 1 : y);
        return out;
    }
}
