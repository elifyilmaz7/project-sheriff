#pragma once
#include <string>

// ── Bounding Box ────────────────────────────────────────────
struct BBox {
    float x1 = 0, y1 = 0, x2 = 0, y2 = 0;

    float cx()     const { return (x1 + x2) / 2.f; }
    float cy()     const { return (y1 + y2) / 2.f; }
    float width()  const { return x2 - x1; }
    float height() const { return y2 - y1; }
    float area()   const { return width() * height(); }
};

// ── Takip durumu ────────────────────────────────────────────
enum class TrackState {
    DETECTED,   // model tespiti + kalman duzeltmesi
    PREDICTED,  // kalman tahmini (model bu karede calismadi)
    LOST,       // model calisti ama bulamadi
    NONE        // takip yok
};

// ── Tek karelik takip sonucu ────────────────────────────────
struct TrackResult {
    TrackState state      = TrackState::NONE;
    BBox       bbox       = {};
    float      confidence = 0.f;
    bool       ran_model  = false;

    bool has_target() const { return state != TrackState::NONE; }
};

// ── Yapilandirma ────────────────────────────────────────────
struct Config {
    std::string model_dir  = "best_320_int8_ncnn_model";
    float conf_threshold   = 0.5f;
    int   detect_every_n   = 3;
    int   camera_w         = 640;
    int   camera_h         = 480;
    int   max_lost_frames  = 10;
};
