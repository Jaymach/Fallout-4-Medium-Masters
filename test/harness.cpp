// Test harness (runs under Wine): maps Fallout4.exe (decrypted 1.10.163) at its preferred base, lets the
// MediumMasters test build patch it, dumps the patched sites, then runs the patched game functions that need no
// game state with fake plugins.
#include <windows.h>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <set>
#include <vector>
#include <string>

typedef bool (*TestPatch_t)(uintptr_t, const char*);
typedef bool (*TestResolve_t)(uint32_t, uint32_t*);
typedef uint8_t (*TestCIForIDs_t)(void*);
typedef bool (*TestIsSmall_t)(void*);
typedef int (*TestCheck_t)();
typedef void (*TestSetSaveNames_t)(const char* const*, uint32_t);

// Stand-ins for the game's visibility functions (test 16): they record their last call
struct VisCalls { uint32_t mapId; void* mapObj; void* dynData; void* dynObj; uint32_t cbId; void* cbObj; void* cbCell; };
static VisCalls g_vis;
static void FakeUpdateMap(uint32_t id, void* obj) { g_vis.mapId = id; g_vis.mapObj = obj; }
static void FakeRegisterDynamic(void* data, void* obj) { g_vis.dynData = data; g_vis.dynObj = obj; }
static void FakeCallbackForID(uint32_t id, void* const* cb) { g_vis.cbId = id; g_vis.cbCell = cb[1]; }
static void FakeCallbackForObj(void* obj, void* const* cb) { g_vis.cbObj = obj; g_vis.cbCell = cb[1]; }

// Stand-ins for the calls of TESObjectREFR::RegisterWithPrecomputedVisibility (test 16b)
static struct { bool isStatic, door; uint32_t doorId; int doorCalls; void* node; void* player; } g_reg;
static bool FakeUsesStatic(void*, void*) { return g_reg.isStatic; }
static bool FakeCellLoaded(void*, void*, bool) { return true; }
static void* FakeExtraByType(void*, uint8_t type) { return type == 0x6d && g_reg.door ? (void*)1 : nullptr; }
static void FakeSetDoorOpen(uint32_t id, bool open) { g_reg.doorId = id; g_reg.doorCalls += open ? 100 : 1; }
static bool FakeIsMarker(void*) { return false; }
static void* FakeRef3D(void*) { return g_reg.node; }
static void* FakePlayer3D(void*, bool) { return g_reg.player; }

static const uintptr_t kBase = 0x140000000ULL;
static uintptr_t g_base = kBase;                                                  // where the image is mapped (argv[5])
static inline uintptr_t A(uint64_t va) { return g_base + (uintptr_t)(va - kBase); }
// Stand-ins for the .cdx B-tree and the array GetRefrKeys fills: two entries for one key, then the end
static struct { uint32_t count, added, stored; } g_cdx;
static bool FakeCdxSeek(void*, void*, const uint64_t*) { return true; }
static bool FakeCdxNext(void*, void*, uint64_t* entry) {
    if (g_cdx.count == 2) return false;
    entry[0] = (0x1234567800ULL & ~0x79ULL) | 6;
    entry[1] = ((uint64_t)g_cdx.stored << 32) | (0xAA000001 + g_cdx.count++);
    return true;
}
static uint32_t FakeArrayAdd(void*, void*, uint32_t, uint32_t) { return g_cdx.added++; }
struct FakeFile { uint8_t b[0x400]; };
// Stand-ins for the save buffer, string array and file functions (test 7)
static std::string g_list;
static std::vector<uint8_t> g_buffer;
static int64_t g_attached;
struct FakeBuf { uint64_t vt; uint8_t* data; uint32_t cap, size; };
static void FakeBufCtor(FakeBuf* b) { b->data = g_buffer.data(); b->cap = (uint32_t)g_buffer.size(); b->size = 0; }
static void FakeBufString(FakeBuf*, const char* s, uint32_t) { g_list += std::string(s) + "|"; }
static void FakeBufFlush(FakeBuf*, void*) {}
static void FakeBufDtor(FakeBuf*) {}
struct FakeFileArray { char** data; uint32_t cap, pad, size; };
static void FakeArrayNames(FakeFileArray* a, void*) { for (uint32_t i = 0; i < a->size; i++) g_list += std::string(a->data[i] + 0x70) + "|"; }
static int FakeForEach(void*, void*) { return 1; }
static bool FakeOpen(char* f, uint32_t, bool) { g_list += std::string(f + 0x70) + "|"; return true; }
static void FakeClose(char* f) { g_list += std::string(f + 0x70) + "|"; }
// A save's plugin list, as SavePluginList writes it and LoadPluginList reads it back
static std::string g_saved;
static size_t g_readAt;
static std::vector<FakeFile*> g_all;                  // the list of all plugins
static void SaveBufString(FakeBuf* b, const char* s, uint32_t) {
    uint16_t n = (uint16_t)strlen(s);
    memcpy(b->data + b->size, &n, 2); memcpy(b->data + b->size + 2, s, n); b->size += 2 + n;
}
static void SaveBufFlush(FakeBuf* b, void*) { g_saved.assign((const char*)b->data, b->size); }
static uint8_t ReaderVersion(void*) { return 0x44; }
static void* g_readerVtable[2] = {nullptr, (void*)&ReaderVersion};
static void ReaderCtor(void** r) { *r = g_readerVtable; g_readAt = 0; }
static void ReaderBytes(void*, void* to, uint32_t size, uint32_t) { memcpy(to, &g_saved[g_readAt], size); g_readAt += size; }
static void ReaderString(void*, char* to) {
    uint16_t n; memcpy(&n, &g_saved[g_readAt], 2); g_readAt += 2;
    memcpy(to, &g_saved[g_readAt], n); to[n] = 0; g_readAt += n;
}
static FakeFile* FindListed(void*, const char* name) {
    for (FakeFile* f : g_all) if (_stricmp((char*)f->b + 0x70, name) == 0) return f;
    return nullptr;
}
struct Coll;
static Coll* g_loading;
static void* g_storage[2];
static void ReaderOpen(void*, void*);
static void* FakeSelf(void* p) { return p; }
static int64_t FakeNothing() { return 0; }
static bool FakeTrue() { return true; }
static std::string g_cdxFiles;
static void FakeCdxFile(const char* name, uint32_t index) { char s[80]; snprintf(s, sizeof(s), "%s=%X|", name, index); g_cdxFiles += s; }
static FakeFile* g_named;
static const char* FakeString(void*) { return "name"; }
static FakeFile* FakeGetListFile(void*, const char*) { return g_named; }
static uint64_t FakeFormByID(uint32_t id) { return id; }
static void FakeAttach(void*, void*, uint32_t index) { g_attached = index & 0xFF; }

static int g_fail = 0;
static void Check(const char* what, uint64_t got, uint64_t want) {
    bool ok = got == want;
    if (!ok) g_fail++;
    printf("%s %-58s got %08llX want %08llX\n", ok ? "PASS" : "FAIL", what, (unsigned long long)got, (unsigned long long)want);
}

static FakeFile* MakeFile(const char* name, uint32_t flags, uint8_t compileIndex, uint16_t smallIndex) {
    FakeFile* f = (FakeFile*)calloc(1, sizeof(FakeFile));
    strcpy((char*)f->b + 0x70, name);
    *(uint32_t*)(f->b + 0x334) = flags;
    f->b[0x370] = compileIndex;
    *(uint16_t*)(f->b + 0x372) = smallIndex;
    return f;
}

struct Coll {
    void** files; uint32_t fcap, p0, fsize, p1;
    void** small; uint32_t scap, p2, ssize, p3;
};
// LoadPluginList opens the save's list and then empties the arrays that aren't null: give them their storage right after
static void ReaderOpen(void*, void*) {
    g_loading->files = (void**)g_storage[0]; g_loading->fcap = 256;
    g_loading->small = (void**)g_storage[1]; g_loading->scap = 256;
}

// ---- ESLTerrainFix 1.2, as it patches the game (stub bytes copied from its source), for the "esl" mode
static bool g_eslScope = false;
static bool EslLabel(const uint8_t* form, uint32_t label) {   // its FormMatchesGroupLabel
    uint32_t id = *(const uint32_t*)(form + 0x14);
    if ((id >> 24) == 0xFE && g_eslScope) return (label & 0xFFFFFF) == (id & 0xFFF);
    return ((id ^ label) & 0xFFFFFF) == 0;
}
// Its first release, 1.0.0, replaced only this check, for the whole game ("esl100" mode)
static bool Esl100Label(const uint8_t* form, uint32_t label) {
    uint32_t id = *(const uint32_t*)(form + 0x14);
    if ((id >> 24) == 0xFE) return (label & 0xFFFFFF) == (id & 0xFFF);
    return ((id ^ label) & 0xFFFFFF) == 0;
}
static bool EslSeek(void*, void*) { return false; }
static bool EslWorld(void*, int32_t, int32_t, void**, uint32_t*) { return false; }
static const uint8_t kEslEbp[] = {0x50,0x89,0xE8,0xC1,0xE8,0x18,0x3D,0xFE,0,0,0,0x58,0x75,0x07,0x81,0xE5,0xFF,0x0F,0,0,0xC3,0x81,0xE5,0xFF,0xFF,0xFF,0,0xC3};
static const uint8_t kEslEcx[] = {0x50,0x89,0xC8,0xC1,0xE8,0x18,0x3D,0xFE,0,0,0,0x58,0x75,0x07,0x81,0xE1,0xFF,0x0F,0,0,0xC3,0x81,0xE1,0xFF,0xFF,0xFF,0,0xC3};
static const uint8_t kEslIdx[] = {0x0F,0xB6,0x81,0x70,0x03,0,0,0x3D,0xFE,0,0,0,0x75,0x0C,0x0F,0xB7,0x91,0x72,0x03,0,0,0xC1,0xE2,0x08,0x09,0xD0,0xC3};
static const uint8_t kEslKey[] = {0x51,0x4C,0x89,0xE9,0x48,0xC1,0xE9,0x08,0x81,0xE1,0xFF,0x0F,0,0,0x48,0xC1,0xE1,0x2C,0x49,0xC1,0xE5,0x38,0x49,0x09,0xCD,0x59,0x45,0x3B,0xE6,0xC3};
// 1.3 adds these two (and one in LAND::Attach3D, on code MediumMasters doesn't use): the door key, and the light slot kept in
// CDX::GetRefrKeys ("esl130" mode)
static const uint8_t kEslEdi[] = {0x50,0x89,0xF8,0xC1,0xE8,0x18,0x3D,0xFE,0,0,0,0x58,0x75,0x07,0x81,0xE7,0xFF,0x0F,0,0,0xC3,0x81,0xE7,0xFF,0xFF,0xFF,0,0xC3};
static const uint8_t kEslOwner[] = {0x4C,0x89,0x7C,0x24,0x48,0x89,0xCA,0xC1,0xEA,0x18,0x81,0xFA,0xFE,0,0,0,0x75,0x0E,0x8B,0x96,0x34,0x01,0,0,0x81,0xE2,0,0xF0,0xFF,0,0x09,0xD1,0xC3};
static uint8_t* g_eslStubs = nullptr;
// The previs door set hashes its key with this: note the key
static uint32_t g_extCount[2], g_extCalls = 0, g_extGood = 0;
static FakeFile* g_extFirst = nullptr;
// The records FindReferenceInFile reads: the cell's group, then two references with these IDs, as ReadFormHeader leaves them
static uint32_t g_readIDs[2], g_read = 0;
static bool FakeNextForm(uint8_t* file, uint8_t) {
    if (g_read > 2) return false;
    memcpy(file + 0x29c, g_read ? "REFR" : "GRUP", 4);
    *(uint32_t*)(file + 0x2a0) = g_read ? 0x20 : 0x18 + 2 * 0x38;   // size; a group's includes its own header
    if (g_read) *(uint32_t*)(file + 0x2a8) = g_readIDs[g_read - 1];
    g_read++;
    return true;
}
// Finds the cell only when it is given the medium list, as the game's function would
static void* FakeExtCell(uint8_t* dh, const char* name, int32_t* x, int32_t* y) {
    if (g_extCalls < 2) g_extCount[g_extCalls] = *(uint32_t*)(dh + 0xfd0);
    if (++g_extCalls < 2) return nullptr;
    g_extFirst = (*(FakeFile***)(dh + 0xfc0))[0];
    g_extGood = strcmp(name, "MMCell") == 0 && g_extFirst;
    *x = 5; *y = -7;
    return (void*)0x1234;
}
static uint32_t g_doorKey = 0;
static void FakeDoorHash(uint32_t* out, uint32_t key, uint32_t) { g_doorKey = key; *out = 0; }
static void AbsJmpAt(uint8_t* p, const void* to) { uint8_t j[6] = {0xFF,0x25,0,0,0,0}; memcpy(p, j, 6); uint64_t t = (uint64_t)to; memcpy(p + 6, &t, 8); }
static void CallAt(uint64_t va, const void* to, int len) {
    uint8_t* p = (uint8_t*)A(va); p[0] = 0xE8;
    int32_t d = (int32_t)((intptr_t)to - (intptr_t)(p + 5)); memcpy(p + 1, &d, 4);
    for (int i = 5; i < len; i++) p[i] = 0x90;
}
static bool ApplyEslTerrainFix(uintptr_t imageEnd, bool v130) {
    for (uintptr_t a = (imageEnd + 0xFFFF) & ~(uintptr_t)0xFFFF; a < imageEnd + 0x10000000; a += 0x10000)
        if ((g_eslStubs = (uint8_t*)VirtualAlloc((void*)a, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE))) break;
    if (!g_eslStubs) return false;
    AbsJmpAt(g_eslStubs, (void*)&EslSeek);
    AbsJmpAt(g_eslStubs + 16, (void*)&EslWorld);
    memcpy(g_eslStubs + 0x40, kEslEbp, sizeof(kEslEbp));
    memcpy(g_eslStubs + 0x80, kEslEcx, sizeof(kEslEcx));
    memcpy(g_eslStubs + 0xC0, kEslIdx, sizeof(kEslIdx));
    memcpy(g_eslStubs + 0x100, kEslKey, sizeof(kEslKey));
    AbsJmpAt((uint8_t*)A(0x1401547e0), (void*)&EslLabel);
    CallAt(0x1403a0a8f, g_eslStubs, 5);
    CallAt(0x1403a0b3f, g_eslStubs + 16, 5);
    CallAt(0x14036a26c, g_eslStubs + 0x40, 6);
    for (uint64_t va : {0x1403be4dbULL, 0x1403be585ULL, 0x1403be645ULL}) CallAt(va, g_eslStubs + 0x80, 6);
    for (uint64_t va : {0x140116e8eULL, 0x140116f3bULL}) CallAt(va, g_eslStubs + 0xC0, 5);
    for (uint64_t va : {0x140116e97ULL, 0x140116f44ULL}) memcpy((void*)A(va), "\x89\xC2\x90", 3);
    CallAt(0x14036e0e0, g_eslStubs + 0x100, 7);
    if (v130) {
        memcpy(g_eslStubs + 0x140, kEslOwner, sizeof(kEslOwner));
        memcpy(g_eslStubs + 0x180, kEslEdi, sizeof(kEslEdi));
        CallAt(0x14035df4b, g_eslStubs + 0x140, 5);
        CallAt(0x1427b0337, g_eslStubs + 0x180, 6);
    }
    return true;
}

