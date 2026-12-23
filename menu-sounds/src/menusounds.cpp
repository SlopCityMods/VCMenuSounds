// MenuSounds: plays your own files in place of GTA VI's menu hover / click sounds.
// Loaded from plugins\ by VISE. Game build 1.0.2.1 (stamp 6AF783D4); any other build is left alone.
//
// Menu widgets play a sound through one function, +23C2BF0(item): sound name hash at +8, sound set hash at +C.
// The pause menu opening and closing is one call at +43D8CBD, which picks PAUSE or RESUME.
// A name listed below whose file is loaded is played here and the game's call is skipped. Everything else runs as before.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <xaudio2.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <algorithm>
#include <atomic>
#include <vector>
#pragma comment(lib, "xaudio2.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "ole32.lib")
typedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64;

static const u32 kStamp = 0x6AF783D4, kImageSize = 0x0B06D000, kPlay = 0x23C2BF0, kPauseCall = 0x43D8CBD, kPlayFromSet = 0x1D28D60;
static u8* g_base; static wchar_t g_dir[MAX_PATH];

struct Voice { IXAudio2SourceVoice* v; int state; u64 since; };      // state: 0 idle, 1 playing, 2 fading out
struct Sound {
    const char* name; u32 entries[8];
    std::vector<u8> pcm; std::vector<u8> fmt; Voice voices[8]; u32 next; bool ready;
    float volume; wchar_t file[MAX_PATH]; FILETIME stamp; std::atomic<u32> played;  bool told;
};
static Sound g_sounds[] = {
    {"hover", {0xDCC558BB /*NAV_UP*/, 0xABA68430 /*NAV_DOWN*/, 0x4D99BF9C /*NAV_LEFT*/, 0x4C3FE1E7 /*NAV_RIGHT*/}},
    // These two are also in "click" below, which plays them when they have no file of their own.
    {"waypoint-set",    {0x5AFBAFCC /*WAYPOINT_SET*/}},
    {"waypoint-remove", {0xACDA34F4 /*WAYPOINT_REMOVE*/}},
    {"click", {0x5DAFDC72 /*ACCEPT*/, 0x067F0224 /*LIST_ITEM_SELECT*/, 0xD15BBD60 /*ENTER_LIST*/, 0x5AFBAFCC /*WAYPOINT_SET*/, 0xACDA34F4 /*WAYPOINT_REMOVE*/}},
    {"back",  {0x37418674 /*BACK*/}},
    {"tab",   {0x94C04065 /*left*/, 0xBE530FA2 /*right*/}},
    {"value", {0x44958A39 /*left*/, 0x6136D07B /*right*/}},
    {"open",  {0x9D8CDDC8 /*PAUSE*/}},
    {"close", {0x2505A370 /*RESUME*/}},
};
static SRWLOCK g_lock = SRWLOCK_INIT;      // guards voices and buffers; the game thread only ever tries it
static IXAudio2* g_xa; static IXAudio2MasteringVoice* g_master; static std::atomic<bool> g_broken{false};

static void say(const char* f, ...) {
    wchar_t p[MAX_PATH]; swprintf_s(p, L"%s\\menu-sounds.log", g_dir);
    FILE* o = _wfsopen(p, L"a", _SH_DENYNO); if (!o) return;
    SYSTEMTIME t; GetLocalTime(&t); fprintf(o, "%02d:%02d:%02d ", t.wHour, t.wMinute, t.wSecond);
    va_list a; va_start(a, f); vfprintf(o, f, a); va_end(a); fputc('\n', o); fclose(o);
}

struct Watch : IXAudio2EngineCallback {
    void STDMETHODCALLTYPE OnProcessingPassStart() override {}
    void STDMETHODCALLTYPE OnProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnCriticalError(HRESULT) override { g_broken = true; }
} g_watch;

