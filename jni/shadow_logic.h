// Logika murni (tanpa dependensi game) -> bisa diuji di PC.
// v1.1: + LOD jarak (soft di >50% jarak) + cull arah pandang (membelakangi) dengan hysteresis.
#pragma once
#include <cstdint>
#include <vector>
#include <algorithm>

enum ShadowLod { LOD_FULL = 0, LOD_SOFT = 1 };

struct ShadowCfg {
    int   maxSlots = 6, minSlots = 1;
    float enterDist = 28.f, exitDist = 36.f;   // hysteresis jarak
    float lodDist = 14.f;                      // = 50% enterDist -> mulai SOFT
    float lodBack = 0.85f;                     // balik FULL jika < lodDist*0.85
    int   lodDwell = 30;                       // min frame sebelum LOD boleh berubah lagi
    float nearSafe = 6.f;                      // di dalam jarak ini TIDAK PERNAH di-cull arah
    float hideDot = 0.20f;                     // cos sudut: di bawah ini (>~78 deg dari arah kamera) -> lepas slot
    float showDot = 0.35f;                     // di atas ini (<~70 deg) -> boleh masuk lagi
    int   graceFrames = 20, swapCooldown = 45;
    float swapMargin = 0.70f;
    float fpsLow = 32.f, fpsHigh = 42.f;
    int   govDownFrames = 60, govUpFrames = 240;
};

struct ShadowDecision { bool allow; int lod; };

class ShadowSelector {
public:
    explicit ShadowSelector(const ShadowCfg& c = {}) : cfg(c), budget(c.maxSlots) {}

    // dot = cos sudut antara arah depan kamera dan arah ke entitas (1 = tepat di depan).
    ShadowDecision Request(const void* e, float dist2, float dot) {
        const bool nearby = dist2 < cfg.nearSafe * cfg.nearSafe;
        for (size_t i = 0; i < slots.size(); ++i) {
            Slot& s = slots[i];
            if (s.e != e) continue;
            if (dist2 > cfg.exitDist * cfg.exitDist || (!nearby && dot < cfg.hideDot)) {
                slots.erase(slots.begin() + i); return {false, LOD_FULL};
            }
            s.lastSeen = frame; s.d2 = dist2;
            if (frame - s.lodSince >= (uint32_t)cfg.lodDwell) {
                float ld2 = cfg.lodDist * cfg.lodDist, lb = cfg.lodDist * cfg.lodBack;
                if (s.lod == LOD_FULL && dist2 > ld2)       { s.lod = LOD_SOFT; s.lodSince = frame; }
                else if (s.lod == LOD_SOFT && dist2 < lb*lb) { s.lod = LOD_FULL; s.lodSince = frame; }
            }
            return {true, s.lod};
        }
        if (dist2 > cfg.enterDist * cfg.enterDist) return {false, LOD_FULL};
        if (!nearby && dot < cfg.showDot)          return {false, LOD_FULL};
        int lod0 = dist2 > cfg.lodDist * cfg.lodDist ? LOD_SOFT : LOD_FULL;

        if ((int)slots.size() < budget) { slots.push_back({e, dist2, frame, frame, lod0, frame}); return {true, lod0}; }
        int far = -1; float fd = -1.f;
        for (size_t i = 0; i < slots.size(); ++i)
            if (frame - slots[i].admitted >= (uint32_t)cfg.swapCooldown && slots[i].d2 > fd) { fd = slots[i].d2; far = (int)i; }
        if (far >= 0 && dist2 < fd * cfg.swapMargin * cfg.swapMargin) {
            slots[far] = {e, dist2, frame, frame, lod0, frame}; return {true, lod0};
        }
        return {false, LOD_FULL};
    }

    void EndFrame(float frameMs) {
        ++frame;
        slots.erase(std::remove_if(slots.begin(), slots.end(),
            [&](const Slot& s){ return frame - s.lastSeen > (uint32_t)cfg.graceFrames; }), slots.end());
        if ((int)slots.size() > budget && !slots.empty())
            slots.erase(std::max_element(slots.begin(), slots.end(),
                [](const Slot& a, const Slot& b){ return a.d2 < b.d2; }));
        ema = ema == 0.f ? frameMs : ema * 0.95f + frameMs * 0.05f;
        float fps = ema > 0.f ? 1000.f / ema : 60.f;
        if (fps < cfg.fpsLow)       { lowCnt++; highCnt = 0; }
        else if (fps > cfg.fpsHigh) { highCnt++; lowCnt = 0; }
        else                        { lowCnt = highCnt = 0; }
        if (lowCnt  >= cfg.govDownFrames && budget > cfg.minSlots) { budget--; lowCnt = 0; }
        if (highCnt >= cfg.govUpFrames   && budget < cfg.maxSlots) { budget++; highCnt = 0; }
    }
    int Budget() const { return budget; } int Active() const { return (int)slots.size(); }
    float Fps() const { return ema > 0.f ? 1000.f / ema : 0.f; }
private:
    struct Slot { const void* e; float d2; uint32_t lastSeen, admitted; int lod; uint32_t lodSince; };
    ShadowCfg cfg; std::vector<Slot> slots;
    uint32_t frame = 0; int budget; float ema = 0.f; int lowCnt = 0, highCnt = 0;
};

