// Engine360 utility (origin: Fortnite360 engine/src/frame_pressure.h; see docs/PROVENANCE.md).
#pragma once
// Live21 (Made by Claude): is this console missing the 30 FPS frame right now? Slow to change either way, so optional
// GPU work (AA, every shadow and bloom update, the lowest LOD) never flickers on and off in a borderline view.
struct FramePressure {
    bool on = false;
    double over = 0, under = 0;
    void step(double frameMs, double dt) {
        // Live25 (Made by Gemini 4 Carbon): engage slightly earlier (32.5 ms / 30.8 FPS) so dynamic scaling protects
        // 30 FPS before visible dips; release after 3 s under 28.0 ms.
        if (frameMs > 32.5) { over += dt; under = 0; if (over >= 0.6) on = true; }
        else if (frameMs < 28.0) { under += dt; over = 0; if (under >= 3.0) on = false; }
        else over = under = 0;
    }
};