// ---------------------------------------------------------------- the hook
static void (*oPlay)(u8*);
static bool playMine(u32 entry) {
    if (!entry || g_broken) return false;
    for (Sound& s : g_sounds) for (u32 e : s.entries) if (e == entry) {
        if (!TryAcquireSRWLockExclusive(&g_lock)) return false;
        bool ok = false;
        if (s.ready) {
            // Only the newest copy of a sound is heard: XAudio2 ramps the older one to silence, so long sounds do not pile up.
            Voice& me = s.voices[s.next++ % ARRAYSIZE(s.voices)]; IXAudio2SourceVoice* v = me.v; u64 now = GetTickCount64();
            for (Voice& o : s.voices) {
                if (&o != &me && o.state == 1) { o.v->SetVolume(0); o.state = 2; o.since = now; }
                else if (o.state && (&o == &me || now - o.since > 40)) { o.v->Stop(); o.v->FlushSourceBuffers(); o.v->SetVolume(s.volume); o.state = 0; }
            }
            XAUDIO2_BUFFER b = {}; b.Flags = XAUDIO2_END_OF_STREAM; b.AudioBytes = (UINT32)s.pcm.size(); b.pAudioData = s.pcm.data();
            ok = SUCCEEDED(v->SubmitSourceBuffer(&b)) && SUCCEEDED(v->Start()); me.state = ok;
        }
        ReleaseSRWLockExclusive(&g_lock);
        if (ok) { s.played++; return true; }
    }
    return false;
}
static std::atomic<u64> g_kept[64];                // menu sounds the mod left to the game, for the log: set << 32 | entry
static void keep(u64 k) {
    for (auto& x : g_kept) { u64 z = x.load(); if (z == k) return; if (!z && x.compare_exchange_strong(z, k)) return; if (z == k) return; }
}
static __declspec(noinline) void hPlay(u8* item) {
    if (playMine(*(u32*)(item + 8))) return;
    if (*(u64*)(item + 8)) keep(*(u64*)(item + 8));
    oPlay(item);
}
static __declspec(noinline) u64 hPause(void* entity, u32 sound, u32 set, u32 a, u8 b, float c) {
    if (playMine(sound)) return 0;
    return ((u64 (*)(void*, u32, u32, u32, u8, float))(g_base + kPlayFromSet))(entity, sound, set, a, b, c);
}

// ---------------------------------------------------------------- loading (worker thread)
static bool decode(const wchar_t* file, std::vector<u8>& pcm, std::vector<u8>& fmt) {
    IMFSourceReader* r = nullptr; IMFMediaType *want = nullptr, *got = nullptr; bool ok = false;
    const DWORD A = (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM;
    if (SUCCEEDED(MFCreateSourceReaderFromURL(file, nullptr, &r)) && SUCCEEDED(MFCreateMediaType(&want))) {
        want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio); want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
        WAVEFORMATEX* w = nullptr; UINT32 n = 0;
        if (SUCCEEDED(r->SetCurrentMediaType(A, nullptr, want)) && SUCCEEDED(r->GetCurrentMediaType(A, &got)) && SUCCEEDED(MFCreateWaveFormatExFromMFMediaType(got, &w, &n))) {
            fmt.assign((u8*)w, (u8*)w + n); const size_t cap = (size_t)w->nAvgBytesPerSec * 10; const u32 align = w->nBlockAlign;
            for (;;) {
                DWORD fl = 0; IMFSample* s = nullptr;
                if (FAILED(r->ReadSample(A, 0, nullptr, &fl, nullptr, &s))) break;
                if (s) {
                    IMFMediaBuffer* b = nullptr; BYTE* p; DWORD len;
                    if (SUCCEEDED(s->ConvertToContiguousBuffer(&b))) { if (SUCCEEDED(b->Lock(&p, nullptr, &len))) { pcm.insert(pcm.end(), p, p + len); b->Unlock(); } b->Release(); }
                    s->Release();
                }
                if ((fl & MF_SOURCE_READERF_ENDOFSTREAM) || pcm.size() >= cap) { ok = !pcm.empty(); break; }
            }
            if (pcm.size() > cap) pcm.resize(cap);
            pcm.resize(pcm.size() / align * align);
            CoTaskMemFree(w);
        }
    }
    if (got) got->Release(); if (want) want->Release(); if (r) r->Release();
    return ok && !pcm.empty();
}
static void drop(Sound& s) { s.ready = false; for (Voice& v : s.voices) if (v.v) { v.v->DestroyVoice(); v.v = nullptr; v.state = 0; } }