// Native thunks to run a patch-site stub: ecx in -> ecx out; and r13 in -> r13 out (r12 = 5, r14 = 9, CF returned)
static uint8_t* g_thunks = nullptr;
typedef uint32_t (*EcxThunk_t)(uint32_t value, void* stub);
typedef uint64_t (*KeyThunk_t)(uint64_t r13, void* stub, uint32_t* cfOut);
static void MakeThunks() {
    g_thunks = (uint8_t*)VirtualAlloc(nullptr, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    // ecx thunk: rcx = value, rdx = stub
    static const uint8_t e[] = {0x48,0x83,0xEC,0x28, 0xFF,0xD2, 0x89,0xC8, 0x48,0x83,0xC4,0x28, 0xC3};
    memcpy(g_thunks, e, sizeof(e));
    // key thunk: rcx = r13 value, rdx = stub, r8 = &cf
    static const uint8_t k[] = {
        0x41,0x54, 0x41,0x55, 0x41,0x56, 0x41,0x50,         // push r12; push r13; push r14; push r8
        0x48,0x83,0xEC,0x20,                                // sub rsp, 20h
        0x49,0x89,0xCD,                                     // mov r13, rcx
        0x41,0xBC,0x05,0,0,0, 0x41,0xBE,0x09,0,0,0,         // mov r12d, 5; mov r14d, 9
        0xFF,0xD2,                                          // call rdx
        0x0F,0x92,0xC1,                                     // setc cl
        0x4C,0x89,0xE8,                                     // mov rax, r13
        0x48,0x83,0xC4,0x20,                                // add rsp, 20h
        0x41,0x58,                                          // pop r8
        0x0F,0xB6,0xC9, 0x41,0x89,0x08,                     // movzx ecx, cl; mov [r8], ecx
        0x41,0x5E, 0x41,0x5D, 0x41,0x5C,                    // pop r14; pop r13; pop r12
        0xC3};
    memcpy(g_thunks + 0x40, k, sizeof(k));
}
static void* CallTarget(uint64_t va) { uintptr_t p = A(va); int32_t d; memcpy(&d, (void*)(p + 1), 4); return (void*)(p + 5 + d); }

// Forms by ID, for the script lookups: the "form" is its ID
static std::set<uint32_t> g_scriptForms;
static void* FakeScriptForm(uint32_t id) { return g_scriptForms.count(id) ? (void*)(uintptr_t)id : nullptr; }

int main(int argc, char** argv) {
    if (argc < 4) { printf("usage: harness Fallout4.exe MediumMasters.dll out_dir\n"); return 2; }
    FILE* f = fopen(argv[1], "rb");
    if (!f) { printf("cannot open %s\n", argv[1]); return 2; }
    std::vector<uint8_t> file;
    fseek(f, 0, SEEK_END); file.resize(ftell(f)); fseek(f, 0, SEEK_SET);
    fread(file.data(), 1, file.size(), f); fclose(f);
    IMAGE_DOS_HEADER* dos = (IMAGE_DOS_HEADER*)file.data();
    IMAGE_NT_HEADERS64* nt = (IMAGE_NT_HEADERS64*)(file.data() + dos->e_lfanew);
    size_t imageSize = nt->OptionalHeader.SizeOfImage;
    if (argc > 5) g_base = (uintptr_t)strtoull(argv[5], nullptr, 16);
    uint8_t* img = (uint8_t*)VirtualAlloc((void*)g_base, imageSize, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (img != (uint8_t*)g_base) { printf("could not map at %p (%p)\n", (void*)g_base, img); return 2; }
    memcpy(img, file.data(), nt->OptionalHeader.SizeOfHeaders);
    IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        size_t n = sec[i].SizeOfRawData < sec[i].Misc.VirtualSize ? sec[i].SizeOfRawData : sec[i].Misc.VirtualSize;
        memcpy(img + sec[i].VirtualAddress, file.data() + sec[i].PointerToRawData, n);
    }
    // Another base address, as Windows gives the game: apply the relocations
    if (g_base != kBase) {
        IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
        size_t n = 0;
        for (uint32_t at = 0; at < dir.Size;) {
            IMAGE_BASE_RELOCATION* b = (IMAGE_BASE_RELOCATION*)(img + dir.VirtualAddress + at);
            if (!b->SizeOfBlock) break;
            uint16_t* e = (uint16_t*)(b + 1);
            for (size_t i = 0; i < (b->SizeOfBlock - sizeof(*b)) / 2; i++)
                if (e[i] >> 12 == IMAGE_REL_BASED_DIR64) { *(uint64_t*)(img + b->VirtualAddress + (e[i] & 0xFFF)) += g_base - kBase; n++; }
            at += b->SizeOfBlock;
        }
        printf("relocated: %zu addresses\n", n);
    }
    printf("mapped %s (%zu bytes) at %p\n", argv[1], imageSize, img);
    const bool esl130 = argc > 4 && strcmp(argv[4], "esl130") == 0;
    const bool esl = esl130 || (argc > 4 && strcmp(argv[4], "esl") == 0);
    const bool esl100 = argc > 4 && strcmp(argv[4], "esl100") == 0;
    const bool geomClash = argc > 4 && strcmp(argv[4], "geomclash") == 0;
    const bool visClash = argc > 4 && strcmp(argv[4], "visclash") == 0;
    const bool landClash = argc > 4 && strcmp(argv[4], "landclash") == 0;
    const bool achievements = argc > 4 && strcmp(argv[4], "achievements") == 0;
    if (achievements) {   // as Buffout 4 and Addictol do it: xor rax,rax; ret; int3 over the rest of the function
        memset((void*)A(0x140117d00), 0xCC, 0x73);
        memcpy((void*)A(0x140117d00), "\x48\x31\xC0\xC3", 4);
        printf("mode: an achievements patch replaced CheckModsLoaded first\n");
    }
    if (landClash) { *(uint8_t*)A(0x1403a1a59) = 0x90; printf("mode: another plugin changed the terrain callback site first\n"); }
    if (visClash) { *(uint8_t*)A(0x140405a9d) = 0x90; printf("mode: another plugin changed one previs map site first\n"); }
    if (geomClash) { *(uint8_t*)A(0x1405b900d) = 0x01; printf("mode: another plugin changed the FaceGeom site first\n"); }
    if (esl) {
        if (!ApplyEslTerrainFix(g_base + imageSize, esl130)) { printf("cannot place ESLTerrainFix stubs\n"); return 2; }
        printf("mode: ESLTerrainFix 1.%d patched first\n", esl130 ? 3 : 2);
    } else if (esl100) {
        AbsJmpAt((uint8_t*)A(0x1401547e0), (void*)&Esl100Label);
        printf("mode: ESLTerrainFix 1.0.0 patched first\n");
    } else printf("mode: MediumMasters alone\n");
    MakeThunks();

    HMODULE dll = LoadLibraryA(argv[2]);
    if (!dll) { printf("cannot load %s (%lu)\n", argv[2], GetLastError()); return 2; }
    TestPatch_t patch = (TestPatch_t)GetProcAddress(dll, "MM_TestPatch");
    TestResolve_t resolve = (TestResolve_t)GetProcAddress(dll, "MM_TestResolve");
    TestCIForIDs_t ciForIDs = (TestCIForIDs_t)GetProcAddress(dll, "MM_TestCompileIndexForIDs");
    TestIsSmall_t isSmall = (TestIsSmall_t)GetProcAddress(dll, "MM_TestIsSmallForCollection");
    TestCheck_t checkIntact = (TestCheck_t)GetProcAddress(dll, "MM_TestCheckIntact");
    TestSetSaveNames_t setSaveNames = (TestSetSaveNames_t)GetProcAddress(dll, "MM_TestSetSaveNames");
    std::string logPath = std::string(argv[3]) + "\\patch.log";
    if (!patch(g_base, logPath.c_str())) { printf("patching failed (see patch.log)\n"); return 1; }
    printf("patched\n");
    typedef uint8_t* (*TestCave_t)(size_t*);
    size_t caveUsed = 0;
    uint8_t* cave = ((TestCave_t)GetProcAddress(dll, "MM_TestCave"))(&caveUsed);
    std::string caveDump = std::string(argv[3]) + "\\cave.bin";
    FILE* c = fopen(caveDump.c_str(), "wb");
    fwrite(&cave, sizeof(cave), 1, c);
    fwrite(cave, 1, caveUsed, c);
    fclose(c);

    // Dump the patched image's .text for disassembly on the host
    std::string dump = std::string(argv[3]) + "\\patched_text.bin";
    FILE* o = fopen(dump.c_str(), "wb");
    fwrite(img + 0x1000, 1, 0x2c0b000, o); fclose(o);

    // Fake load order: full A in slot 03, light L at light position 0, medium M1 at 00, medium M2 at 01
    FakeFile* full = MakeFile("FullPlugin.esp", 0x0, 0x03, 0);
    FakeFile* light = MakeFile("LightPlugin.esp", 0x200, 0xFE, 0);
    FakeFile* m1 = MakeFile("MediumOne.esp", 0x400, 0xFF, 0);
    FakeFile* m2 = MakeFile("MediumTwo.esm", 0x401, 0xFF, 0);

    uint8_t* dh = (uint8_t*)calloc(1, 0x2000);
    *(uint8_t**)A(0x1458cf080) = dh;
    Coll* live = (Coll*)(dh + 0xfc0);
    void* files[4] = {nullptr, nullptr, nullptr, full};
    void* smalls[4] = {light};
    live->files = files; live->fsize = 4;
    live->small = smalls; live->ssize = 1;
    // The game's own TESDataHandler::AddCompiledFile puts the medium files in the medium list, not in its arrays
    typedef void (*AddCompiled_t)(void*, void*);
    AddCompiled_t addCompiled = (AddCompiled_t)A(0x1401158c0);
    typedef uint32_t (*Count_t)();
    Count_t mediumCount = (Count_t)GetProcAddress(dll, "MM_TestMediumCount");
    *(uint32_t*)(m1->b + 0x330) = 0x00000999;
    addCompiled(dh, m1); addCompiled(dh, m2); addCompiled(dh, m1); addCompiled(dh, light);
    Check("add: 2 mediums listed, each once", mediumCount(), 2);
    Check("add: the light array still has 1 file, the full one 4", live->ssize == 1 && live->fsize == 4, 1);
    // compileIndex << 24 | smallIndex << 12 | object ID, as other F4SE plugins put IDs together
    auto usual = [](FakeFile* f, uint32_t id) { return ((uint32_t)f->b[0x370] << 24) + ((uint32_t)*(uint16_t*)(f->b + 0x372) << 12) + id; };
    Check("add: index fields give MediumOne FD00F00D", usual(m1, 0xF00D), 0xFD00F00D);
    Check("add: index fields give MediumTwo FD01F00D", usual(m2, 0xF00D), 0xFD01F00D);
    Check("add: next object ID gets the index, as in SetCompileIndex", *(uint32_t*)(m1->b + 0x330), 0xFD000999);
    Check("add: LightPlugin keeps light index 0", light->b[0x370] == 0xFE && *(uint16_t*)(light->b + 0x372) == 0, 1);

    Check("add: both CompileFiles checks use the same code as AddCompiledFile's", CallTarget(0x140116dc0) == CallTarget(0x1401158d7) &&
          CallTarget(0x140116ee4) == CallTarget(0x1401158d7), 1);

    // 1. AdjustFormIDFileIndex (0x140131fa0)
    typedef void (*Adjust_t)(void*, uint32_t*);
    Adjust_t adjust = (Adjust_t)A(0x140131fa0);
    struct { const char* what; void* file; uint32_t in, want; } adj[] = {
        {"Adjust full 05001234 -> 03001234", full, 0x05001234, 0x03001234},
        {"Adjust light 01000ABC -> FE000ABC", light, 0x01000ABC, 0xFE000ABC},
        {"Adjust medium0 01008123 -> FD008123", m1, 0x01008123, 0xFD008123},
        {"Adjust medium1 0100F00D -> FD01F00D", m2, 0x0100F00D, 0xFD01F00D},
        {"Adjust medium1 own record 00000801 -> FD010801", m2, 0x00000801, 0xFD010801},
    };
    for (auto& t : adj) { uint32_t id = t.in; adjust(t.file, &id); Check(t.what, id, t.want); }

    // 1b. References that aren't loaded: the game's FindReferenceInFile, through its two calls, on record IDs that went
    // through AdjustFormIDFileIndex as in ReadFormHeader. Medium 01 on purpose: with 00, a lost index doesn't show
    {
        uint8_t saved[14];
        void* cellType = (void*)A(0x1436d6dc8);
        void* groupType = (void*)A(0x1436d6810);
        uint32_t savedCell = *(uint32_t*)cellType, savedGroup = *(uint32_t*)groupType;
        memcpy(cellType, "CELL", 4);
        memcpy(groupType, "GRUP", 4);
        memcpy(saved, (void*)A(0x140130f70), 14);
        AbsJmpAt((uint8_t*)A(0x140130f70), (void*)&FakeNextForm);
        for (uintptr_t va : {(uintptr_t)0x14018cc95, (uintptr_t)0x14018ccd4}) {
            auto find = (bool (*)(void*, uint32_t))CallTarget(va);
            auto finds = [&](FakeFile* f, uint32_t stored, uint32_t wanted) {
                FakeFile file = *f;
                memcpy(file.b + 0x29c, "CELL", 4);
                g_readIDs[0] = stored + 1; g_readIDs[1] = stored; g_read = 0;
                for (uint32_t& id : g_readIDs) adjust(f, &id);
                return (uint32_t)find(&file, wanted);
            };
            Check("unloaded ref: medium 01's 0100F00D is found as FD01F00D", finds(m2, 0x0100F00D, 0xFD01F00D), 1);
            Check("unloaded ref: medium 00's 01008123 is found as FD008123", finds(m1, 0x01008123, 0xFD008123), 1);
            Check("unloaded ref: full 05001234 is found as 03001234", finds(full, 0x05001234, 0x03001234), 1);
            Check("unloaded ref: light 01000ABC is found as FE000ABC", finds(light, 0x01000ABC, 0xFE000ABC), 1);
            Check("unloaded ref: FD01F00F isn't found where it isn't", finds(m2, 0x0100F00D, 0xFD01F00F), 0);
        }
        memcpy(cellType, &savedCell, 4);
        memcpy(groupType, &savedGroup, 4);
        memcpy((void*)A(0x140130f70), saved, 14);
    }

    // 2. Collection lookup (0x140128bb0) and GetCompiledFileForFormID (0x14011ae30)
    typedef void* (*Lookup_t)(void*, uint32_t);
    Lookup_t collLookup = (Lookup_t)A(0x140128bb0);
    Lookup_t compiledLookup = (Lookup_t)A(0x14011ae30);
    struct { const char* what; uint32_t id; void* want; } lk[] = {
        {"lookup FD008123 -> MediumOne", 0xFD008123, m1},
        {"lookup FD01F00D -> MediumTwo", 0xFD01F00D, m2},
        {"lookup FD050001 -> none", 0xFD050001, nullptr},
        {"lookup FE000ABC -> LightPlugin", 0xFE000ABC, light},
        {"lookup 03001234 -> FullPlugin", 0x03001234, full},
        {"lookup 09000001 -> none", 0x09000001, nullptr},
    };
    for (auto& t : lk) {
        char what[96];
        snprintf(what, sizeof(what), "collection %s", t.what);
        Check(what, (uintptr_t)collLookup(live, t.id), (uintptr_t)t.want);
        snprintf(what, sizeof(what), "compiled %s", t.what);
        Check(what, (uintptr_t)compiledLookup(dh, t.id), (uintptr_t)t.want);
    }

    // 3. Save conversion (0x140cde410): the save had light order [M2, L, M1]
    typedef uint32_t (*Convert_t)(void*, uint32_t);
    Convert_t convert = (Convert_t)A(0x140cde410);
    Coll save = {};
    void* saveFiles[4] = {nullptr, nullptr, nullptr, full};
    void* saveSmall[3] = {m2, light, m1};
    save.files = saveFiles; save.fsize = 4; save.small = saveSmall; save.ssize = 3;
    Check("save (no list) FD008123 = old medium0 MediumTwo -> FD018123", convert(&save, 0xFD008123), 0xFD018123);
    Check("save (no list) FD01F00D = old medium1 MediumOne -> FD00F00D", convert(&save, 0xFD01F00D), 0xFD00F00D);
    Check("save FE001ABC = old light 1 LightPlugin -> FE000ABC", convert(&save, 0xFE001ABC), 0xFE000ABC);
    Check("save 03001234 -> 03001234", convert(&save, 0x03001234), 0x03001234);
    const char* names[] = {"MediumTwo.esm", "MediumOne.esp", "RemovedPlugin.esp"};
    setSaveNames(names, 3);
    Check("save (list) FD008123 = MediumTwo -> FD018123", convert(&save, 0xFD008123), 0xFD018123);
    Check("save (list) FD01F00D = MediumOne -> FD00F00D", convert(&save, 0xFD01F00D), 0xFD00F00D);
    Check("save (list) FD020001 = removed plugin -> 0", convert(&save, 0xFD020001), 0);
    setSaveNames(nullptr, 0);
    // plugins that changed type since the save: m1 was light 2 and m2 was full 05 there; two mediums are full/light now
    Coll older = {};
    void* olderFiles[6] = {nullptr, nullptr, nullptr, full, nullptr, m2};
    void* olderSmall[3] = {nullptr, light, m1};
    older.files = olderFiles; older.fsize = 6; older.small = olderSmall; older.ssize = 3;
    Check("save: light FE002ABC, medium now -> FD000ABC", convert(&older, 0xFE002ABC), 0xFD000ABC);
    Check("save: full 05001234, medium now -> FD011234", convert(&older, 0x05001234), 0xFD011234);
    Check("save: full 05012345, medium now, ID above FFFF -> 0", convert(&older, 0x05012345), 0);
    Check("save: light FE001ABC, still light -> FE000ABC", convert(&older, 0xFE001ABC), 0xFE000ABC);
    // Audit of the Skyrim port, BUG-01: a save with 254 full plugins, where FD is an ordinary full slot, and a light one
    // that is medium now
    static void* fulls[254];
    fulls[0xFD] = full;
    Coll big = {};
    big.files = fulls; big.fsize = 254; big.small = olderSmall; big.ssize = 3;
    Check("save of 254 full plugins: FD001234 is the 254th's -> 03001234", convert(&big, 0xFD001234), 0x03001234);
    Check("save of 254 full plugins: FD011234 -> 03011234", convert(&big, 0xFD011234), 0x03011234);
    Check("save of 254 full plugins: light FE002ABC, medium now -> FD000ABC", convert(&big, 0xFE002ABC), 0xFD000ABC);
    const char* changed[] = {"MediumOne.esp", "FullPlugin.esp", "LightPlugin.esp"};
    setSaveNames(changed, 3);
    Check("save (list) FD01F00D, full now -> 0300F00D", convert(&older, 0xFD01F00D), 0x0300F00D);
    Check("save (list) FD020ABC, light now -> FE000ABC", convert(&older, 0xFD020ABC), 0xFE000ABC);
    Check("save (list) FD02F00D, light now, no such ID -> 0", convert(&older, 0xFD02F00D), 0);
    setSaveNames(nullptr, 0);

    // 4. Cell block keys (0x1403ae720, 0x1403ae7b0): (own ID % 10) and (own ID % 100 / 10)
    struct FakeSources { void** files; int32_t count; };
    struct FakeForm { uint8_t b[0x60]; };
    FakeForm* cell = (FakeForm*)calloc(1, sizeof(FakeForm));
    void* cellFiles[1] = {m2};
    FakeSources src = {cellFiles, 1};
    *(void**)(cell->b + 0x08) = &src;
    *(uint32_t*)(cell->b + 0x14) = 0xFD010025;   // own ID 0x25 = 37 (vanilla's 0xFFFFFF mask would give 0x010025 = 65573)
    cell->b[0x40] = 1;                            // interior
    typedef uint32_t (*Key_t)(void*);
    Check("cell block key, medium cell FD010025 -> 37 % 10 = 7", ((Key_t)A(0x1403ae720))(cell), 7);
    Check("cell sub-block key, medium cell FD010025 -> 37 % 100 / 10 = 3", ((Key_t)A(0x1403ae7b0))(cell), 3);
    cellFiles[0] = light;
    *(uint32_t*)(cell->b + 0x14) = 0xFE002025;    // light: own ID 0x025 = 37
    Check("cell block key, light cell FE002025 -> 7", ((Key_t)A(0x1403ae720))(cell), 7);
    cellFiles[0] = full;
    *(uint32_t*)(cell->b + 0x14) = 0x03000025;    // full: own ID 0x000025 = 37
    Check("cell block key, full cell 03000025 -> 7", ((Key_t)A(0x1403ae720))(cell), 7);

    // 5. TESObjectREFR::InitItemImpl's compile index answer
    Check("InitItemImpl index: medium -> FD", ciForIDs(m1), 0xFD);
    Check("InitItemImpl index: light -> FE", ciForIDs(light), 0xFE);
    Check("InitItemImpl index: full -> 03", ciForIDs(full), 0x03);

    // 6. F4SE ResolveFormId wrapper (co-saves)
    uint32_t r = 0;
    Check("F4SE resolve FD01F00D (no list) ok", resolve(0xFD01F00D, &r), 1);
    Check("F4SE resolve FD01F00D (no list) -> FD01F00D", r, 0xFD01F00D);
    setSaveNames(names, 3);
    r = 0;
    Check("F4SE resolve FD00F00D (list: MediumTwo) -> FD01F00D", (resolve(0xFD00F00D, &r), r), 0xFD01F00D);
    Check("F4SE resolve FD020001 (list: removed plugin) fails", resolve(0xFD020001, &r), 0);
    setSaveNames(nullptr, 0);
    // during a load, with the save's plugin list (0x145a73360): plugins that changed type
    typedef void (*TestSetLoading_t)(bool);
    TestSetLoading_t setLoading = (TestSetLoading_t)GetProcAddress(dll, "MM_TestSetLoading");
    *(Coll**)A(0x145a73360) = &older;
    setLoading(true);
    r = 0;
    Check("F4SE resolve light FE002ABC, medium now -> FD000ABC", (resolve(0xFE002ABC, &r), r), 0xFD000ABC);
    r = 0;
    Check("F4SE resolve full 05001234, medium now -> FD011234", (resolve(0x05001234, &r), r), 0xFD011234);
    // Left to F4SE: no answer, and not counted as a medium ID that was dropped
    typedef void (*TestCounts_t)(long*, long*);
    TestCounts_t counts = (TestCounts_t)GetProcAddress(dll, "MM_TestF4SECounts");
    auto leftToF4SE = [&](uint32_t id) {
        long a, b, c, d;
        counts(&a, &b);
        bool answered = resolve(id, &r);
        counts(&c, &d);
        return !answered && a == c && b == d;
    };
    auto dropped = [&](uint32_t id) {
        long a, b, c, d;
        counts(&a, &b);
        bool answered = resolve(id, &r);
        counts(&c, &d);
        return !answered && a == c && d == b + 1;
    };
    Check("F4SE resolve light FE001ABC, still light: left to F4SE", leftToF4SE(0xFE001ABC), 1);
    Check("F4SE resolve full 0300F00D, still full: left to F4SE", leftToF4SE(0x0300F00D), 1);
    Check("F4SE resolve created FF000801: left to F4SE", leftToF4SE(0xFF000801), 1);
    Check("F4SE resolve full 05012345, medium now, ID above FFFF: dropped", dropped(0x05012345), 1);
    typedef bool (*TestHandle_t)(uint64_t, uint64_t*);
    TestHandle_t handleOf = (TestHandle_t)GetProcAddress(dll, "MM_TestResolveHandle");
    uint64_t h = 0;
    Check("F4SE handle 00012345:FE002ABC, medium now", (handleOf(0x00012345FE002ABCULL, &h), h), 0x00012345FD000ABCULL);
    h = 7;
    Check("F4SE handle 00012345:05012345: no answer", handleOf(0x0001234505012345ULL, &h) || h != 7, 0);
    setSaveNames(changed, 3);
    r = 0;
    Check("F4SE resolve (list) FD01F00D, full now -> 0300F00D", (resolve(0xFD01F00D, &r), r), 0x0300F00D);
    setSaveNames(nullptr, 0);
    *(Coll**)A(0x145a73360) = &save;
    r = 0;
    Check("F4SE resolve (no list) FD00F00D = the save's medium 0 -> FD01F00D", (resolve(0xFD00F00D, &r), r), 0xFD01F00D);
    setLoading(false);
    Check("F4SE resolve FE002ABC outside a load: left to F4SE", leftToF4SE(0xFE002ABC), 1);

    struct Regs { uint64_t rbp, rsi, r13, r14, rdx, rax, rcx; void* target; } g = {};
    uint8_t* thunkPage = (uint8_t*)VirtualAlloc(nullptr, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    // 7. The engine's loops over its file arrays, at each patched place in the game's own code. Functions they call that
    // need a running game are replaced for the test.
    {
        struct Mock { uint64_t va; const void* fn; uint8_t saved[14]; };
        auto with = [](std::vector<Mock> mocks, auto run) {
            for (Mock& m : mocks) { memcpy(m.saved, (void*)A(m.va), 14); AbsJmpAt((uint8_t*)A(m.va), m.fn); }
            run();
            for (size_t i = mocks.size(); i-- > 0;) memcpy((void*)A(mocks[i].va), mocks[i].saved, 14);
        };
        // BGSSaveLoadGame::SavePluginList: the lists it writes
        typedef void (*SaveList_t)(void*, void*);
        FakeFile* light2 = MakeFile("LightTwo.esp", 0x200, 0xFE, 1);
        smalls[1] = light2; live->ssize = 2;
        files[0] = files[1] = files[2] = full;
        g_list.clear(); g_buffer.assign(256, 0);
        with({{0x140d098b0, (const void*)&FakeBufCtor, {}}, {0x140d09b30, (const void*)&FakeBufString, {}},
              {0x140d09960, (const void*)&FakeBufFlush, {}}, {0x140d098d0, (const void*)&FakeBufDtor, {}}},
             [&] { ((SaveList_t)A(0x140cdf570))(nullptr, nullptr); });
        Check("save list: 4 full plugins, then 4 others", g_buffer[0] == 4 && g_buffer[1] == 4 && g_buffer[2] == 0, 1);
        Check("save list: lights first, then mediums", g_list == "FullPlugin.esp|FullPlugin.esp|FullPlugin.esp|FullPlugin.esp|"
              "LightPlugin.esp|LightTwo.esp|MediumOne.esp|MediumTwo.esm|", 1);
        // BGSFormStreamer::WriteHeader
        uint8_t stream[0x60] = {};
        std::vector<uint8_t> out(64);
        *(uint8_t**)(stream + 0x10) = out.data();
        g_list.clear();
        with({{0x14030c280, (const void*)&FakeArrayNames, {}}, {0x14030c360, (const void*)&FakeArrayNames, {}}},
             [&] { ((void (*)(void*))A(0x14030bb80))(stream); });
        Check("form stream header: version 2, 4 full, 4 others", out[0] == 2 && out[4] == 4 && out[8] == 4, 1);
        Check("form stream header: lights first, then mediums", g_list == "FullPlugin.esp|FullPlugin.esp|FullPlugin.esp|FullPlugin.esp|"
              "LightPlugin.esp|LightTwo.esp|MediumOne.esp|MediumTwo.esm|", 1);
        Check("the light array itself is unchanged", live->ssize == 2 && live->small == smalls, 1);
        // TESDataHandler::CheckModsLoaded, with only official full and light plugins
        with({{0x1401204b0, (const void*)&FakeForEach, {}}},
             [&] { Check(achievements ? "mods loaded: the achievements patch still says no" : "mods loaded: a medium plugin counts",
                         ((bool (*)(void*, bool))A(0x140117d00))(dh, false), achievements ? 0 : 1); });

        // Papyrus Game.IsPluginInstalled and Game.GetFormFromFile, the game's own code. Only the string, the lookup by name
        // in the list of all plugins and the form table are replaced
        with({{0x141b41fe0, (const void*)&FakeString, {}}, {0x140115390, (const void*)&FakeGetListFile, {}},
              {0x140152c90, (const void*)&FakeFormByID, {}}}, [&] {
            typedef bool (*Installed_t)(void*, uint32_t, void*, void*);
            typedef uint64_t (*FromFile_t)(void*, uint32_t, void*, uint32_t, void*);
            Installed_t installed = (Installed_t)A(0x1413c1b10);
            FromFile_t fromFile = (FromFile_t)A(0x1413c10a0);
            g_named = m2;
            Check("Papyrus IsPluginInstalled: medium", installed(nullptr, 0, nullptr, nullptr), 1);
            Check("Papyrus GetFormFromFile(0100F00D, MediumTwo)", fromFile(nullptr, 0, nullptr, 0x0100F00D, nullptr), 0xFD01F00D);
            g_named = light;
            Check("Papyrus IsPluginInstalled: light", installed(nullptr, 0, nullptr, nullptr), 1);
            Check("Papyrus GetFormFromFile(01000ABC, LightPlugin)", fromFile(nullptr, 0, nullptr, 0x01000ABC, nullptr), 0xFE000ABC);
            g_named = MakeFile("NotLoaded.esp", 0x400, 0xFF, 0);
            Check("Papyrus IsPluginInstalled: medium that isn't loaded", installed(nullptr, 0, nullptr, nullptr), 0);
            g_named = nullptr;
            Check("Papyrus IsPluginInstalled: no such plugin", installed(nullptr, 0, nullptr, nullptr), 0);
        });

        // Sites inside long functions: run the patched instruction with the registers it has there
        // site(rcx = register block): loads rbp, rsi, r13, r14, rdx, calls the patch code, stores rax, rcx, rdx, r13
        static const uint8_t th[] = {
            0x53,0x55,0x56,0x41,0x55,0x41,0x56,                  // push rbx, rbp, rsi, r13, r14 (rsp aligned)
            0x48,0x89,0xCB,                                      // mov rbx, rcx
            0x48,0x8B,0x2B, 0x48,0x8B,0x73,0x08,                 // mov rbp,[rbx]; mov rsi,[rbx+8]
            0x4C,0x8B,0x6B,0x10, 0x4C,0x8B,0x73,0x18,            // mov r13,[rbx+10h]; mov r14,[rbx+18h]
            0x48,0x8B,0x53,0x20,                                 // mov rdx,[rbx+20h]
            0xFF,0x53,0x38,                                      // call [rbx+38h]
            0x48,0x89,0x43,0x28, 0x48,0x89,0x4B,0x30,            // mov [rbx+28h],rax; mov [rbx+30h],rcx
            0x48,0x89,0x53,0x20, 0x4C,0x89,0x6B,0x10,            // mov [rbx+20h],rdx; mov [rbx+10h],r13
            0x41,0x5E,0x41,0x5D,0x5E,0x5D,0x5B,0xC3};
        uint8_t* thunk = thunkPage;
        memcpy(thunk, th, sizeof(th));
        auto site = [&](uint64_t va) { g.target = CallTarget(va); ((void (*)(Regs*))thunk)(&g); };

        // CompileFiles: every medium file is opened and its record count added
        *(uint32_t*)(m1->b + 0x32c) = 100; *(uint32_t*)(m2->b + 0x32c) = 20;
        *(uint32_t*)A(0x1458d3058) = 3;
        g.rbp = (uint64_t)dh; g.rdx = 0; g_list.clear();
        with({{0x14012e470, (const void*)&FakeOpen, {}}}, [&] { site(0x140116fab); });
        Check("CompileFiles: both mediums opened", g_list == "MediumOne.esp|MediumTwo.esm|", 1);
        Check("CompileFiles: records added (3 + 100 + 20)", *(uint32_t*)A(0x1458d3058), 123);
        Check("CompileFiles: eax = light count, rdx = 0", g.rax == 2 && g.rdx == 0, 1);

        // Thread clones: no page cache for index FD, all others as before
        typedef void (*Attach_t)(void*, void*, uint32_t);
        Attach_t attach = (Attach_t)CallTarget(0x140132cd0);
        with({{0x141b55bd0, (const void*)&FakeAttach, {}}}, [&] {
            g_attached = -1; attach(nullptr, nullptr, 0xFD);
            Check("clone of a medium file: no page cache", (uint32_t)g_attached, (uint32_t)-1);
            attach(nullptr, nullptr, 0x03);
            Check("clone of a full file: its page cache", g_attached, 3);
        });
        FakeFile* clone = MakeFile("MediumTwo.esm", 0x401, 0xFD, 0x10);
        { uint32_t id = 0x0100F00D; adjust(clone, &id); Check("clone of MediumTwo: FD01F00D", id, 0xFD01F00D); }
        FakeFile* slotFD = MakeFile("Full254.esp", 0, 0xFD, 0);
        { uint32_t id = 0x01012345; adjust(slotFD, &id); Check("a full plugin in slot FD isn't taken for a medium", id, 0xFD012345); }

        // HotLoadPlugin: r13 = file. The code after the call is replaced by returns that tell which way it went
        uint8_t next[8], after[8];
        memcpy(next, (void*)A(0x14011c320), 8); memcpy(after, (void*)A(0x14011c3bd), 8);
        auto hot = [&](FakeFile* f) {
            static const uint8_t near_[] = {0x0F,0xB6,0xC0,0x41,0x5D,0xC3};              // movzx eax,al; pop r13; ret
            static const uint8_t far_[] = {0xB8,2,0,0,0,0x41,0x5D,0xC3};                 // mov eax,2; pop r13; ret
            uint8_t enter[] = {0x41,0x55,0x49,0x89,0xCD,0xFF,0x25,0,0,0,0, 0,0,0,0,0,0,0,0};   // push r13; mov r13,rcx; jmp
            uint64_t to = A(0x14011c318); memcpy(enter + 11, &to, 8); memcpy(thunk + 0x100, enter, sizeof(enter));
            memcpy((void*)A(0x14011c320), near_, sizeof(near_)); memcpy((void*)A(0x14011c3bd), far_, sizeof(far_));
            uint32_t way = ((uint32_t (*)(void*))(thunk + 0x100))(f);
            memcpy((void*)A(0x14011c320), next, 8); memcpy((void*)A(0x14011c3bd), after, 8);
            return way;
        };
        FakeFile* m3 = MakeFile("MediumThree.esp", 0x400, 0xFF, 0);
        Check("hot load: a full plugin goes on to the full array", hot(full), 0);
        Check("hot load: a light plugin goes on to the light array", hot(light), 1);
        Check("hot load: a medium plugin skips both", hot(m3), 2);
        Check("hot load: it is medium 02", mediumCount() == 3 && usual(m3, 1) == 0xFD020001, 1);

        // RemoveListFile: rsi = file, rbp = data handler, rdx kept
        g.rsi = (uint64_t)m1; g.rdx = 0x1234; site(0x1401155c6);
        Check("remove: rcx = the full array, rdx kept", g.rcx == (uint64_t)live && g.rdx == 0x1234, 1);
        Check("remove: MediumOne's index has no plugin now", (uintptr_t)collLookup(live, 0xFD00F00D), 0);
        { uint32_t out = 0; Check("remove: F4SE resolve FD00F00D fails", resolve(0xFD00F00D, &out), 0); }
        Check("remove: MediumTwo keeps index 01", (uintptr_t)collLookup(live, 0xFD01F00D), (uintptr_t)m2);

        // A save made now, before the reload: its list must be readable, with every plugin at its index
        {
            std::string dir = std::string(argv[3]) + "\\";
            CreateDirectoryA((dir + "Saves").c_str(), nullptr);
            ((void (*)(const char*))GetProcAddress(dll, "MM_TestSetMyGamesDir"))(dir.c_str());
            ((void (*)(const char*))GetProcAddress(dll, "MM_TestWriteSaveList"))("Removed");
            Check("remove: a save made before the reload lists 3", ((int (*)(const char*))GetProcAddress(dll, "MM_TestReadSaveList"))("Removed"), 3);
            Coll none = {};
            Check("remove: its FD01F00D is still MediumTwo's", convert(&none, 0xFD01F00D), 0xFD01F00D);
            Check("remove: its FD00F00D has no plugin", convert(&none, 0xFD00F00D), 0);
            setSaveNames(nullptr, 0);
            DeleteFileA((dir + "Saves\\Removed.fos.mm").c_str());
        }

        // ClearData: r14 = data handler, r13 = the full array afterwards. The removed file isn't touched any more
        g_list.clear(); m1->b[0x370] = 0x77;
        g.r14 = (uint64_t)dh;
        with({{0x140133420, (const void*)&FakeClose, {}}}, [&] { site(0x1401179fe); });
        Check("clear: r13 = the full array", g.r13, (uint64_t)live);
        Check("clear: the listed mediums closed, not the removed one", g_list == "MediumTwo.esm|MediumThree.esp|", 1);
        Check("clear: their compile index is cleared", m2->b[0x370] == 0xFF && m3->b[0x370] == 0xFF && m1->b[0x370] == 0x77, 1);
        Check("clear: no mediums left", mediumCount(), 0);
        Check("clear: lookup FD01F00D -> none", (uintptr_t)collLookup(live, 0xFD01F00D), 0);
        with({{0x1401204b0, (const void*)&FakeForEach, {}}},
             [&] { Check("mods loaded: none without mediums", ((bool (*)(void*, bool))A(0x140117d00))(dh, false), 0); });
        smalls[1] = nullptr; live->ssize = 1;
        files[0] = files[1] = files[2] = nullptr;
    }
    // TESDataHandler::CompileFiles (0x140116c20), the whole function: the game's own code fills the arrays from the list of
    // all plugins, with the medium ones in between, and again after a clear. Only the calls that read files or build
    // records are replaced.
    {
        struct Mock { uint64_t va; const void* fn; uint8_t saved[14]; } mocks[] = {
            {0x1400f68f0, (const void*)&FakeNothing, {}}, {0x1400f52e0, (const void*)&FakeNothing, {}},
            {0x14012ed70, (const void*)&FakeNothing, {}}, {0x14012f7e0, (const void*)&FakeNothing, {}},
            {0x14010f010, (const void*)&FakeNothing, {}}, {0x140130230, (const void*)&FakeNothing, {}},
            {0x140119e80, (const void*)&FakeNothing, {}}, {0x140120c80, (const void*)&FakeNothing, {}},
            {0x14011b070, (const void*)&FakeNothing, {}}, {0x140130380, (const void*)&FakeTrue, {}},
            {0x14011d410, (const void*)&FakeCdxFile, {}}, {0x14012e470, (const void*)&FakeOpen, {}},
            {0x141b55bd0, (const void*)&FakeAttach, {}}, {0x140133420, (const void*)&FakeNothing, {}}};
        for (Mock& m : mocks) { memcpy(m.saved, (void*)A(m.va), 14); AbsJmpAt((uint8_t*)A(m.va), m.fn); }
        // thread-local storage as the game's own code expects it, in a slot this program doesn't use
        static uint8_t tls[0x2000], singleton[0x2000];
        static void* slots[64];
        void** teb = (void**)NtCurrentTeb();
        void* keepSlots = teb[0x58 / 8];
        memcpy(slots, keepSlots, 4 * sizeof(void*));
        slots[40] = tls;
        *(uint32_t*)A(0x1467347b4) = 40;
        *(void**)A(0x145aa4288) = singleton;

        struct Node { void* item; Node* next; };
        FakeFile* p[7];
        const struct { const char* name; uint32_t flags; } list[7] = {
            {"Base.esm", 0x5}, {"MedA.esm", 0x405}, {"LightA.esl", 0x205}, {"Unticked.esp", 0x400}, {"MedB.esp", 0x404},
            {"Full.esp", 0x4}, {"LightB.esp", 0x204}};
        Node extra[6];
        auto fill = [&](std::initializer_list<int> order) {
            Node* n = (Node*)(dh + 0xfb0);
            int k = 0;
            for (int i : order) {
                if (k) { n->next = &extra[k - 1]; n = n->next; }
                n->item = p[i]; n->next = nullptr; k++;
            }
        };
        for (int i = 0; i < 7; i++) {
            p[i] = MakeFile(list[i].name, list[i].flags, 0xFF, 0);
            *(uint32_t*)(p[i]->b + 0x32c) = 1u << i;
        }
        Coll keepColl = *live;
        static void* arrA[16]; static void* arrB[16];
        auto compile = [&] {
            *live = {}; live->files = arrA; live->fcap = 16; live->small = arrB; live->scap = 16;
            g_list.clear(); g_cdxFiles.clear(); g_attached = -1;
            teb[0x58 / 8] = slots;
            bool ok = ((bool (*)(void*, bool))A(0x140116c20))(dh, true);
            teb[0x58 / 8] = keepSlots;
            return ok;
        };
        fill({0, 1, 2, 3, 4, 5, 6});
        Check("CompileFiles (whole): succeeds", compile(), 1);
        Check("CompileFiles (whole): full array = Base, Full", live->fsize == 2 && arrA[0] == p[0] && arrA[1] == p[5], 1);
        Check("CompileFiles (whole): light array = LightA, LightB", live->ssize == 2 && arrB[0] == p[2] && arrB[1] == p[6], 1);
        Check("CompileFiles (whole): 2 mediums", mediumCount(), 2);
        Check("  IDs: Base 00000801, Full 01000801", usual(p[0], 0x801) == 0x801 && usual(p[5], 0x801) == 0x01000801, 1);
        Check("  IDs: LightA FE000801, LightB FE001801", usual(p[2], 0x801) == 0xFE000801 && usual(p[6], 0x801) == 0xFE001801, 1);
        Check("  IDs: MedA FD000801, MedB FD010801", usual(p[1], 0x801) == 0xFD000801 && usual(p[4], 0x801) == 0xFD010801, 1);
        Check("  the plugin that isn't ticked stays out", p[3]->b[0x370], 0xFF);
        Check("  every loaded plugin opened once", g_list == "Base.esm|Full.esp|MedA.esm|MedB.esp|LightA.esl|LightB.esp|", 1);
        Check("  record total: all six", *(uint32_t*)A(0x1458d3058), 0x7F - (1u << 3));
        Check("  page cache asked for full plugins only", g_attached == 1 || g_attached == -1, 1);
        if (!geomClash && !visClash && !landClash)
            Check("  .cdx index of each plugin", g_cdxFiles == (esl ? "Base.esm=0|MedA.esm=FD|LightA.esl=FE|MedB.esp=1FD|Full.esp=1|LightB.esp=1FE|"
                                                                    : "Base.esm=0|MedA.esm=FD|LightA.esl=FE|MedB.esp=1FD|Full.esp=1|LightB.esp=FE|"), 1);
        compile();
        Check("CompileFiles again without a clear: each medium listed once", mediumCount(), 2);
        // The reload after a change in the mods menu: clear, other order, MedA gone
        g.r14 = (uint64_t)dh; g.target = CallTarget(0x1401179fe); ((void (*)(Regs*))(thunkPage))(&g);
        for (int i = 0; i < 7; i++) p[i]->b[0x370] = 0xFF;
        fill({0, 6, 4, 2});
        compile();
        Check("CompileFiles after a clear: MedB is medium 00", mediumCount() == 1 && usual(p[4], 0x801) == 0xFD000801, 1);
        Check("CompileFiles after a clear: LightB FE000801, LightA FE001801", usual(p[6], 0x801) == 0xFE000801 && usual(p[2], 0x801) == 0xFE001801, 1);
        // The active plugin (one chosen in the Creation Kit way, flag 8) is added by the second check
        g.target = CallTarget(0x1401179fe); ((void (*)(Regs*))(thunkPage))(&g);
        for (int i = 0; i < 7; i++) p[i]->b[0x370] = 0xFF;
        *(uint32_t*)(p[1]->b + 0x334) |= 8;
        fill({0, 1, 4});
        compile();
        Check("CompileFiles: an active medium plugin comes last", mediumCount() == 2 && usual(p[1], 0x801) == 0xFD010801 && live->ssize == 0, 1);
        *(void**)(dh + 0xfa8) = nullptr;
        g.target = CallTarget(0x1401179fe); ((void (*)(Regs*))(thunkPage))(&g);
        *live = keepColl;
        *(uint32_t*)A(0x1467347b4) = 0;
        for (size_t i = sizeof(mocks) / sizeof(mocks[0]); i-- > 0;) memcpy((void*)A(mocks[i].va), mocks[i].saved, 14);
    }

    // Random load orders, through the game's own AddCompiledFile, AdjustFormIDFileIndex, file lookups, SavePluginList and
    // LoadPluginList: a record of any plugin must get an ID of its own, that ID must lead back to the plugin, and an ID
    // saved in one load order must become the right one in the next, also if plugins were added, removed or reordered
    {
        struct Mock { uint64_t va; const void* fn; uint8_t saved[14]; } mocks[] = {
            {0x140133420, (const void*)&FakeNothing, {}}, {0x140d098b0, (const void*)&FakeBufCtor, {}},
            {0x140d09b30, (const void*)&SaveBufString, {}}, {0x140d09960, (const void*)&SaveBufFlush, {}},
            {0x140d098d0, (const void*)&FakeNothing, {}}, {0x140d069a0, (const void*)&ReaderCtor, {}},
            {0x140d06a10, (const void*)&FakeNothing, {}}, {0x140d06e20, (const void*)&ReaderBytes, {}},
            {0x140d06c40, (const void*)&ReaderString, {}}, {0x140d069d0, (const void*)&FakeNothing, {}},
            {0x140115390, (const void*)&FindListed, {}}, {0x140cd9da0, (const void*)&FakeNothing, {}},
            {0x141b41d40, (const void*)&FakeSelf, {}}, {0x141b41e40, (const void*)&FakeNothing, {}},
            {0x141b41e60, (const void*)&FakeNothing, {}}, {0x141b111f0, (const void*)&FakeNothing, {}},
            {0x141b55bd0, (const void*)&FakeNothing, {}}};
        for (Mock& m : mocks) { memcpy(m.saved, (void*)A(m.va), 14); AbsJmpAt((uint8_t*)A(m.va), m.fn); }
        uint32_t seed = 12345;
        auto rnd = [&](uint32_t n) { seed = seed * 1664525u + 1013904223u; return (seed >> 8) % n; };
        std::vector<FakeFile*> pool;
        for (int i = 0; i < 90; i++) {
            char name[32]; snprintf(name, sizeof(name), "Pool%02d.esp", i);
            pool.push_back(MakeFile(name, i % 3 == 0 ? 0x4 : i % 3 == 1 ? 0x204 : 0x404, 0xFF, 0));
        }
        auto own = [](FakeFile* f) { uint32_t fl = *(uint32_t*)(f->b + 0x334); return fl & 0x200 ? 0xFFFu : fl & 0x400 ? 0xFFFFu : 0xFFFFFFu; };
        Coll keepColl = *live;
        static void* a1[256]; static void* a2[256]; static void* b1[256]; static void* b2[256];
        auto order = [&] {
            g.r14 = (uint64_t)dh; g.target = CallTarget(0x1401179fe); ((void (*)(Regs*))(thunkPage))(&g);
            for (FakeFile* f : pool) f->b[0x370] = 0xFF;
            *live = {}; live->files = a1; live->fcap = 256; live->small = a2; live->scap = 256;
            std::vector<FakeFile*> pick = pool;
            for (size_t i = pick.size(); i-- > 1;) std::swap(pick[i], pick[rnd((uint32_t)i + 1)]);
            pick.resize(1 + rnd((uint32_t)pick.size()));
            for (FakeFile* f : pick) addCompiled(dh, f);
            g_all = pick;
            return pick;
        };
        int badID = 0, badLookup = 0, badSave = 0, badOldSave = 0, badGone = 0, badSum = 0, records = 0;
        for (int round = 0; round < 3000; round++) {
            std::vector<FakeFile*> before = order();
            std::vector<std::pair<FakeFile*, uint32_t>> ids;   // plugin, own ID
            std::vector<uint32_t> live1;
            for (FakeFile* f : before) {
                uint32_t id = (rnd(0x7FFFFF) * 2 + 1) & own(f), full = 0x01000000 | id;
                adjust(f, &full);
                for (uint32_t other : live1) badID += other == full;
                badLookup += collLookup(live, full) != f || compiledLookup(dh, full) != f;
                badSum += usual(f, id) != full;
                ids.push_back({f, id}); live1.push_back(full);
            }
            // the save, as this version writes it, and as beta 4 did: mediums between the lights, in load order
            g_buffer.assign(0x4000, 0);
            ((void (*)(void*, void*))A(0x140cdf570))(nullptr, nullptr);
            std::string newSave = g_saved, oldSave;
            std::vector<const char*> medNames;
            {
                uint16_t n = 0;
                std::string small;
                oldSave += (char)live->fsize;
                auto put = [](std::string& o, FakeFile* f) { const char* s = (char*)f->b + 0x70; uint16_t l = (uint16_t)strlen(s); o.append((char*)&l, 2); o += s; };
                for (uint32_t i = 0; i < live->fsize; i++) put(oldSave, (FakeFile*)a1[i]);
                for (size_t i = 0; i < before.size(); i++) {
                    if (own(before[i]) == 0xFFFFFF) continue;
                    if (own(before[i]) == 0xFFFF) medNames.push_back((char*)before[i]->b + 0x70);
                    put(small, before[i]); n++;
                }
                oldSave.append((char*)&n, 2); oldSave += small;
            }
            std::vector<uint32_t> old4 = live1;   // beta 4's light IDs count the mediums before them
            for (size_t i = 0, at = 0; i < before.size(); i++) {
                if (own(before[i]) == 0xFFFFFF) continue;
                if (own(before[i]) == 0xFFF) old4[i] = 0xFE000000 | (uint32_t)at << 12 | ids[i].second;
                at++;
            }
            std::vector<FakeFile*> after = order();
            setSaveNames(medNames.data(), (uint32_t)medNames.size());
            for (int version = 0; version < 2; version++) {
                g_saved = version ? oldSave : newSave;
                Coll saved = {}; saved.files = b1; saved.fcap = 256; saved.small = b2; saved.scap = 256;
                static uint8_t missing[0x100]; static void* missingNames[256];
                memset(missing, 0, sizeof(missing));
                *(void***)(missing + 8) = missingNames; *(uint32_t*)(missing + 0x10) = 256;
                Coll* sc = &saved;
                // the arrays are emptied by a function that is replaced here, so they start out "null" and get their storage back
                saved.files = nullptr; saved.small = nullptr;
                g_storage[0] = b1; g_storage[1] = b2;
                AbsJmpAt((uint8_t*)A(0x140d06a10), (const void*)&ReaderOpen);
                g_loading = sc;
                ((bool (*)(void*, void*, void*))A(0x140cdf6d0))(sc, nullptr, missing);
                for (size_t i = 0; i < ids.size(); i++) {
                    FakeFile* f = ids[i].first;
                    bool there = false;
                    for (FakeFile* x : after) there |= x == f;
                    uint32_t want = 0;
                    if (there) { want = ids[i].second; adjust(f, &want); }
                    uint32_t got = convert(sc, version ? old4[i] : live1[i]);
                    if (got != want) { if (!there) badGone++; else if (version) badOldSave++; else badSave++; }
                    records++;
                }
            }
            setSaveNames(nullptr, 0);
        }
        printf("  3000 random load orders, %d saved IDs\n", records);
        Check("random orders: no two records share an ID", badID, 0);
        Check("random orders: every ID leads back to its plugin", badLookup, 0);
        Check("random orders: the index fields give the same IDs", badSum, 0);
        Check("random orders: IDs from a save of this version", badSave, 0);
        Check("random orders: IDs from a save of beta 4", badOldSave, 0);
        Check("random orders: IDs of removed plugins are dropped", badGone, 0);
        g.target = CallTarget(0x1401179fe); ((void (*)(Regs*))(thunkPage))(&g);
        *live = keepColl;
        for (size_t i = sizeof(mocks) / sizeof(mocks[0]); i-- > 0;) memcpy((void*)A(mocks[i].va), mocks[i].saved, 14);
    }

    // Reload in another order, without MediumOne
    m1->b[0x370] = 0xFF;
    addCompiled(dh, m2);
    { uint32_t id = 0x0100F00D; adjust(m2, &id); Check("reload: MediumTwo is now medium 00 -> FD00F00D", id, 0xFD00F00D); }
    Check("reload: lookup FD00F00D -> MediumTwo", (uintptr_t)collLookup(live, 0xFD00F00D), (uintptr_t)m2);
    Check("reload: lookup FD01F00D -> none", (uintptr_t)collLookup(live, 0xFD01F00D), 0);
    { uint32_t id = 0x01000801; adjust(m1, &id); Check("reload: removed MediumOne is no longer medium", id >> 24, 0xFF); }

    // 8. Medium flag on a plugin whose header has used IDs above FFFF: loads as a full plugin, flag dropped
    typedef bool (*IsListed_t)(void*, void*);
    IsListed_t isListed = (IsListed_t)CallTarget(0x1401158d7);
    FakeFile* accidental = MakeFile("OldBigPlugin.esp", 0x400, 0xFF, 0);
    *(uint32_t*)(accidental->b + 0x330) = 0x00123456;
    Check("accidental medium flag (next ID 123456): not listed as medium", isListed(live, accidental), 0);
    Check("accidental medium flag -> full plugin", isSmall(accidental), 0);
    Check("accidental medium flag is cleared", *(uint32_t*)(accidental->b + 0x334) & 0x400, 0);
    Check("a full plugin that is in the array is listed", isListed(live, full), 1);
    Check("a light plugin that isn't is not", isListed(live, MakeFile("New.esl", 0x200, 0xFF, 0)), 0);
    // The limit: 256 mediums, whatever the light array holds
    {
        std::vector<FakeFile*> many;
        for (int i = 1; i < 257; i++) {
            char name[32]; snprintf(name, sizeof(name), "Many%03d.esp", i);
            many.push_back(MakeFile(name, 0x400, 0xFF, 0));
        }
        int listed = 0;
        for (FakeFile* f : many) listed += isListed(live, f);
        Check("limit: 256 mediums fit, the 257th doesn't", listed == 255 && mediumCount() == 256, 1);
        { uint32_t id = 0x0100FFFF; adjust(many[254], &id); Check("limit: the last one has FDFFxxxx", id, 0xFDFFFFFF); }
        Check("limit: its index fields give the same", usual(many[254], 0xFFFF), 0xFDFFFFFF);
        Check("limit: the light array still has 1 file", live->ssize, 1);
        uint8_t saved[14]; memcpy(saved, (void*)A(0x140133420), 14); AbsJmpAt((uint8_t*)A(0x140133420), (const void*)&FakeClose);
        // clear through the patched instruction again, then MediumTwo alone as before
        static const uint8_t cl[] = {0x41,0x56,0x41,0x55,0x48,0x83,0xEC,0x28,0x49,0x89,0xCE,0xFF,0xD2,0x48,0x83,0xC4,0x28,0x41,0x5D,0x41,0x5E,0xC3};
        uint8_t* p = (uint8_t*)VirtualAlloc(nullptr, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        memcpy(p, cl, sizeof(cl));
        ((void (*)(void*, void*))p)(dh, CallTarget(0x1401179fe));
        memcpy((void*)A(0x140133420), saved, 14);
        addCompiled(dh, m2);
        Check("limit: list cleared and MediumTwo back as medium 00", mediumCount() == 1 && usual(m2, 0) == 0xFD000000, 1);
    }

    // 9. F4SE ResolveHandle wrapper: upper 32 bits kept, form ID part mapped
    typedef bool (*TestResolveHandle_t)(uint64_t, uint64_t*);
    TestResolveHandle_t resolveHandle = (TestResolveHandle_t)GetProcAddress(dll, "MM_TestResolveHandle");
    uint64_t hout = 0;
    Check("F4SE handle 00012345:FD00F00D ok", resolveHandle(0x00012345FD00F00DULL, &hout), 1);
    Check("F4SE handle -> upper bits kept", hout >> 32, 0x00012345);
    Check("F4SE handle -> FD00F00D", (uint32_t)hout, 0xFD00F00D);

    // 10. Terrain: the form/group-label check (0x1401547E0), live array [LightPlugin, MediumTwo (medium 00)]
    typedef void (*TestScope_t)(bool);
    typedef uint32_t (*TestCdx_t)(void*);
    typedef uint32_t (*TestPLID_t)(uint32_t, void*);
    TestScope_t setScope = (TestScope_t)GetProcAddress(dll, "MM_TestSetTerrainScope");
    TestCdx_t cdxIndex = (TestCdx_t)GetProcAddress(dll, "MM_TestCdxIndex");
    TestPLID_t plid = (TestPLID_t)GetProcAddress(dll, "MM_TestPrecombineLocalID");
    typedef bool (*LabelCheck_t)(void*, uint32_t);
    LabelCheck_t labelCheck = (LabelCheck_t)A(0x1401547e0);
    FakeForm* lf = (FakeForm*)calloc(1, sizeof(FakeForm));
    auto label = [&](uint32_t id, uint32_t lab) { *(uint32_t*)(lf->b + 0x14) = id; return (uint64_t)labelCheck(lf, lab); };
    Check("label, no scope: medium FD00F00D vs 0100F00D -> original (match)", label(0xFD00F00D, 0x0100F00D), 1);
    Check("label, no scope: medium FD01F00D vs 0100F00D -> original (no match)", label(0xFD01F00D, 0x0100F00D), 0);
    setScope(true);
    Check("label, medium scope: medium FD01F00D vs 0100F00D -> match", label(0xFD01F00D, 0x0100F00D), 1);
    Check("label, medium scope: medium FD01F00D vs 0100F00E -> no match", label(0xFD01F00D, 0x0100F00E), 0);
    Check(esl100 ? "label, medium scope: light FE012ABC vs 01000ABC -> ESLTerrainFix 1.0.0 match"
                 : "label, medium scope: light FE012ABC vs 01000ABC -> unchanged (no match)", label(0xFE012ABC, 0x01000ABC), esl100);
    Check("label, medium scope: full 03001234 vs 05001234 -> match", label(0x03001234, 0x05001234), 1);
    Check("label, medium scope: full 03001234 vs 05001235 -> no match", label(0x03001234, 0x05001235), 0);
    setScope(false);
    if (esl100) Check("label, no scope: light FE012ABC vs 01000ABC -> ESLTerrainFix 1.0.0 match", label(0xFE012ABC, 0x01000ABC), 1);
    Check("terrain call 1 is hooked", (uintptr_t)CallTarget(0x1403a0a8f) != A(0x140130a20), 1);
    Check("terrain call 2 is hooked", (uintptr_t)CallTarget(0x1403a0b3f) != A(0x140492d60), 1);
    if (esl) {
        g_eslScope = true;
        Check("label, ESL scope: light FE012ABC vs 01000ABC -> ESLTerrainFix match", label(0xFE012ABC, 0x01000ABC), 1);
        Check("label, ESL scope: light FE012ABC vs 01000ABD -> no match", label(0xFE012ABC, 0x01000ABD), 0);
        Check("label, ESL scope only: medium FD01F00D vs 0100F00D -> no match", label(0xFD01F00D, 0x0100F00D), 0);
        g_eslScope = false;
        Check("label, no scope: light FE012ABC vs 01000ABC -> no match", label(0xFE012ABC, 0x01000ABC), 0);
        Check("terrain call 1 goes to MediumMasters (not ESLTerrainFix's stub)", (uintptr_t)CallTarget(0x1403a0a8f) != (uintptr_t)g_eslStubs, 1);
        Check("terrain call 2 goes to MediumMasters", (uintptr_t)CallTarget(0x1403a0b3f) != (uintptr_t)(g_eslStubs + 16), 1);
    }

    // 11. Previs name stub (all three sites share it), run natively
    EcxThunk_t ecxThunk = (EcxThunk_t)g_thunks;
    void* previs = CallTarget(0x1403be4db);
    Check("previs sites 2 and 3 use the same stub", CallTarget(0x1403be585) == previs && CallTarget(0x1403be645) == previs, 1);
    Check("previs: medium FD01F00D -> F00D", ecxThunk(0xFD01F00D, previs), 0xF00D);
    Check(esl ? "previs: light FE012ABC -> ABC (ESLTerrainFix)" : "previs: light FE012ABC -> 012ABC (unchanged)",
          ecxThunk(0xFE012ABC, previs), esl ? 0xABC : 0x012ABC);
    Check("previs: full 2A00ABCD -> 00ABCD", ecxThunk(0x2A00ABCD, previs), 0x00ABCD);
    Check("previs: full 0001F4DA -> 01F4DA", ecxThunk(0x0001F4DA, previs), 0x01F4DA);

    // 11b. Previs doors, with the game's own functions: a door is filed (0x1427b0320) under the key that the lookup by
    // the .uvd's ID (0x1427b0800) uses, where the ID is as in the plugin, without the medium index
    {
        uint8_t saved[14];
        memcpy(saved, (void*)A(0x141b107a0), 14);
        AbsJmpAt((uint8_t*)A(0x141b107a0), (void*)&FakeDoorHash);
        auto filed = [](uint32_t id) { g_doorKey = 0; ((void (*)(uint32_t, uint8_t))A(0x1427b0320))(id, 1); return g_doorKey; };
        auto asked = [](uint32_t id) { g_doorKey = 0; ((bool (*)(uint32_t))A(0x1427b0800))(id); return g_doorKey; };
        Check("previs door: medium FD01F00D is found by the .uvd's 0100F00D", filed(0xFD01F00D), asked(0x0100F00D));
        Check("  its key", filed(0xFD01F00D), 0xFE00F00D);
        Check("previs door: medium FD00F00D (first medium)", filed(0xFD00F00D), 0xFE00F00D);
        Check("previs door: full 2A01ABCD as before", filed(0x2A01ABCD), asked(0x0101ABCD));
        Check("previs door: vanilla 0001F4DA as before", filed(0x0001F4DA), 0xFE01F4DA);
        Check(esl130 ? "previs door: light FE012ABC -> ABC (ESLTerrainFix 1.3)" : "previs door: light FE012ABC unchanged",
              filed(0xFE012ABC), esl130 ? 0xFE000ABC : 0xFE012ABC);
        memcpy((void*)A(0x141b107a0), saved, 14);
    }

    // 11c. coc to an exterior cell, through the calls in the game
    {
        auto callee = [](uintptr_t va) { return A(va) + 5 + *(int32_t*)(A(va) + 1); };
        uint8_t saved2[14];
        memcpy(saved2, (void*)A(0x140112fb0), 14);
        AbsJmpAt((uint8_t*)A(0x140112fb0), (void*)&FakeExtCell);
        for (uintptr_t va : {(uintptr_t)0x140d3f65d, (uintptr_t)0x140e9a9f3}) {
            int32_t x = 0, y = 0;
            uint32_t fulls = *(uint32_t*)(dh + 0xfd0);
            g_extCalls = 0; g_extFirst = nullptr;
            void* w = ((void* (*)(uint8_t*, const char*, int32_t*, int32_t*))callee(va))(dh, "MMCell", &x, &y);
            Check("coc: full plugins are searched first", g_extCount[0], fulls);
            Check("coc: then the medium ones", g_extCount[1], mediumCount());
            Check("coc: name, cell and worldspace come through", g_extGood && x == 5 && y == -7 && w == (void*)0x1234, 1);
            Check("coc: the game's own list is untouched", *(uint32_t*)(dh + 0xfd0), fulls);
        }
        memcpy((void*)A(0x140112fb0), saved2, 14);
    }

    // 12. .cdx index and key
    Check("cdx index: medium 00 -> 0FD", cdxIndex(m2), 0x0FD);
    *(uint16_t*)(light->b + 0x372) = 0x012;
    Check(esl ? "cdx index: light slot 012 -> 12FE (ESLTerrainFix)" : "cdx index: light slot 012 -> FE (unchanged)",
          cdxIndex(light), esl ? 0x12FE : 0xFE);
    *(uint16_t*)(light->b + 0x372) = 0;
    Check("cdx index: full 03 -> 03", cdxIndex(full), 0x03);
    KeyThunk_t keyThunk = (KeyThunk_t)(g_thunks + 0x40);
    void* key = CallTarget(0x14036e0e0);
    uint32_t cf = 0;
    Check("cdx key: index 01FD -> FD01 << 48", keyThunk(0x1FD, key, &cf), 0xFD01000000000000ULL);
    Check("  CF from cmp r12d, r14d", cf, 1);
    Check("cdx key: index 00FD -> FD00 << 48", keyThunk(0xFD, key, &cf), 0xFD00000000000000ULL);
    Check(esl ? "cdx key: index 12FE -> FE012 << 44 (ESLTerrainFix)" : "cdx key: index FE -> FE << 56",
          keyThunk(esl ? 0x12FE : 0xFE, key, &cf), esl ? 0xFE01200000000000ULL : 0xFE00000000000000ULL);
    Check("  CF from cmp r12d, r14d", cf, 1);
    Check("cdx key: index 2A -> 2A << 56", keyThunk(0x2A, key, &cf), 0x2A00000000000000ULL);
    Check("  CF from cmp r12d, r14d", cf, 1);
    Check("cdx movzx 1 -> mov edx, eax", memcmp((void*)A(0x140116e97), "\x89\xC2\x90", 3) == 0, 1);
    Check("cdx movzx 2 -> mov edx, eax", memcmp((void*)A(0x140116f44), "\x89\xC2\x90", 3) == 0, 1);

    // 12b. CDX::GetRefrKeys (0x14035deb0), the game's own code with its B-tree and array helpers replaced. The load task
    // comes in with the cell's (or, for a preload, the worldspace's) form ID; the function swaps in the cell's object ID
    // from the .cdx entry, where it is stored as in the plugin: without the medium index.
    {
        typedef void (*GetRefrKeys_t)(void*, void*, const uint64_t*, void*);
        struct Mock { uint64_t va; const void* fn; uint8_t saved[14]; } mocks[3] = {
            {0x1403694a0, (const void*)&FakeCdxSeek, {}}, {0x140369ab0, (const void*)&FakeCdxNext, {}},
            {0x141b10d80, (const void*)&FakeArrayAdd, {}}};
        for (Mock& m : mocks) { memcpy(m.saved, (void*)A(m.va), 14); AbsJmpAt((uint8_t*)A(m.va), m.fn); }
        static uint8_t task[0x140], cdx[0x60];
        static uint32_t keys[8];
        auto cell = [&](uint32_t taskId, uint32_t stored) {
            memset(task, 0, sizeof(task));
            memset(keys, 0, sizeof(keys));
            *(uint32_t**)(task + 0x100) = keys;
            *(uint32_t*)(task + 0x134) = taskId;
            g_cdx.count = 0; g_cdx.added = 0; g_cdx.stored = stored;
            uint64_t key = 0x1234567800ULL;
            ((GetRefrKeys_t)A(0x14035deb0))(cdx, nullptr, &key, task);
            return (uint64_t)*(uint32_t*)(task + 0x134);
        };
        Check("cdx refr keys: medium cell FD01F00D keeps its medium index", cell(0xFD01F00D, 0x0100F00D), 0xFD01F00D);
        Check("  both mesh keys read", keys[0] == 0xAA000001 && keys[1] == 0xAA000002 && g_cdx.added == 2, 1);
        Check("cdx refr keys: preload, worldspace FD010800 -> cell FD01F00D", cell(0xFD010800, 0x0000F00D), 0xFD01F00D);
        Check("cdx refr keys: medium 00 -> FD00F00D", cell(0xFD000800, 0x0100F00D), 0xFD00F00D);
        Check("cdx refr keys: medium FF -> FDFFF00D", cell(0xFDFF0800, 0x0100F00D), 0xFDFFF00D);
        Check("cdx refr keys: full 2A -> 2A12F00D (unchanged)", cell(0x2A000800, 0x0112F00D), 0x2A12F00D);
        Check("cdx refr keys: Fallout4.esm -> 0001F4DA (unchanged)", cell(0x0000003C, 0x0001F4DA), 0x0001F4DA);
        Check(esl130 ? "cdx refr keys: light keeps its slot (ESLTerrainFix 1.3)" : "cdx refr keys: light -> FE000ABC (unchanged)",
              cell(0xFE012800, 0x01000ABC), esl130 ? 0xFE012ABC : 0xFE000ABC);
        for (Mock& m : mocks) memcpy((void*)A(m.va), m.saved, 14);
    }

    // 13. Precombined mesh names
    Check("precombine name: medium FD01F00D -> F00D", plid(0xFD01F00D, m2), 0xF00D);
    Check(esl ? "precombine name: light FE012ABC -> ABC (as ESLTerrainFix did)" : "precombine name: light FE012ABC -> 012ABC (unchanged)",
          plid(0xFE012ABC, light), esl ? 0xABC : 0x012ABC);
    Check("precombine name: full 2A00ABCD -> 00ABCD", plid(0x2A00ABCD, full), 0x00ABCD);
    Check("precombine region jumps to its cave", *(uint8_t*)A(0x14036a265), 0xE8);

    if (geomClash) {
        Check("FaceGeom clash: site left as the other plugin left it", memcmp((void*)A(0x1405b9004), "\xE8\x77\x8F\xB7\xFF\xB9\xFF\xFF\xFF\x01", 10) == 0, 1);
        Check("FaceGeom clash: core patches still installed (AdjustFormIDFileIndex)", *(uint8_t*)A(0x140131fa0), 0xE9);
    } else
    // 14. FaceGeom NIF name (TESNPC::GetFaceGenGeomFileName): run the game's code from the patched call at 1405B9004
    // to 1405B902A, where ecx holds the masked ID (a temporary "mov eax, ecx; ret" stops it there)
    {
        Check("FaceGeom site: call to mask code", *(uint8_t*)A(0x1405b9004), 0xE8);
        Check("FaceGeom site: then xor eax, eax", memcmp((void*)A(0x1405b9009), "\x31\xC0", 2) == 0, 1);
        Check("FaceGeom site: then 3 nops", memcmp((void*)A(0x1405b900b), "\x90\x90\x90", 3) == 0, 1);
        Check("FaceGeom site: game code after it unchanged", memcmp((void*)A(0x1405b900e), "\xBA\xFF\x0F\x00\x00\x84\xC0", 7) == 0, 1);
        uint8_t keep3[3];
        memcpy(keep3, (void*)A(0x1405b902a), 3);
        memcpy((void*)A(0x1405b902a), "\x89\xC8\xC3", 3);
        // thunk: rcx = file, edx = NPC form ID -> rdi = file, ebx = form ID; call 1405B9004; returns eax
        static const uint8_t th[] = {0x53, 0x57, 0x48,0x83,0xEC,0x20, 0x48,0x89,0xCF, 0x89,0xD3,
                                     0x48,0xB8, 0x04,0x90,0x5B,0x40,0x01,0,0,0, 0xFF,0xD0,
                                     0x48,0x83,0xC4,0x20, 0x5F, 0x5B, 0xC3};
        memcpy(g_thunks + 0x100, th, sizeof(th));
        { uint64_t to = A(0x1405b9004); memcpy(g_thunks + 0x100 + 13, &to, 8); }
        typedef uint32_t (*GeomThunk_t)(void* file, uint32_t id);
        GeomThunk_t geom = (GeomThunk_t)(g_thunks + 0x100);
        Check("FaceGeom name: medium NPC FD01F00D -> 0000F00D", geom(m2, 0xFD01F00D), 0xF00D);
        Check("FaceGeom name: light NPC FE012ABC -> 00000ABC (as vanilla)", geom(light, 0xFE012ABC), 0xABC);
        Check("FaceGeom name: full NPC 03ABCDEF -> 00ABCDEF (as vanilla)", geom(full, 0x03ABCDEF), 0xABCDEF);
        Check("FaceGeom name: base game NPC 0001F4DA -> 0001F4DA (as vanilla)", geom(full, 0x0001F4DA), 0x01F4DA);
        memcpy((void*)A(0x1405b902a), keep3, 3);
    }

    // 15. F4SE co-save counters (from the F4SE resolve checks earlier)
    {
        typedef void (*Counts_t)(long*, long*);
        long res = -1, drop = -1;
        ((Counts_t)GetProcAddress(dll, "MM_TestF4SECounts"))(&res, &drop);
        Check("F4SE counters: medium IDs resolved > 0", res > 0, 1);
        Check("F4SE counters: removed-plugin ID counted as dropped", drop > 0, 1);
    }

    // F4SE's messages start and end a load (2 PreLoadGame, 3 PostLoadGame, 8 NewGame). They reset the counters above
    typedef void (*TestMessage_t)(uint32_t, void*);
    TestMessage_t message = (TestMessage_t)GetProcAddress(dll, "MM_TestMessage");
    *(Coll**)A(0x145a73360) = &older;
    setSaveNames(changed, 3);
    message(2, nullptr);
    r = 0;
    Check("messages: PreLoadGame starts a load", (resolve(0x05001234, &r), r), 0xFD001234);
    Check("messages: PreLoadGame without a name drops the last save's list", convert(&older, 0xFD01F00D), 0);
    message(3, nullptr);
    Check("messages: PostLoadGame ends the load", leftToF4SE(0x05001234), 1);
    message(2, nullptr);
    message(8, nullptr);
    Check("messages: NewGame ends a load that never finished", leftToF4SE(0x05001234), 1);
    setSaveNames(nullptr, 0);

    // 16. Previs object map: the 10 form-ID call sites of UpdateIDto3DMap (0x142809160) skip FD IDs
    {
        static const uint64_t sites[10] = {0x14039cf37, 0x14039cf69, 0x1403a1a3b, 0x1403a205e, 0x1404017fa,
                                           0x140405a9d, 0x140410ad9, 0x140410b64, 0x1407d1d0f, 0x140d2422c};
        static const uint64_t precomb[4] = {0x1403b47da, 0x1403b4949, 0x1403cc9c0, 0x1403cca88};
        for (uint64_t va : precomb)
            Check("previs map: precombine site still calls UpdateIDto3DMap", (uintptr_t)CallTarget(va), A(0x142809160));
        if (visClash) {
            for (uint64_t va : sites)
                if (va != 0x140405a9d)
                    Check("previs map clash: other sites left unpatched", (uintptr_t)CallTarget(va), A(0x142809160));
            Check("previs map clash: changed site left as found", *(uint8_t*)A(0x140405a9d), 0x90);
        } else {
            void* cave = CallTarget(sites[0]);
            bool same = true;
            for (uint64_t va : sites)
                if (va != 0x1403a1a3b) same &= CallTarget(va) == cave && (uintptr_t)cave != A(0x142809160);
            Check("previs map: the 9 sites other than Attach3D go to the FD filter", same, 1);
            Check(landClash ? "previs map clash: Attach3D goes to the FD filter too" : "previs map: Attach3D goes to the terrain hook",
                  CallTarget(0x1403a1a3b) == cave, landClash);
            Check("previs map: Attach3D's site is not left as shipped", (uintptr_t)CallTarget(0x1403a1a3b) != A(0x142809160), 1);
            Check("previs map: water-remove site is still a tail jump", *(uint8_t*)A(0x140410b64), 0xE9);
            Check("previs map: the other 9 are still calls", *(uint8_t*)A(0x1404017fa) == 0xE8 && *(uint8_t*)A(0x14039cf37) == 0xE8, 1);
            // stand-in for UpdateIDto3DMap: mov eax, 12345678h; ret
            uint8_t keep6[6];
            memcpy(keep6, (void*)A(0x142809160), 6);
            memcpy((void*)A(0x142809160), "\xB8\x78\x56\x34\x12\xC3", 6);
            typedef uint32_t (*Vis_t)(uint32_t id, void* obj);
            Vis_t vis = (Vis_t)cave;
            typedef long (*Cnt_t)();
            Cnt_t cnt = (Cnt_t)GetProcAddress(dll, "MM_TestVisSkipped");
            long c0 = cnt();
            Check("previs map: medium FD01F00D kept out", vis(0xFD01F00D, nullptr) != 0x12345678, 1);
            Check("previs map: medium FD000001 kept out", vis(0xFD000001, (void*)1) != 0x12345678, 1);
            Check("previs map: skip counter +2", cnt() - c0, 2);
            Check("previs map: light FE012ABC registered", vis(0xFE012ABC, nullptr), 0x12345678);
            Check("previs map: full 2A000801 registered", vis(0x2A000801, nullptr), 0x12345678);
            Check("previs map: base game 0001F4DA registered", vis(0x0001F4DA, nullptr), 0x12345678);
            Check("previs map: created FF000ABC registered", vis(0xFF000ABC, nullptr), 0x12345678);
            Check("previs map: counter unchanged by others", cnt() - c0, 2);
            memcpy((void*)A(0x142809160), keep6, 6);
            if (landClash) Check("terrain clash: changed site left as found", *(uint8_t*)A(0x1403a1a59), 0x90);
            else {
                // Run the game's own code in TESObjectLAND::Attach3D, 1403A1984 to 1403A1A5E, on a fake LAND, with the
                // four visibility functions replaced by stand-ins
                static const uint64_t fns[4] = {0x142809160, 0x1427af460, 0x142809310, 0x142809720};
                void* fakes[4] = {(void*)&FakeUpdateMap, (void*)&FakeRegisterDynamic, (void*)&FakeCallbackForID, (void*)&FakeCallbackForObj};
                uint8_t keep[5][14];
                for (int i = 0; i < 4; i++) { memcpy(keep[i], (void*)A(fns[i]), 14); AbsJmpAt((uint8_t*)A(fns[i]), fakes[i]); }
                static const uint8_t in[] = {0x53, 0x55, 0x56, 0x57, 0x41,0x54, 0x41,0x55, 0x41,0x56, 0x41,0x57,   // push all
                    0x48,0x81,0xEC,0x08,0x02,0,0, 0x48,0x8D,0xAC,0x24,0,1,0,0, 0x48,0x89,0xCE,   // sub rsp, 208h; lea rbp, [rsp+100h]; mov rsi, rcx
                    0x48,0xB8, 0x84,0x19,0x3A,0x40,0x01,0,0,0, 0xFF,0xE0};                       // mov rax, 1403A1984h; jmp rax
                static const uint8_t out[] = {0x48,0x81,0xC4,0x08,0x02,0,0, 0x41,0x5F, 0x41,0x5E, 0x41,0x5D, 0x41,0x5C, 0x5F, 0x5E, 0x5D, 0x5B, 0xC3};
                memcpy(g_thunks + 0x200, in, sizeof(in));
                { uint64_t to = A(0x1403a1984); memcpy(g_thunks + 0x200 + sizeof(in) - 10, &to, 8); }
                memcpy(g_thunks + 0x280, out, sizeof(out));
                memcpy(keep[4], (void*)A(0x1403a1a5e), 14);
                AbsJmpAt((uint8_t*)A(0x1403a1a5e), g_thunks + 0x280);
                uint8_t* visData = (uint8_t*)calloc(1, 64);
                void* keepData = *(void**)A(0x1458d0aa8);
                *(void**)A(0x1458d0aa8) = visData;
                uint8_t* landNode = (uint8_t*)calloc(1, 0x200);
                void* children[4] = {nullptr, nullptr, landNode, nullptr};
                uint8_t* node = (uint8_t*)calloc(1, 0x200);          // the cell's 3D: child 2 is the land node
                *(void***)(node + 0x128) = children;
                *(uint16_t*)(node + 0x132) = 4;
                uint8_t* loaded = (uint8_t*)calloc(1, 0x300);
                *(void**)(loaded + 0x1c0) = node;
                uint8_t* fakeCell = (uint8_t*)calloc(1, 0x200);
                *(void**)(fakeCell + 0xd0) = loaded;
                fakeCell[0x44] = 3;                                  // loaded, not attached: the usual state here
                uint8_t* land = (uint8_t*)calloc(1, 0x100);
                *(void**)(land + 0x30) = fakeCell;
                typedef void (*Attach_t)(void*);
                Attach_t attach = (Attach_t)(g_thunks + 0x200);
                typedef long (*Cnt2_t)();
                Cnt2_t landCnt = (Cnt2_t)GetProcAddress(dll, "MM_TestLandDynamic");
                auto run = [&](uint32_t landId, uint32_t cellId, uint32_t landFlags) {
                    memset(&g_vis, 0, sizeof(g_vis));
                    *(uint32_t*)(land + 0x14) = landId; *(uint32_t*)(fakeCell + 0x14) = cellId; *(uint32_t*)(land + 0x28) = landFlags;
                    attach(land);
                };
                run(0xFD010802, 0xFD010801, 0);
                Check("terrain: medium LAND is registered as dynamic", g_vis.dynObj == landNode && g_vis.dynData == visData, 1);
                Check("terrain: medium LAND is kept out of the map", g_vis.mapId, 0);
                Check("terrain: medium LAND's callback is keyed by its node", g_vis.cbObj == landNode && g_vis.cbCell == fakeCell && g_vis.cbId == 0, 1);
                run(0xFF000900, 0xFD010801, 0x400);                  // no LAND record: the cell's ID is used
                Check("terrain: LAND under a medium cell's ID is registered as dynamic", g_vis.dynObj == landNode && g_vis.cbObj == landNode, 1);
                Check("terrain: counter +2", landCnt(), 2);
                run(0x2A000802, 0x2A000801, 0);
                Check("terrain: full LAND goes in the map as before", g_vis.mapId == 0x2A000802 && g_vis.mapObj == landNode && !g_vis.dynObj, 1);
                Check("terrain: full LAND's callback is keyed by its ID", g_vis.cbId == 0x2A000802 && g_vis.cbCell == fakeCell && !g_vis.cbObj, 1);
                run(0xFE012802, 0xFE012801, 0);
                Check("terrain: light LAND goes in the map as before", g_vis.mapId == 0xFE012802 && g_vis.cbId == 0xFE012802 && !g_vis.dynObj, 1);
                *(uint16_t*)(node + 0x132) = 0;                      // no land node
                run(0xFD010802, 0xFD010801, 0);
                Check("terrain: medium LAND without a node: nothing registered", !g_vis.dynObj && !g_vis.cbObj && !g_vis.cbId, 1);
                *(void**)A(0x1458d0aa8) = keepData;
                memcpy((void*)A(0x1403a1a5e), keep[4], 14);
                for (int i = 0; i < 4; i++) memcpy((void*)A(fns[i]), keep[i], 14);
            }
        }
    }

    // 16b. A cell's own previs references (its XPRI list) in a medium plugin: the previs map never has them, so the game's
    // TESObjectREFR::RegisterWithPrecomputedVisibility (0x140401640) must register them as dynamic objects, or they are
    // not drawn. Runs the whole function with stand-ins for what it calls
    {
        static const uint64_t fns[7] = {0x140401550, 0x1400f73a0, 0x1400436a0, 0x1427b0320, 0x14040ee40, 0x1427af460, 0x142809160};
        void* fakes[7] = {(void*)&FakeUsesStatic, (void*)&FakeCellLoaded, (void*)&FakeExtraByType, (void*)&FakeSetDoorOpen,
                          (void*)&FakeIsMarker, (void*)&FakeRegisterDynamic, (void*)&FakeUpdateMap};
        uint8_t keep[7][14];
        for (int i = 0; i < 7; i++) { memcpy(keep[i], (void*)A(fns[i]), 14); AbsJmpAt((uint8_t*)A(fns[i]), fakes[i]); }
        static void* refVtable[0x100];
        static void* playerVtable[0x100];
        refVtable[0x460 / 8] = (void*)&FakeRef3D;
        playerVtable[0x458 / 8] = (void*)&FakePlayer3D;
        static void* player[4];
        player[0] = playerVtable;
        static uint8_t refObj[0x200], base[0x40], node3D[0x200], visData[64];
        *(void**)refObj = refVtable;
        *(void**)(refObj + 0xb8) = (void*)1;
        *(void**)(refObj + 0xe0) = base;
        *(void**)(refObj + 0x100) = (void*)1;
        base[0x1a] = 0x24;                                   // a static
        g_reg.node = node3D;
        void* keepPlayer = *(void**)A(0x145aa4388);
        void* keepData = *(void**)A(0x1458d0aa8);
        *(void**)A(0x145aa4388) = player;
        *(void**)A(0x1458d0aa8) = visData;
        auto run = [&](uint32_t id, bool isStatic, bool door) {
            memset(&g_vis, 0, sizeof(g_vis));
            g_reg.isStatic = isStatic; g_reg.door = door; g_reg.doorId = 0; g_reg.doorCalls = 0;
            *(uint32_t*)(refObj + 0x14) = id;
            ((void (*)(void*))A(0x140401640))(refObj);
        };
        run(0xFD01F00D, true, false);
        Check("previs refs: a medium static is registered as dynamic", g_vis.dynObj == node3D && g_vis.dynData == visData, 1);
        Check("previs refs: ... and no door is recorded for it", g_reg.doorCalls, 0);
        run(0xFD01D00D, true, true);
        Check("previs refs: a medium door is registered as dynamic", g_vis.dynObj == node3D, 1);
        Check("previs refs: ... and still recorded as closed, once", g_reg.doorId == 0xFD01D00D && g_reg.doorCalls == 1, 1);
        run(0xFD01F00D, false, true);
        Check("previs refs: a loose medium reference: as before", g_vis.dynObj == node3D && g_reg.doorCalls == 0, 1);
        for (uint32_t id : {0x0001F4DAu, 0x2A000801u, 0xFE012ABCu, 0xFF000ABCu}) {
            run(id, true, true);
            Check("previs refs: other static references are left to the map, as before", !g_vis.dynObj && g_reg.doorId == id && g_reg.doorCalls == 1, 1);
            run(id, false, false);
            Check("previs refs: other loose references: dynamic, as before", g_vis.dynObj == node3D && g_vis.mapId == id && g_reg.doorCalls == 0, 1);
        }
        *(void**)A(0x145aa4388) = keepPlayer;
        *(void**)A(0x1458d0aa8) = keepData;
        for (int i = 0; i < 7; i++) memcpy((void*)A(fns[i]), keep[i], 14);
    }

    // 18. Save companion file (<save>.fos.mm); the live medium list is [MediumTwo.esm]
    {
        typedef void (*Str_t)(const char*);
        typedef int (*Read_t)(const char*);
        Str_t setDir = (Str_t)GetProcAddress(dll, "MM_TestSetMyGamesDir");
        Str_t writeList = (Str_t)GetProcAddress(dll, "MM_TestWriteSaveList");
        Read_t readList = (Read_t)GetProcAddress(dll, "MM_TestReadSaveList");
        std::string dir = std::string(argv[3]) + "\\";
        CreateDirectoryA((dir + "Saves").c_str(), NULL);
        setDir(dir.c_str());
        std::string file = dir + "Saves\\Test.fos.mm", temp = file + ".tmp";
        auto put = [&](const char* text) { FILE* w = fopen(file.c_str(), "wb"); fputs(text, w); fclose(w); };
        auto exists = [](const std::string& p) { return GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES; };
        DeleteFileA(file.c_str());
        Check("save list: no file", readList("Test"), (uint64_t)-1);
        writeList("Test");
        Check("save list: written and read back, 1 name", readList("Test"), 1);
        Check("save list: FD00F00D -> MediumTwo, FD00F00D", convert(&save, 0xFD00F00D), 0xFD00F00D);
        Check("save list: no temporary file left", exists(temp), 0);
        put("MediumMasters 2 2\nMediumOne.esp\nMediumTwo.esm\nend\n");
        Check("save list: complete list of 2", readList("Test"), 2);
        Check("save list: FD01F00D -> MediumTwo by name, now FD00F00D", convert(&save, 0xFD01F00D), 0xFD00F00D);
        put("MediumMasters 2 2\nMediumTwo.esm\n");
        Check("save list: cut after a line -> not used", readList("Test"), (uint64_t)-1);
        put("MediumMasters 2 2\nMediumTwo.esm\nMediumOne.esp\n");
        Check("save list: no end line -> not used", readList("Test"), (uint64_t)-1);
        put("");
        Check("save list: empty file -> not used", readList("Test"), (uint64_t)-1);
        put("MediumTwo.esm\r\nMediumOne.esp\r\n");
        Check("save list: beta 1 format still read", readList("Test"), 2);
        put("MediumTwo.esm\r\nMediumOn");
        Check("save list: beta 1 format, cut -> not used", readList("Test"), (uint64_t)-1);
        // The list in F4SE's co-save (<save>.f4se), written by the DLL's own callback into F4SE 0.6.23's file layout
        std::string co = dir + "Saves\\Test.f4se";
        typedef void (*F4SESave_t)(bool (*)(uint32_t, uint32_t, const void*, uint32_t));
        static uint32_t recType, recVersion;
        static std::string recData;
        recType = 0;
        ((F4SESave_t)GetProcAddress(dll, "MM_TestF4SESave"))([](uint32_t type, uint32_t version, const void* buf, uint32_t length) {
            recType = type;
            recVersion = version;
            recData.assign((const char*)buf, length);
            return true;
        });
        Check("co-save: record type MLST, version 1", recType == 0x4D4C5354 && recVersion == 1, 1);
        Check("co-save: record is the full list", recData == "MediumMasters 2 1\nMediumTwo.esm\nend\n", 1);
        auto u32 = [](std::string& o, uint32_t v) { o.append((const char*)&v, 4); };
        auto chunk = [&](uint32_t type, uint32_t version, const std::string& data) {
            std::string o;
            u32(o, type); u32(o, version); u32(o, (uint32_t)data.size());
            return o + data;
        };
        auto plugin = [&](uint32_t uid, uint32_t chunks, const std::string& data) {
            std::string o;
            u32(o, uid); u32(o, chunks); u32(o, (uint32_t)data.size());
            return o + data;
        };
        auto coSave = [&](const std::string& plugins, size_t cut = 0) {
            std::string o = "F4SE";
            u32(o, 1); u32(o, 0x00060170); u32(o, 0x010A0A30); u32(o, 2);
            o += plugins;
            o.resize(o.size() - cut);
            FILE* w = fopen(co.c_str(), "wb");
            fwrite(o.data(), 1, o.size(), w);
            fclose(w);
        };
        const uint32_t kUid = 0x4D4D6173, kList = 0x4D4C5354;
        std::string other = plugin(0, 2, chunk(1, 1, std::string(5000, 'x')) + chunk(kList, 1, "not ours"));
        std::string two = "MediumMasters 2 2\nMediumOne.esp\nMediumTwo.esm\nend\n";
        DeleteFileA(file.c_str());
        coSave(other + plugin(kUid, 1, chunk(recType, recVersion, recData)));
        Check("co-save: list read without a .fos.mm", readList("Test"), 1);
        coSave(other + plugin(kUid, 2, chunk(7, 1, "abc") + chunk(kList, 1, two)) + other);
        Check("co-save: list after another record, 2 names", readList("Test"), 2);
        Check("co-save: FD01F00D -> MediumTwo by name, now FD00F00D", convert(&save, 0xFD01F00D), 0xFD00F00D);
        put("MediumMasters 2 1\nMediumTwo.esm\nend\n");
        Check("co-save: preferred to a different .fos.mm when the save can't be read", readList("Test"), 2);
        // The two lists differ: the save's own light-array list decides which one is the save's
        std::string fos = dir + "Saves\\Test.fos";
        auto str = [](std::string& o, const std::string& t) {
            uint16_t n = (uint16_t)t.size();
            o.append((const char*)&n, 2);
            o += t;
        };
        auto putFos = [&](const std::vector<std::string>& smallNames, uint8_t version = 68, size_t cut = 0) {
            std::string info(1, '\x02');
            str(info, "Fallout4.esm");
            str(info, "FullPlugin.esp");
            uint16_t n = (uint16_t)smallNames.size();
            info.append((const char*)&n, 2);
            for (const std::string& t : smallNames) str(info, t);
            std::string o = "FO4_SAVEGAME";
            u32(o, 20); u32(o, 15); u32(o, 1); u32(o, 0);          // header: version, save number, ...
            u32(o, 4); u32(o, 2);                                  // ... screenshot width and height
            o.append(4 * 2 * 4, 'p');
            o += (char)version;
            str(o, "1.10.163.0");
            u32(o, (uint32_t)info.size());
            o += info;
            o.resize(o.size() - cut);
            FILE* w = fopen(fos.c_str(), "wb");
            fwrite(o.data(), 1, o.size(), w);
            fclose(w);
        };
        auto putCo = [&](const char* list) { coSave(other + plugin(kUid, 1, chunk(kList, 1, list))); };
        const char* oneTwo = "MediumMasters 2 2\nMediumOne.esp\nMediumTwo.esm\nend\n";
        const char* twoOne = "MediumMasters 2 2\nMediumTwo.esm\nMediumOne.esp\nend\n";
        // FD00F00D belongs to the first name of the list in use; only MediumTwo.esm is loaded as a medium
        putCo(oneTwo); put(twoOne);
        putFos({"LightPlugin.esp", "mediumtwo.esm", "MediumOne.esp"});
        Check("both lists: an old co-save in the wrong order loses to the .fos.mm", readList("Test") == 2 && convert(&save, 0xFD00F00D) == 0xFD00F00D, 1);
        putCo(twoOne); put(oneTwo);
        Check("both lists: an old .fos.mm in the wrong order loses to the co-save", readList("Test") == 2 && convert(&save, 0xFD00F00D) == 0xFD00F00D, 1);
        putCo("MediumMasters 2 1\nMediumTwo.esm\nend\n"); put(twoOne);
        Check("both lists: an old co-save without the newest plugin loses", readList("Test"), 2);
        putCo(twoOne); put("MediumMasters 2 1\nMediumTwo.esm\nend\n");
        Check("both lists: an old .fos.mm without the newest plugin loses", readList("Test"), 2);
        putCo(twoOne); put("MediumMasters 2 1\nMediumTwo.esm\nend\n");
        putFos({"LightPlugin.esp", "MediumTwo.esm"});
        Check("both lists: an old co-save with a plugin the save doesn't have loses", readList("Test"), 1);
        putCo("MediumMasters 2 1\nMediumTwo.esm\nend\n"); put("MediumMasters 2 2\nLightPlugin.esp\nMediumTwo.esm\nend\n");
        Check("both lists: a .fos.mm that also names a plugin that was light in the save loses", readList("Test"), 1);
        putCo(oneTwo); put("MediumMasters 2 1\nMediumTwo.esm\nend\n");
        putFos({"LightPlugin.esp"});
        Check("both lists: neither fits the save -> no list", readList("Test"), (uint64_t)-1);
        putFos({"MediumTwo.esm"}, 67);
        Check("both lists: save of an older format -> co-save", readList("Test"), 2);
        putFos({"MediumTwo.esm"}, 68, 3);
        Check("both lists: save cut short -> co-save", readList("Test"), 2);
        // Audit of the Skyrim port, BUG-02: M0 (here MediumOne.esp) went from medium to light, so it is before another light
        // plugin in the save; the old co-save's list has both names in order, but the save's mediums are at the end
        putCo(oneTwo); put("MediumMasters 2 1\nMediumTwo.esm\nend\n");
        putFos({"MediumOne.esp", "LightPlugin.esp", "MediumTwo.esm"});
        Check("both lists: an old co-save with a plugin that is light now loses", readList("Test") == 1 && convert(&save, 0xFD00F00D) == 0xFD00F00D, 1);
        put(oneTwo); putCo("MediumMasters 2 1\nMediumTwo.esm\nend\n");
        Check("both lists: the same the other way round", readList("Test") == 1 && convert(&save, 0xFD00F00D) == 0xFD00F00D, 1);
        // A save of beta 4 or older has medium and light plugins mixed: a list that isn't at the end still counts
        putCo(oneTwo); put(twoOne);
        putFos({"MediumOne.esp", "MediumTwo.esm", "LightPlugin.esp"});
        Check("both lists: save of beta 4 or older, light plugin last", readList("Test") == 2 && convert(&save, 0xFD01F00D) == 0xFD00F00D, 1);
        // BUG-03: only one list, left by another save
        coSave(other); put("MediumMasters 2 1\nMediumTwo.esm\nend\n");
        putFos({"LightPlugin.esp"});
        Check("one list: a .fos.mm that doesn't fit the save is not used", readList("Test"), (uint64_t)-1);
        putFos({"LightPlugin.esp", "MediumTwo.esm"});
        Check("one list: a .fos.mm that fits is used", readList("Test"), 1);
        putFos({"MediumTwo.esm", "LightPlugin.esp"});
        Check("one list: so is one of a save of beta 4 or older", readList("Test"), 1);
        DeleteFileA(file.c_str());
        putCo(oneTwo); putFos({"LightPlugin.esp"});
        Check("one list: a co-save list that doesn't fit is not used", readList("Test"), (uint64_t)-1);
        DeleteFileA(fos.c_str());
        put("MediumMasters 2 1\nMediumTwo.esm\nend\n");
        coSave(other);
        Check("co-save: without our record, the .fos.mm is used", readList("Test"), 1);
        DeleteFileA(file.c_str());
        Check("co-save: without our record or .fos.mm: no list", readList("Test"), (uint64_t)-1);
        coSave(other + plugin(kUid, 1, chunk(kList, 1, two)), 5);
        Check("co-save: cut short -> not used", readList("Test"), (uint64_t)-1);
        coSave(other + plugin(kUid, 1, chunk(kList, 1, two.substr(0, 30))));
        Check("co-save: incomplete list -> not used", readList("Test"), (uint64_t)-1);
        coSave(other + plugin(kUid, 1, chunk(kList, 2, two)));
        Check("co-save: unknown record version -> not used", readList("Test"), (uint64_t)-1);
        coSave(std::string("\x01\x02\x03", 3));
        Check("co-save: nothing but a stub -> not used", readList("Test"), (uint64_t)-1);
        DeleteFileA(co.c_str());
        // F4SE's messages with a save name: 4 PreSaveGame, 2 PreLoadGame, 3 PostLoadGame, 6 DeleteGame
        char saveName[] = "Test";
        Coll* const kept = *(Coll**)A(0x145a73360);
        *(Coll**)A(0x145a73360) = &save;
        DeleteFileA(file.c_str());
        message(4, saveName);
        Check("messages: PreSaveGame writes the .fos.mm", exists(file), 1);
        put("MediumMasters 2 2\nMediumOne.esp\nMediumTwo.esm\nend\n");
        message(2, saveName);
        Check("messages: PreLoadGame reads the save's list", convert(&save, 0xFD01F00D), 0xFD00F00D);
        message(3, nullptr);
        message(6, saveName);
        Check("messages: DeleteGame removes the .fos.mm", exists(file), 0);
        *(Coll**)A(0x145a73360) = kept;
        CreateDirectoryA(temp.c_str(), NULL);   // makes the write fail
        put("MediumOne.esp\r\n");
        writeList("Test");
        Check("save list: failed write removes the older list", exists(file), 0);
        RemoveDirectoryA(temp.c_str());
        setSaveNames(nullptr, 0);
    }

    // 19. F4SE's serialization interface, with a stand-in F4SE module (test/fake_f4se.cpp)
    {
        std::string path = argv[2];
        path = path.substr(0, path.find_last_of("\\/") + 1) + "f4se_1_10_163_fake.dll";
        HMODULE fake = LoadLibraryA(path.c_str());
        Check("F4SE interface: stand-in module loaded", fake != nullptr, 1);
        if (fake) {
            struct State { uint32_t uidPlugin, uid, savePlugin, wrong, type, version, length; char data[4096]; };
            struct Ser {
                uint32_t version;
                void* fns[10];
                bool (*ResolveHandle)(uint64_t, uint64_t*);
                bool (*ResolveFormId)(uint32_t, uint32_t*);
            };
            Ser* ser = ((Ser * (*)()) GetProcAddress(fake, "Fake_Serialization"))();
            State* st = ((State * (*)()) GetProcAddress(fake, "Fake_State"))();
            void* iface = ((void* (*)())GetProcAddress(fake, "Fake_Interface"))();
            void* fns[10];
            memcpy(fns, ser->fns, sizeof(fns));
            // Another plugin has replaced ResolveFormId before us: it is left alone, and the co-save list is still written
            auto f4seResolve = ser->ResolveFormId;
            bool (*otherResolve)(uint32_t, uint32_t*) = [](uint32_t, uint32_t*) { return false; };
            ser->ResolveFormId = otherResolve;
            ((void (*)(void*, uint32_t))GetProcAddress(dll, "MM_TestHookSerialization"))(iface, 5);
            Check("F4SE interface: ResolveFormId of another plugin is left alone", ser->ResolveFormId == otherResolve, 1);
            Check("F4SE interface: the co-save list doesn't depend on ResolveFormId", st->savePlugin == 5 && st->uid == 0x4D4D6173, 1);
            ser->ResolveFormId = f4seResolve;
            memset(st, 0, sizeof(*st));
            ((void (*)(void*, uint32_t))GetProcAddress(dll, "MM_TestHookSerialization"))(iface, 5);
            Check("F4SE interface: unique ID set for our plugin", st->uid == 0x4D4D6173 && st->uidPlugin == 5, 1);
            Check("F4SE interface: save callback set for our plugin", st->savePlugin, 5);
            Check("F4SE interface: no other function called or replaced",
                  st->wrong == 0 && memcmp(fns, ser->fns, sizeof(fns)) == 0, 1);
            bool saved = ((bool (*)())GetProcAddress(fake, "Fake_Save"))();
            Check("F4SE interface: the callback writes the list", saved && std::string(st->data, st->length) ==
                  "MediumMasters 2 1\nMediumTwo.esm\nend\n", 1);
            uint32_t id = 0;
            Check("F4SE interface: full ID still goes to F4SE", ser->ResolveFormId(0x03001234, &id) ? id : 0, 0x03101234);
            Check("F4SE interface: light ID still goes to F4SE", ser->ResolveFormId(0xFE012ABC, &id) ? id : 0, 0xFE112ABC);
            id = 0;
            Check("F4SE interface: medium ID is ours", ser->ResolveFormId(0xFD00F00D, &id) ? id : 0, 0xFD00F00D);
            uint64_t h = 0;
            Check("F4SE interface: medium handle is ours", ser->ResolveHandle(0x12345678FD00F00DULL, &h) ? h : 0, 0x12345678FD00F00DULL);
            Check("F4SE interface: other handles still go to F4SE", ser->ResolveHandle(0x0000000003001234ULL, &h) ? h : 0, 0x1000003001234ULL);
        }
    }

    // 17. Integrity check: overwrite one byte of a core patch, and one of a deferred patch
    {
        TestCheck_t warnings = (TestCheck_t)GetProcAddress(dll, "MM_TestWarnings");
        auto broken = [&](uint64_t va) {
            uint8_t* at = (uint8_t*)A(va);
            uint8_t keep = *at;
            *at ^= 0x55;
            int n = checkIntact();
            *at = keep;
            return n;
        };
        Check("integrity: all patches intact", checkIntact(), 0);
        Check("integrity: an overwritten deferred patch is found", broken(0x14036a263), 1);
        Check("integrity: it gives no message box", warnings(), 0);
        if (!geomClash) Check("integrity: an overwritten FaceGeom name site is found", broken(0x1405b9004), 1);
        Check("integrity: that gives no message box either", warnings(), 0);
        Check("integrity: an achievements patch that ran later is fine", broken(0x140117d64), 0);
        Check("integrity: that gives no message box either", warnings(), 0);
        Check("integrity: an overwritten core patch is found", broken(0x1403ed60e), 1);
        Check("integrity: it gives a message box", warnings(), 1);
        Check("integrity: another one is found", broken(0x1401158e3), 1);
        Check("integrity: only one message box in a session", warnings(), 1);
        Check("integrity: intact again", checkIntact(), 0);
    }

    // 19. 254 full plugins and medium ones: slot FD is taken twice. Said on screen, once, and only when there are mediums
    {
        TestCheck_t warnings = (TestCheck_t)GetProcAddress(dll, "MM_TestWarnings");
        void (*full254)() = (void (*)())GetProcAddress(dll, "MM_TestCheckFullSlots");
        static void* many[254];
        for (void*& f : many) f = full;
        int before = warnings();
        live->files = many; live->fsize = 253;
        full254();
        Check("full slots: 253 full plugins and a medium one: no message", warnings() - before, 0);
        live->fsize = 254;
        full254();
        Check("full slots: 254 full plugins and a medium one: message box", warnings() - before, 1);
        live->files = files; live->fsize = 4;
    }

    // 20. Scripts that work out form IDs, through the two functions the game gives its scripts. The arithmetic is the one of
    // a real mod: found = GetForm(self.GetFormID() - 32884A + id), and GetFormFromFile only if that finds nothing
    {
        typedef uint32_t (*ScriptID_t)(void*, uint32_t, void*);
        typedef void* (*ScriptForm_t)(void*, uint32_t, void*, uint32_t);
        ScriptID_t getID = (ScriptID_t)A(0x1413ee8c0);
        ScriptForm_t getForm = (ScriptForm_t)A(0x1413c5850);
        TestCheck_t fixedCount = (TestCheck_t)GetProcAddress(dll, "MM_TestScriptIDsFixed");
        auto message = (void (*)(uint32_t, void*))GetProcAddress(dll, "MM_TestMessage");
        uint8_t saved[14];
        memcpy(saved, (void*)A(0x140152c90), 14);
        AbsJmpAt((uint8_t*)A(0x140152c90), (void*)&FakeScriptForm);
        while (mediumCount() < 0x18) addCompiled(dh, MakeFile(("More" + std::to_string(mediumCount()) + ".esp").c_str(), 0x400, 0xFF, 0));
        struct Form { uint8_t b[0x20]; Form(uint32_t id) { memset(b, 0, sizeof(b)); *(uint32_t*)(b + 0x14) = id; } };
        uint32_t stack = 5000;
        // What the script gets for `id`, in the plugin at `m`
        auto local = [&](uint32_t m, uint32_t id) {
            Form self(0xFD00884A | m << 16);
            stack++;
            return (uint64_t)(uintptr_t)getForm(nullptr, stack, nullptr, getID(nullptr, stack, &self) - 0x32884A + id);
        };
        g_scriptForms = {0xFD1715A5, 0xFD0115A5, 0xFD171234, 0xFD0215A5, 0xFD051111, 0xFD171111, 0x03001111, 0xFE012345, 0xFD172345};
        Check("script IDs: own ID with the same upper digits", local(0x17, 0x321234), 0xFD171234);
        Check("script IDs: ... needs no help", fixedCount(), 0);
        Check("script IDs: 1C15A5 from plugin 17 isn't plugin 01's", local(0x17, 0x1C15A5), 0xFD1715A5);
        Check("script IDs: ... counted", fixedCount(), 1);
        Check("script IDs: 1C15A5 from plugin 02, below slot FD", local(0x02, 0x1C15A5), 0xFD0215A5);
        Check("script IDs: no such record in the plugin: as before", local(0x03, 0x1C15A5), 0);
        g_scriptForms.erase(0xFD0115A5);
        Check("script IDs: and where the other plugin has none", local(0x17, 0x1C15A5), 0xFD1715A5);
        g_scriptForms.insert(0xFD0115A5);

        Form self(0xFD17884A), other(0xFD051111), sibling(0xFD052222), full(0x03001111);
        stack++;
        getID(nullptr, stack, &self);
        Check("script IDs: a full plugin's ID is left alone", (uintptr_t)getForm(nullptr, stack, nullptr, 0x03001111), 0x03001111);
        Check("script IDs: a light plugin's record is left alone", (uintptr_t)getForm(nullptr, stack, nullptr, 0xFE012345), 0xFE012345);
        stack++;
        getID(nullptr, stack, &sibling); getID(nullptr, stack, &self);
        Check("script IDs: worked out from another plugin's form: stays there", (uintptr_t)getForm(nullptr, stack, nullptr, 0xFD051111), 0xFD051111);
        stack++;
        getID(nullptr, 77, &other);       // somebody kept this one
        getID(nullptr, stack, &self);
        Check("script IDs: an ID that GetFormID gave out is left alone", (uintptr_t)getForm(nullptr, stack, nullptr, 0xFD051111), 0xFD051111);
        stack++;
        Check("script IDs: a stack that asked no ID is left alone", (uintptr_t)getForm(nullptr, stack, nullptr, 0xFD0115A5), 0xFD0115A5);
        getID(nullptr, stack, &full);
        Check("script IDs: ... nor one that asked a full plugin's", (uintptr_t)getForm(nullptr, stack, nullptr, 0xFD0115A5), 0xFD0115A5);
        Check("script IDs: GetFormID gives the form's ID", getID(nullptr, stack, &full), 0x03001111);
        getID(nullptr, 6000, &self);
        Check("script IDs: another stack's ID doesn't count", (uintptr_t)getForm(nullptr, 6000 + 1024, nullptr, 0xFD0115A5), 0xFD0115A5);
        Check("script IDs: its own does", (uintptr_t)getForm(nullptr, 6000, nullptr, 0xFD0115A5), 0xFD1715A5);
        message(2, nullptr);
        Check("script IDs: forgotten when a save loads", (uintptr_t)getForm(nullptr, 6000, nullptr, 0xFD0115A5), 0xFD0115A5);
        message(3, nullptr);
        memcpy((void*)A(0x140152c90), saved, 14);
    }

    // 21. 254 full plugins and no medium ones: slot FD is the last full plugin's, and its records are treated as a full
    // plugin's. Through the game's own code that empties the lists and adds a plugin
    {
        TestIsSmall_t adds = isSmall;
        uint8_t saved[14];
        memcpy(saved, (void*)A(0x141b107a0), 14);
        AbsJmpAt((uint8_t*)A(0x141b107a0), (void*)&FakeDoorHash);
        auto filed = [](uint32_t id) { g_doorKey = 0; ((void (*)(uint32_t, uint8_t))A(0x1427b0320))(id, 1); return g_doorKey; };
        auto check = [&](const char* when, bool medium) {
            auto say = [&](const char* what) { static std::string t; t = std::string("slot FD, ") + when + ": " + what; return t.c_str(); };
            Check(say("previs door key"), filed(0xFD12F00D), medium ? 0xFE00F00D : 0xFE12F00D);
            Check(say("previs file name"), ecxThunk(0xFD12F00D, previs), medium ? 0xF00D : 0x12F00D);
            setScope(true);
            Check(say("terrain label 0112F00D"), label(0xFD12F00D, 0x0112F00D), !medium);
            Check(say("terrain label 0100F00D"), label(0xFD12F00D, 0x0100F00D), medium);
            setScope(false);
            if (!visClash) {
                uint8_t keep6[6];
                memcpy(keep6, (void*)A(0x142809160), 6);
                memcpy((void*)A(0x142809160), "\xB8\x78\x56\x34\x12\xC3", 6);
                uint32_t r = ((uint32_t (*)(uint32_t, void*))CallTarget(0x1404017fa))(0xFD12F00D, nullptr);
                Check(say("in the previs object map"), r == 0x12345678, !medium);
                memcpy((void*)A(0x142809160), keep6, 6);
            }
            uint32_t cdx = ecxThunk(0xFD12F00D, CallTarget(0x14035df3d));
            Check(say(".cdx cell ID keeps"), cdx, medium ? 0xFD120000 : 0xFD000000);
        };
        check("medium plugins loaded", true);
        g.r14 = (uint64_t)dh; g.target = CallTarget(0x1401179fe);
{
            uint8_t keep[14];
            memcpy(keep, (void*)A(0x140133420), 14);
            AbsJmpAt((uint8_t*)A(0x140133420), (const void*)&FakeClose);
            ((void (*)(Regs*))(thunkPage))(&g);
            memcpy((void*)A(0x140133420), keep, 14);
        }
        Check("slot FD: the medium list is empty", mediumCount(), 0);
        check("lists emptied, before they are filled again", true);
        static void* many[254];
        for (void*& f : many) f = full;
        live->files = many;
        live->fsize = 252; adds(full);
        check("253rd full plugin added", true);
        live->fsize = 253; adds(full); live->fsize = 254;
        check("254th full plugin added", false);
        adds(light);
        check("... and a light one after it", false);
        addCompiled(dh, m1);
        check("... and a medium one (which gives a warning)", true);
        live->files = files; live->fsize = 4;
        memcpy((void*)A(0x141b107a0), saved, 14);
    }

    printf(g_fail ? "%d FAILED\n" : "ALL PASSED\n", g_fail);
    return g_fail ? 1 : 0;
}
