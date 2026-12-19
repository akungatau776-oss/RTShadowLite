// RTShadowLite v1.2 - AML mod untuk GTA SA Android (libGTASA.so), 32-bit & 64-bit
// Real-time shadow: budget adaptif, slot sticky (anti-kedip), LOD jarak, cull arah pandang.
#include <mod/amlmod.h>
#include <mod/logger.h>
#include <mod/config.h>
#include <time.h>
#include <math.h>
#include "shadow_logic.h"

MYMOD(net.rtshadowlite, RTShadowLite, 1.2, local)

static uintptr_t       pGTASA;
static void*           hGTASA;
static Config*         cfg;
static ShadowSelector* sel;

struct CVector { float x, y, z; };

// ---- Offset struktur. Default berbeda 32/64-bit, bisa dioverride lewat ini (tanpa compile ulang) ----
// CPlaceable: vtable | CSimpleTransform{pos,heading} | CMatrix* m_matrix
//   32-bit: simplePos=0x04, matrix=0x14      64-bit: simplePos=0x08, matrix=0x18
// CMatrix (sama di kedua arsitektur): at=0x20, pos=0x30
#ifdef __LP64__
 #define DEF_OFF_MATRIX     0x18
 #define DEF_OFF_SIMPLEPOS  0x08
#else
 #define DEF_OFF_MATRIX     0x14
 #define DEF_OFF_SIMPLEPOS  0x04
#endif
static int offMatrix = DEF_OFF_MATRIX, offSimplePos = DEF_OFF_SIMPLEPOS, offMatPos = 0x30, offMatAt = 0x20;

static void* pTheCamera = nullptr;     // simbol data "TheCamera"
static bool  geomOk = true;            // dimatikan otomatis jika offset ternyata salah
static int   badReads = 0;

static inline double NowMs() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000.0 + t.tv_nsec / 1e6; }

static inline bool SaneVec(const CVector& v) {
    return isfinite(v.x) && isfinite(v.y) && isfinite(v.z) &&
           fabsf(v.x) < 20000.f && fabsf(v.y) < 20000.f && fabsf(v.z) < 20000.f;
}
static const char* MatrixOf(const void* obj) {
    const char* m = *(const char* const*)((const char*)obj + offMatrix);
    return (m && ((uintptr_t)m & 7) == 0 && (uintptr_t)m > 0x10000) ? m : nullptr;
}
static const CVector* EntPos(const void* ent) {
    if (!ent) return nullptr;
    const char* m = MatrixOf(ent);
    return m ? (const CVector*)(m + offMatPos) : (const CVector*)((const char*)ent + offSimplePos);
}
static bool CamState(CVector& pos, CVector& fwd) {
    if (!pTheCamera) return false;
    const char* m = MatrixOf(pTheCamera);
    if (!m) return false;
    pos = *(const CVector*)(m + offMatPos); fwd = *(const CVector*)(m + offMatAt);
    return true;
}

// SOFT = tekstur lebih kecil + 0 blur pass (tampak lembut karena bilinear, tapi LEBIH MURAH dari blur).
// Offset field CRealTimeShadow harus diisi per versi; default no-op aman.
static void ApplyLod(void* /*phys*/, int /*lod*/) {}

// ---- Hook 1: sekali per frame -> tick governor FPS ----
DECL_HOOK(void, RTShadowMgr_Update, void* self)
{
    static double last = 0;
    double n = NowMs();
    if (last > 0) sel->EndFrame((float)(n - last));
    last = n;
    RTShadowMgr_Update(self);
}

// ---- Hook 2: tiap entitas yang minta real-time shadow ----
// Ditolak => shadow bawaan engine (blob/stored) tetap dipakai => semua objek tetap punya shadow.
DECL_HOOK(void, StoreRealTimeShadow, void* phys, float a, float b, float c, float d, float e, float f)
{
    float d2 = 0.f, dot = 1.f;
    if (geomOk) {
        CVector cp, cf; const CVector* ep = EntPos(phys);
        if (ep && CamState(cp, cf)) {
            if (SaneVec(*ep) && SaneVec(cp) && SaneVec(cf)) {
                float dx = ep->x - cp.x, dy = ep->y - cp.y, dz = ep->z - cp.z;
                d2 = dx*dx + dy*dy + dz*dz;
                float len = sqrtf(d2);
                if (len > 0.001f) dot = (dx*cf.x + dy*cf.y + dz*cf.z) / len;
                badReads = 0;
            } else if (++badReads > 60) {        // offset salah -> matikan fitur geometri, budget tetap jalan
                geomOk = false; logger->Error("Offset tidak valid, LOD jarak & cull arah dimatikan");
            }
        }
    }
    ShadowDecision r = sel->Request(phys, d2, dot);
    if (!r.allow) return;
    ApplyLod(phys, r.lod);
    StoreRealTimeShadow(phys, a, b, c, d, e, f);
}

static void* Sym(const char* s) {
    void* p = aml->GetSym(hGTASA, s);
    if (!p) logger->Error("Simbol tidak ditemukan: %s", s);
    return p;
}

extern "C" void OnModLoad()
{
    logger->SetTag("RTShadowLite");
    cfg    = new Config("RTShadowLite");
    pGTASA = aml->GetLib("libGTASA.so");
    hGTASA = aml->GetLibHandle("libGTASA.so");
    if (!pGTASA || !hGTASA) { logger->Error("libGTASA tidak ditemukan"); return; }

    ShadowCfg c;
    c.maxSlots  = cfg->Bind("MaxSlots",  6,    "Main")->GetInt();
    c.enterDist = cfg->Bind("EnterDist", 28.f, "Main")->GetFloat();
    c.exitDist  = cfg->Bind("ExitDist",  36.f, "Main")->GetFloat();
    c.lodDist   = c.enterDist * 0.5f;
    c.hideDot   = cfg->Bind("HideDot",   0.20f, "Main")->GetFloat();
    c.showDot   = cfg->Bind("ShowDot",   0.35f, "Main")->GetFloat();
    c.fpsLow    = cfg->Bind("FpsLow",    32.f, "Main")->GetFloat();
    c.fpsHigh   = cfg->Bind("FpsHigh",   42.f, "Main")->GetFloat();
    offMatrix    = cfg->Bind("OffMatrix",    DEF_OFF_MATRIX,    "Offsets")->GetInt();
    offSimplePos = cfg->Bind("OffSimplePos", DEF_OFF_SIMPLEPOS, "Offsets")->GetInt();
    offMatPos    = cfg->Bind("OffMatPos",    0x30,              "Offsets")->GetInt();
    offMatAt     = cfg->Bind("OffMatAt",     0x20,              "Offsets")->GetInt();
    cfg->Save();
    sel = new ShadowSelector(c);

    pTheCamera = aml->GetSym(hGTASA, "TheCamera");
    if (!pTheCamera) logger->Error("TheCamera tidak ada: cull arah & LOD jarak nonaktif");

    // Verifikasi: nm -D libGTASA.so | grep -i shadow   (nama mangling sama di 32/64-bit)
    void* upd = Sym("_ZN21CRealTimeShadowManager6UpdateEv");
    void* stm = Sym("_ZN8CShadows19StoreRealTimeShadowEP9CPhysicalffffff");
    if (!upd || !stm) { logger->Error("Mod dinonaktifkan (aman, tanpa hook)"); return; }

    HOOK(RTShadowMgr_Update, upd);
    HOOK(StoreRealTimeShadow, stm);
    logger->Info("RTShadowLite aktif (%d-bit): slot=%d", (int)(sizeof(void*) * 8), c.maxSlots);
}