static bool newest(const char* name, wchar_t* out, FILETIME* t) {      // <name>.wav first, then other formats
    for (const wchar_t* x : {L"wav", L"mp3", L"flac", L"m4a", L"wma"}) {
        swprintf_s(out, MAX_PATH, L"%s\\%S.%s", g_dir, name, x);
        WIN32_FILE_ATTRIBUTE_DATA a; if (GetFileAttributesExW(out, GetFileExInfoStandard, &a) && !(a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) { *t = a.ftLastWriteTime; return true; }
    }
    out[0] = 0; *t = {}; return false;
}
static float volumeOf(const char* name) {
    wchar_t ini[MAX_PATH], key[32], val[32]; swprintf_s(ini, L"%s\\menu-sounds.ini", g_dir); swprintf_s(key, L"%S", name);
    GetPrivateProfileStringW(L"volume", key, L"100", val, 32, ini);
    return (float)std::clamp(_wtof(val), 0.0, 200.0) / 100.f;
}
static void refresh(bool force) {
    for (Sound& s : g_sounds) {
        wchar_t f[MAX_PATH]; FILETIME t; bool have = newest(s.name, f, &t); float vol = volumeOf(s.name);
        bool changed = force || wcscmp(f, s.file) || CompareFileTime(&t, &s.stamp);
        if (!changed) {
            if (vol != s.volume) { s.volume = vol; AcquireSRWLockExclusive(&g_lock); for (Voice& v : s.voices) if (v.v && v.state != 2) v.v->SetVolume(vol); ReleaseSRWLockExclusive(&g_lock); }
            continue;
        }
        std::vector<u8> pcm, fmt;
        if (have) {
            HANDLE h = CreateFileW(f, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h == INVALID_HANDLE_VALUE) continue;                     // still being copied; next round
            CloseHandle(h);
        }
        bool ok = have && decode(f, pcm, fmt);
        AcquireSRWLockExclusive(&g_lock);
        drop(s); s.pcm.swap(pcm); s.fmt.swap(fmt); s.volume = vol;
        if (ok) {
            for (Voice& v : s.voices) if (FAILED(g_xa->CreateSourceVoice(&v.v, (WAVEFORMATEX*)s.fmt.data()))) { v.v = nullptr; ok = false; break; } else v.v->SetVolume(vol);
            if (ok) s.ready = true; else drop(s);
        }
        ReleaseSRWLockExclusive(&g_lock);
        bool first = !s.file[0] && !have; wcscpy_s(s.file, f); s.stamp = t;
        if (ok) { WAVEFORMATEX* w = (WAVEFORMATEX*)s.fmt.data(); say("%s: loaded %ls (%.0f ms, %lu Hz, %u ch, volume %.0f%%)", s.name, wcsrchr(f, L'\\') + 1, 1000.0 * s.pcm.size() / w->nAvgBytesPerSec, w->nSamplesPerSec, w->nChannels, vol * 100); }
        else if (have) say("%s: cannot read %ls; the game's own sound stays", s.name, wcsrchr(f, L'\\') + 1);
        else if (!first || force) say("%s: no file; %s", s.name, strncmp(s.name, "waypoint", 8) ? "the game's own sound stays" : "click is used");
    }
}
static bool engine() {
    AcquireSRWLockExclusive(&g_lock);
    for (Sound& s : g_sounds) drop(s);
    if (g_master) { g_master->DestroyVoice(); g_master = nullptr; }
    if (g_xa) { g_xa->Release(); g_xa = nullptr; }
    HRESULT hr = XAudio2Create(&g_xa);
    if (SUCCEEDED(hr)) { g_xa->RegisterForCallbacks(&g_watch); hr = g_xa->CreateMasteringVoice(&g_master, XAUDIO2_DEFAULT_CHANNELS, XAUDIO2_DEFAULT_SAMPLERATE, 0, nullptr, nullptr, AudioCategory_GameEffects); }
    ReleaseSRWLockExclusive(&g_lock);
    g_broken = FAILED(hr);
    return !g_broken;
}

// ---------------------------------------------------------------- finding and patching the game
static bool isGame(u8* b) {
    __try {
        IMAGE_DOS_HEADER* d = (IMAGE_DOS_HEADER*)b; if (d->e_magic != IMAGE_DOS_SIGNATURE) return false;
        IMAGE_NT_HEADERS* n = (IMAGE_NT_HEADERS*)(b + d->e_lfanew);
        return n->Signature == IMAGE_NT_SIGNATURE && n->FileHeader.TimeDateStamp == kStamp && n->OptionalHeader.SizeOfImage == kImageSize
            && *(u32*)(b + 0x5213FD2) == 0xFF00C748;     // a mapped image, not a copy of the file
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool find() {
    MEMORY_BASIC_INFORMATION m; u8* p = nullptr;
    while (VirtualQuery(p, &m, sizeof m)) {
        if (m.State == MEM_COMMIT && m.BaseAddress == m.AllocationBase && !(m.Protect & (PAGE_GUARD | PAGE_NOACCESS)) && isGame((u8*)m.BaseAddress)) { g_base = (u8*)m.BaseAddress; return true; }
        u8* q = (u8*)m.BaseAddress + m.RegionSize; if (q <= p) break; p = q;
    }
    return false;
}
static void jump(u8* at, const void* to) { at[0] = 0xFF; at[1] = 0x25; memset(at + 2, 0, 4); memcpy(at + 6, &to, 8); }
static bool hook() {
    static const u8 want[] = {0x56, 0x48, 0x83, 0xEC, 0x30};              // push rsi; sub rsp,30h
    u8* t = g_base + kPlay;
    if (memcmp(t, want, 5) || t[0x2F] != 0xE8 || *(int*)(t + 0x30) != (int)(0x1D28D60 - (kPlay + 0x34))) { say("the menu sound function is not as expected; nothing changed"); return false; }
    u8* pool = nullptr;
    for (u64 d = 0x10000; d < 0x70000000ull && !pool; d += 0x10000) {
        pool = (u8*)VirtualAlloc(g_base + kImageSize + d, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (!pool && (u64)g_base > d + 0x10000) pool = (u8*)VirtualAlloc(g_base - d - 0x10000, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    }
    if (!pool) { say("no room near the game for the hook; nothing changed"); return false; }
    memcpy(pool, t, 5); jump(pool + 5, t + 5); jump(pool + 32, (void*)hPlay); oPlay = (void (*)(u8*))pool;
    long long rel = (pool + 32) - (t + 5); if (rel > 0x7fffffffLL || rel < -0x80000000LL) return false;
    u8 patch[8]; memcpy(patch, t, 8); patch[0] = 0xE9; int r = (int)rel; memcpy(patch + 1, &r, 4);
    DWORD old, x; if (!VirtualProtect(t, 8, PAGE_EXECUTE_READWRITE, &old)) { say("cannot change the game's code page (%lu)", GetLastError()); return false; }
    LONG64 v; memcpy(&v, patch, 8); InterlockedExchange64((volatile LONG64*)t, v);
    VirtualProtect(t, 8, old, &x); FlushInstructionCache(GetCurrentProcess(), t, 8);
    say("ready: menu sounds go through the mod");

    static const u8 pick[] = {0xB8,0xC8,0xDD,0x8C,0x9D, 0xBA,0x70,0xA3,0x05,0x25};     // mov eax,PAUSE; mov edx,RESUME
    u8* c = g_base + kPauseCall; int was, now;
    memcpy(&was, c + 1, 4); jump(pool + 64, (void*)hPause); rel = (pool + 64) - (c + 5); now = (int)rel;
    if (memcmp(c - 0x20, pick, sizeof pick) || *c != 0xE8 || was != (int)(kPlayFromSet - (kPauseCall + 5)) || rel != now) { say("open / close: the game's code is not as expected; those two stay as they are"); return true; }
    if (!VirtualProtect(c, 5, PAGE_EXECUTE_READWRITE, &old)) { say("open / close: cannot change the code page (%lu)", GetLastError()); return true; }
    memcpy(c + 1, &now, 4);                                               // runs only when the pause menu opens or closes
    VirtualProtect(c, 5, old, &x); FlushInstructionCache(GetCurrentProcess(), c, 5);
    say("ready: pause menu open and close too");
    return true;
}
static DWORD WINAPI worker(void*) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) { say("Media Foundation is missing; nothing changed"); return 0; }
    if (!engine()) say("no sound output yet; will keep trying");
    if (!g_broken) refresh(true);
    for (int i = 0; !find() && i < 1200; i++) Sleep(100);
    if (!g_base) { say("game build 1.0.2.1 not found; nothing changed"); return 0; }
    if (!hook()) return 0;
    for (u32 i = 1;; i++) {
        Sleep(500);
        if (g_broken) { if (i % 4 == 0 && engine()) { say("sound output restarted"); refresh(true); } continue; }
        refresh(false);
        for (Sound& s : g_sounds) if (!s.told && s.played) { s.told = true; say("%s: first one played", s.name); }
        static u32 shown; while (shown < ARRAYSIZE(g_kept) && g_kept[shown]) { u64 k = g_kept[shown++]; say("left to the game: sound %08X of set %08X", (u32)k, (u32)(k >> 32)); }
    }
}
BOOL WINAPI DllMain(HINSTANCE self, DWORD why, void*) {
    if (why != DLL_PROCESS_ATTACH) return TRUE;
    DisableThreadLibraryCalls(self);
    GetModuleFileNameW(self, g_dir, MAX_PATH);                            // <emulator>\plugins\MenuSounds.asi -> <emulator>\menu-sounds
    for (int i = 0; i < 2; i++) if (wchar_t* s = wcsrchr(g_dir, L'\\')) *s = 0;
    wcscat_s(g_dir, L"\\menu-sounds"); CreateDirectoryW(g_dir, nullptr);
    wchar_t p[MAX_PATH]; swprintf_s(p, L"%s\\menu-sounds.log", g_dir); DeleteFileW(p);
    HMODULE pin; GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)&DllMain, &pin);
    CloseHandle(CreateThread(nullptr, 0, worker, nullptr, 0, nullptr));
    return TRUE;
}
