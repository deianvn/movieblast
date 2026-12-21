package com.movieblast.app;

/** Latest remote state, independent of SDL's potentially delayed event queue. */
public final class RemoteDirectionInput {
    private static final long MAX_EVENT_AGE_MS = 250;
    private static final long INITIAL_HOLD_LEASE_MS = 800;
    private static final long REPEAT_HOLD_LEASE_MS = 240;
    private final boolean[] down = new boolean[2];
    private final boolean[] repeating = new boolean[2];
    // Physical release and a safety-lease expiry are different: a later live
    // repeat can refresh an expired hold, but cannot undo a real key-up.
    private final boolean[] pressedUntilUp = new boolean[2];
    private final long[] lastEventMs = new long[2];
    private final long[] pressMs = new long[2];
    private int pendingPresses;
    private int lastDirection;
    private boolean cecSource;

    // direction: -1 left, +1 right. Times use Android's monotonic uptime clock.
    public synchronized void accept(int direction, boolean pressed, boolean repeat,
                                    long eventMs, long nowMs) {
        accept(direction, pressed, repeat, eventMs, nowMs, false);
    }

    public synchronized void accept(int direction, boolean pressed, boolean repeat,
                                    long eventMs, long nowMs, boolean viaCec) {
        final int index = direction < 0 ? 0 : 1;
        final int bit = 1 << index;
        if (!pressed) {
            if (eventMs >= lastEventMs[index]) {
                down[index] = false;
                repeating[index] = false;
                pressedUntilUp[index] = false;
                lastEventMs[index] = eventMs;
            }
            return;
        }
        // A delayed repeat must never revive a released key or replay an old hold.
        if (nowMs - eventMs > MAX_EVENT_AGE_MS || eventMs < lastEventMs[index] ||
                (repeat && !pressedUntilUp[index])) return;
        cecSource = viaCec;
        if (!pressedUntilUp[index]) {
            pressMs[index] = eventMs;
            pendingPresses |= bit;
            lastDirection = direction;
        }
        pressedUntilUp[index] = true;
        down[index] = true;
        // Some TV/IR remotes omit Android's repeat counter on repeated down events.
        repeating[index] |= repeat || eventMs - pressMs[index] >= 300;
        lastEventMs[index] = eventMs;
    }

    // Packed: live held [0:1], fresh tap [2:3], last direction [4:5], HDMI-CEC [6].
    // Multiple queued taps coalesce into one action in the next rendered frame.
    public synchronized long consume(long nowMs) {
        return consume(nowMs, 0);
    }

    public synchronized long consume(long nowMs, int mode) {
        // Mode is interpreted by the native consumer. HDMI source metadata must
        // not silently enable a different filter when Normal/Auto is selected.
        int held = 0;
        int pressed = pendingPresses;
        pendingPresses = 0;
        for (int i = 0; i < 2; ++i) {
            final long lease = repeating[i] ? REPEAT_HOLD_LEASE_MS : INITIAL_HOLD_LEASE_MS;
            if (down[i] && nowMs - lastEventMs[i] <= lease) {
                held |= 1 << i;
            } else {
                down[i] = false;
                repeating[i] = false;
            }
            if (nowMs - pressMs[i] > MAX_EVENT_AGE_MS) pressed &= ~(1 << i);
        }
        final int last = lastDirection < 0 ? 1 : lastDirection > 0 ? 2 : 0;
        return held | (pressed << 2) | (last << 4) | (cecSource ? 64 : 0);
    }

    public synchronized void cancel() {
        down[0] = down[1] = false;
        repeating[0] = repeating[1] = false;
        pressedUntilUp[0] = pressedUntilUp[1] = false;
        pendingPresses = 0;
        lastDirection = 0;
        cecSource = false;
    }
}
