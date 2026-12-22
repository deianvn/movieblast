package com.movieblast.app;

import org.kit2d.RemoteDirectionInput;

/** Host-side regression test; no Android runtime or test dependency is needed. */
public final class RemoteDirectionInputTests {
    private static void require(boolean value, String message) {
        if (!value) throw new AssertionError(message);
    }

    public static void main(String[] args) {
        RemoteDirectionInput input = new RemoteDirectionInput();
        input.accept(1, true, false, 1000, 1000);
        require((input.consume(1000) & 3) == 2, "Initial right press is held");
        for (int i = 0; i < 100; ++i) input.accept(1, true, true, 1500 + i, 1500 + i);
        long held = input.consume(1600);
        require((held & 3) == 2 && ((held >> 2) & 3) == 0, "Repeats refresh state without queuing presses");
        input.accept(1, false, false, 1601, 1601);
        require((input.consume(1601) & 3) == 0, "Release stops hold immediately");
        input.accept(1, true, true, 1500, 1800);
        require((input.consume(1800) & 15) == 0, "Stale repeat cannot restart seeking");
        for (int i = 0; i < 100; ++i) {
            input.accept(1, true, false, 2000 + i, 2000 + i);
            input.accept(1, false, false, 2000 + i, 2000 + i);
        }
        long burst = input.consume(2100);
        require((burst & 3) == 0 && ((burst >> 2) & 3) == 2, "Tap backlog becomes one released tap");
        require((input.consume(2101) & 15) == 0, "No backlog remains for later frames");
        input.accept(-1, true, false, 3000, 3000);
        input.consume(3000);
        require((input.consume(3801) & 3) == 0, "Missing initial key-up cannot latch forever");
        input.accept(-1, true, false, 4000, 4000);
        input.accept(-1, true, true, 4500, 4500);
        input.consume(4500);
        require((input.consume(4741) & 3) == 0, "Missing key-up after repeats expires promptly");
        input.accept(1, true, false, 4800, 4800);
        input.accept(1, true, false, 5100, 5100);
        input.consume(5100);
        require((input.consume(5341) & 3) == 0, "Repeat events without Android repeat flags also expire");
        input.accept(1, true, false, 6000, 6000);
        input.cancel();
        require((input.consume(6001) & 15) == 0, "Focus loss cancels held keys and pending taps");

        input.accept(1, true, false, 7000, 7000, true);
        long cecPress = input.consume(7000);
        require((cecPress & 64) != 0 && ((cecPress >> 2) & 3) == 2, "HDMI source and distinct press reach the player");
        // CEC can give a delayed message a new timestamp. None may become a new click.
        for (long time = 7500; time <= 10000; time += 100) {
            input.accept(1, true, true, time, time, true);
            long repeated = input.consume(time);
            require((repeated & 64) != 0 && ((repeated >> 2) & 3) == 0,
                    "Freshly stamped CEC repeats retain source metadata without another press");
        }
        input.accept(1, false, false, 10100, 10100, true);
        input.accept(1, true, false, 10200, 10200, true);
        require(((input.consume(10200) >> 2) & 3) == 2, "Release and a new press permit another CEC step");
        input.consume(11001); // Expire the hold without receiving a physical release.
        input.accept(1, true, false, 11100, 11100, true);
        require(((input.consume(11100) >> 2) & 3) == 0,
                "CEC repeat with a reset repeat count after hold expiry is still ignored until UP");
        input.cancel();
        input.consume(12000, 2); // User explicitly forces CEC for a non-HDMI input source.
        input.accept(1, true, false, 12100, 12100);
        require(((input.consume(12100, 2) >> 2) & 3) == 2, "Forced CEC permits the initial click");
        input.consume(13000, 2);
        input.accept(1, true, false, 13100, 13100);
        require(((input.consume(13100, 2) >> 2) & 3) == 0,
                "Forced compatibility also ignores repeat-count resets after expiry");
        input.accept(1, false, false, 13200, 13200);
        input.accept(1, true, false, 13300, 13300);
        require(((input.consume(13300, 2) >> 2) & 3) == 2, "A real release rearms the next forced CEC click");

        input.cancel();
        input.consume(14000, 0);
        input.accept(1, true, false, 14000, 14000, true);
        input.consume(14000, 0);
        input.consume(14801, 0); // Safety timeout without a physical UP.
        input.accept(1, true, true, 14900, 14900, true);
        require((input.consume(14900, 0) & 3) == 2,
                "Auto resumes a live HDMI hold after a sparse repeat gap");
        input.accept(1, false, false, 14910, 14910, true);
        input.accept(1, true, true, 14920, 14920, true);
        require((input.consume(14920, 0) & 15) == 0,
                "A fresh repeat cannot revive a physically released key");

        input.cancel();
        input.consume(15000, 1);
        input.accept(-1, true, false, 15000, 15000, true);
        input.consume(15000, 1);
        input.accept(-1, true, true, 15500, 15500, true);
        input.consume(15500, 1);
        input.consume(15741, 1);
        input.accept(-1, true, true, 15900, 15900, true);
        require((input.consume(15900, 1) & 3) == 1,
                "Normal HDMI input recovers after the repeat lease expires");
        System.out.println("[PASS] RemoteDirectionInputTests");
    }
}
