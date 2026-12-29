// Stand-in for f4se_1_11_240.dll's serialization interface (F4SE 0.7.9, the same layout as 0.6.23), for the test harness.
// Build as f4se_1_11_240_fake.dll next to MediumMasters_test.dll.
#include <windows.h>
#include <cstdint>
#include <cstring>

struct Ser {
    typedef void (*Callback)(const Ser*);
    uint32_t version;
    void (*SetUniqueID)(uint32_t, uint32_t);
    void (*SetRevertCallback)(uint32_t, Callback);
    void (*SetSaveCallback)(uint32_t, Callback);
    void (*SetLoadCallback)(uint32_t, Callback);
    void (*SetFormDeleteCallback)(uint32_t, void (*)(uint64_t));
    bool (*WriteRecord)(uint32_t, uint32_t, const void*, uint32_t);
    bool (*OpenRecord)(uint32_t, uint32_t);
    bool (*WriteRecordData)(const void*, uint32_t);
    bool (*GetNextRecordInfo)(uint32_t*, uint32_t*, uint32_t*);
    uint32_t (*ReadRecordData)(void*, uint32_t);
    bool (*ResolveHandle)(uint64_t, uint64_t*);
    bool (*ResolveFormId)(uint32_t, uint32_t*);
};
struct Iface {
    uint32_t f4seVersion, runtimeVersion, editorVersion, isEditor;
    void* (*QueryInterface)(uint32_t);
    uint32_t (*GetPluginHandle)();
    uint32_t (*GetReleaseIndex)();
};

struct State {
    uint32_t uidPlugin, uid, savePlugin, wrong, type, version, length;
    char data[4096];
};
static State g;
static Ser::Callback g_save;
static void Wrong() { g.wrong++; }

static Ser g_ser = {
    1,
    [](uint32_t p, uint32_t uid) { g.uidPlugin = p; g.uid = uid; },
    [](uint32_t, Ser::Callback) { Wrong(); },
    [](uint32_t p, Ser::Callback cb) { g.savePlugin = p; g_save = cb; },
    [](uint32_t, Ser::Callback) { Wrong(); },
    [](uint32_t, void (*)(uint64_t)) { Wrong(); },
    [](uint32_t t, uint32_t v, const void* b, uint32_t n) {
        g.type = t; g.version = v; g.length = n;
        if (n < sizeof(g.data)) memcpy(g.data, b, n);
        return true;
    },
    [](uint32_t, uint32_t) { Wrong(); return false; },
    [](const void*, uint32_t) { Wrong(); return false; },
    [](uint32_t*, uint32_t*, uint32_t*) { Wrong(); return false; },
    [](void*, uint32_t) -> uint32_t { Wrong(); return 0; },
    [](uint64_t h, uint64_t* o) { *o = h ^ 0x1000000000000ULL; return true; },   // recognisable results
    [](uint32_t f, uint32_t* o) { *o = f ^ 0x00100000; return true; },
};
static Iface g_iface = {0x00070090, 0x010B0F00, 0, 0, [](uint32_t id) -> void* { return id == 4 ? &g_ser : nullptr; },
                        []() -> uint32_t { return 5; }, []() -> uint32_t { return 0; }};

extern "C" {
__declspec(dllexport) void* Fake_Interface() { return &g_iface; }
__declspec(dllexport) Ser* Fake_Serialization() { return &g_ser; }
__declspec(dllexport) State* Fake_State() { return &g; }
__declspec(dllexport) bool Fake_Save() { if (!g_save) return false; g_save(&g_ser); return true; }
}
