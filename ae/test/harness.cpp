// Test harness for the AE plugin (runs on Windows or under Wine): maps Fallout4.exe 1.11.240 twice, lets the MediumMasters test
// build patch one copy, and runs the same pieces of game code in both with made-up plugins. For full and light plugins every
// nonvolatile register, the stack and the registers the game uses next must come out the same; for medium ones the results
// are checked. No game state is needed: the few functions the code calls are replaced in both copies.
//   harness.exe <Fallout4.exe 1.11.240> <MediumMasters_test.dll> <output folder> [coreclash|optclash|lateclash] [base address]
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <set>
#include <vector>

static uint8_t* g_new;   // patched
static uint8_t* g_old;   // as shipped
static int g_fail = 0, g_pass = 0;
static void Check(const std::string& what, uint64_t got, uint64_t want) {
    bool ok = got == want;
    ok ? g_pass++ : g_fail++;
    printf("%s %-78s got %llX want %llX\n", ok ? "PASS" : "FAIL", what.c_str(), (unsigned long long)got, (unsigned long long)want);
}

// ---- running a piece of code: all registers in, all registers out
struct Regs { uint64_t rax, rcx, rdx, rbx, rsp, rbp, rsi, rdi, r8, r9, r10, r11, r12, r13, r14, r15; };
extern "C" { Regs g_in, g_out; uint64_t g_host, g_target; uint32_t g_exit; void RunGuest(); void GuestExit(); }
__asm__(R"(
.intel_syntax noprefix
.globl RunGuest
RunGuest:
  push rbx; push rbp; push rsi; push rdi; push r12; push r13; push r14; push r15; sub rsp, 8
  mov [rip+g_host], rsp
  mov rax, [rip+g_in]; mov rcx, [rip+g_in+8]; mov rdx, [rip+g_in+16]; mov rbx, [rip+g_in+24]
  mov rsp, [rip+g_in+32]; mov rbp, [rip+g_in+40]; mov rsi, [rip+g_in+48]; mov rdi, [rip+g_in+56]
  mov r8, [rip+g_in+64]; mov r9, [rip+g_in+72]; mov r10, [rip+g_in+80]; mov r11, [rip+g_in+88]
  mov r12, [rip+g_in+96]; mov r13, [rip+g_in+104]; mov r14, [rip+g_in+112]; mov r15, [rip+g_in+120]
  jmp qword ptr [rip+g_target]
.globl GuestExit
GuestExit:
  mov [rip+g_out], rax; mov [rip+g_out+8], rcx; mov [rip+g_out+16], rdx; mov [rip+g_out+24], rbx
  mov [rip+g_out+32], rsp; mov [rip+g_out+40], rbp; mov [rip+g_out+48], rsi; mov [rip+g_out+56], rdi
  mov [rip+g_out+64], r8; mov [rip+g_out+72], r9; mov [rip+g_out+80], r10; mov [rip+g_out+88], r11
  mov [rip+g_out+96], r12; mov [rip+g_out+104], r13; mov [rip+g_out+112], r14; mov [rip+g_out+120], r15
  mov rsp, [rip+g_host]; cld
  add rsp, 8; pop r15; pop r14; pop r13; pop r12; pop rdi; pop rsi; pop rbp; pop rbx
  ret
.att_syntax
)");
static uint8_t* Near(uint8_t* image) {   // a page the image's rel32 jumps reach
    for (uint8_t* a = image + 0x4800000; a < image + 0x40000000; a += 0x10000)
        if (void* p = VirtualAlloc(a, 0x1000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE)) return (uint8_t*)p;
    printf("no page near the image\n"); exit(2);
}
static uint8_t *g_nearNew, *g_nearOld;
static void AbsJmp(uint8_t* p, const void* to) { uint8_t j[14] = {0xFF, 0x25}; memcpy(j + 6, &to, 8); memcpy(p, j, 14); }
static void Fake(uint32_t rva, const void* to) { AbsJmp(g_new + rva, to); AbsJmp(g_old + rva, to); }
static uint8_t* ExitStub(uint8_t* image, int k) {   // mov dword [g_exit], k (through an address on the page); jmp GuestExit
    uint8_t* p = (image == g_new ? g_nearNew : g_nearOld) + k * 0x30;
    // push rax; mov rax, &g_exit; mov dword [rax], k; pop rax; jmp GuestExit
    uint8_t c[] = {0x50, 0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xC7, 0x00, (uint8_t)k, 0, 0, 0, 0x58};
    uint32_t* e = &g_exit; memcpy(c + 3, &e, 8);
    memcpy(p, c, sizeof(c)); AbsJmp(p + sizeof(c), (void*)&GuestExit);
    return p;
}
alignas(16) static uint8_t g_stack[0x8000];
static uint64_t SP() { return (uint64_t)g_stack + 0x4000; }
typedef std::vector<uint32_t> Exits;
// Runs from rva until one of the exits; retExit: the return address at [rsp + retAt] is an exit too (its number is 15)
static int Run(uint8_t* image, uint32_t rva, const Exits& exits, const Regs& in, const std::function<void(uint8_t*)>& stack = {}, int retAt = -1) {
    memset(g_stack, 0xAB, sizeof(g_stack));
    g_in = in; if (!g_in.rsp) g_in.rsp = SP();
    if (stack) stack((uint8_t*)g_in.rsp);
    if (retAt >= 0) *(uint8_t**)(g_in.rsp + retAt) = ExitStub(image, 15);
    std::vector<std::vector<uint8_t>> saved;
    for (size_t k = 0; k < exits.size(); k++) {
        uint8_t* at = image + exits[k]; saved.emplace_back(at, at + 5);
        int32_t d = (int32_t)(ExitStub(image, (int)k) - (at + 5)); at[0] = 0xE9; memcpy(at + 1, &d, 4);
    }
    g_target = (uint64_t)(image + rva); g_exit = 99;
    RunGuest();
    for (size_t k = 0; k < exits.size(); k++) memcpy(image + exits[k], saved[k].data(), 5);
    return (int)g_exit;
}
enum { RAX = 1, RCX = 2, RDX = 4, R8 = 0x100, R9 = 0x200, R10 = 0x400, R11 = 0x800 };
// The same run in both images: exit, nonvolatile registers, stack from rsp up, and the `live` volatile registers must agree.
// Pointers into the image are compared as offsets.
static void Same(const std::string& what, uint32_t rva, const Exits& exits, const Regs& in, uint32_t live,
                 const std::function<void(uint8_t*)>& stack = {}, int retAt = -1, int skipStackAt = -1) {
    int e0 = Run(g_old, rva, exits, in, stack, retAt); Regs a = g_out;
    std::vector<uint8_t> sa((uint8_t*)a.rsp, (uint8_t*)a.rsp + 0x400);
    int e1 = Run(g_new, rva, exits, in, stack, retAt); Regs b = g_out;
    std::string diff;
    if (e0 != e1) diff += " exit";
    static const char* n[] = {"rax","rcx","rdx","rbx","rsp","rbp","rsi","rdi","r8","r9","r10","r11","r12","r13","r14","r15"};
    for (int i = 0; i < 16; i++) {
        bool vol = i <= 2 || (i >= 8 && i <= 11);
        if (vol && !(live >> i & 1)) continue;
        uint64_t x = ((uint64_t*)&a)[i], y = ((uint64_t*)&b)[i];
        if (x - (uint64_t)g_old < 0x4800000) x -= (uint64_t)g_old;
        if (y - (uint64_t)g_new < 0x4800000) y -= (uint64_t)g_new;
        if (x != y) { char s[96]; snprintf(s, sizeof(s), " %s %llX/%llX", n[i], (unsigned long long)x, (unsigned long long)y); diff += s; }
    }
    if (a.rsp == b.rsp)
        for (int i = 0; i < 0x400; i += 8) {
            uint64_t x, y; memcpy(&x, &sa[i], 8); memcpy(&y, (uint8_t*)b.rsp + i, 8);
            if (x - (uint64_t)g_old < 0x5000000) x -= (uint64_t)g_old;
            if (y - (uint64_t)g_new < 0x5000000) y -= (uint64_t)g_new;
            if (x - (uint64_t)g_nearOld < 0x1000) x -= (uint64_t)g_nearOld;
            if (y - (uint64_t)g_nearNew < 0x1000) y -= (uint64_t)g_nearNew;
            if (x != y && i != skipStackAt) { char s[64]; snprintf(s, sizeof(s), " [rsp+%X]", i); diff += s; }
        }
    Check(what + " same as the original" + (diff.empty() ? "" : ":" + diff), diff.empty(), 1);
}
static int RunNew(uint32_t rva, const Exits& exits, const Regs& in, const std::function<void(uint8_t*)>& stack = {}, int retAt = -1) {
    return Run(g_new, rva, exits, in, stack, retAt);
}

// ---- made-up plugins
struct File { alignas(8) uint8_t b[0x400]; };
static File* MakeFile(const char* name, uint32_t flags) {
    File* f = (File*)calloc(1, sizeof(File));
    strcpy((char*)f->b + 0x70, name);
    *(uint32_t*)(f->b + 0x334) = flags; f->b[0x370] = 0xFF;
    return f;
}
struct Coll { File** files; uint32_t fcap, p0, fsize, p1; File** small; uint32_t scap, p2, ssize, p3; };
static uint32_t Usual(File* f, uint32_t id) { return ((uint32_t)f->b[0x370] << 24) + ((uint32_t)*(uint16_t*)(f->b + 0x372) << 12) + id; }

// ---- stand-ins
static File* g_file;                       // what TESForm::GetFile answers
static File* FakeGetFile(void*, int) { return g_file; }
static void* FakeNoForm(uint32_t) { return nullptr; }
static uint64_t FakeFormByID(uint32_t id) { return id; }
static File* FakeTempFile(uint32_t) { return nullptr; }
static std::string g_list;
static bool FakeOpen(File* f, uint32_t, bool) { g_list += std::string((char*)f->b + 0x70) + "|"; return true; }
static void FakeOwned(File* f) { g_list += std::string((char*)f->b + 0x70) + "|"; }
static int64_t g_attached = -1;
static void FakeAttach(void*, void*, uint32_t i) { g_attached = i & 0xFF; }
static uint32_t ArrayAdd(uint32_t* size, void*, uint32_t, uint32_t) { return (*size)++; }    // the arrays have room
struct Buf { uint64_t vt; uint8_t* data; uint32_t cap, size; };
static std::vector<uint8_t> g_buffer(0x10000);
static void BufCtor(Buf* b) { b->data = g_buffer.data(); b->cap = (uint32_t)g_buffer.size(); b->size = 0; }
static void BufString(Buf*, const char* s, uint32_t) { g_list += std::string(s) + "|"; }
static void Nop() {}
// Stand-ins for the calls of TESObjectREFR::RegisterWithPrecomputedVisibility (test 13b)
static struct { bool isStatic, door; uint32_t doorId; int doorCalls; void* node; void* player; } g_reg;
static bool RegStatic(void*, void*) { return g_reg.isStatic; }
static bool RegCellLoaded(void*, void*, bool) { return true; }
static void* RegExtra(void* list, uint8_t type) { return list == (void*)1 && type == 0x6d && g_reg.door ? (void*)1 : nullptr; }
static void RegDoor(uint32_t id, bool open) { g_reg.doorId = id; g_reg.doorCalls += open ? 100 : 1; }
static void* RegNode(void*) { return g_reg.node; }
static void* RegPlayer(void*, bool) { return g_reg.player; }
static void StreamString(void*, const char* s) { g_list += std::string(s) + "|"; }
static int ForEachOne(void*, void*) { return 1; }
struct NameArr { void** data; uint32_t cap, pad, size; };
static bool No() { return false; }
static std::set<uint32_t> g_scriptForms;   // forms by ID, for the script lookups: the "form" is its ID
static void* FakeScriptForm(uint32_t id) { return g_scriptForms.count(id) ? (void*)(uintptr_t)id : nullptr; }
static uint32_t g_mapId; static void* g_mapObj; static void* g_dynObj; static uint32_t g_cbId; static void* g_cbObj;
static void MapUpdate(uint32_t id, void* o) { g_mapId = id; g_mapObj = o; }
static void DynReg(void*, void* o) { g_dynObj = o; }
static void CbId(uint32_t id, void**) { g_cbId = id; }
static void CbObj(void* o, void**) { g_cbObj = o; }
static void* ChildNode(void*, uint32_t c) { return (void*)(uint64_t)(0x7000 + c); }
static uint8_t* g_labelImage; static bool g_labelResult;
static uint8_t g_landForm[0x40];
static bool LandSeek(void*, void*) { g_labelResult = ((bool (*)(void*, uint32_t))(g_labelImage + 0x3135b0))(g_landForm, 0x01000123); return true; }
static uint32_t g_extCount[2]; static int g_extCalls;
static void* ExtCell(uint8_t* dh, const char*, int32_t*, int32_t*) { if (g_extCalls < 2) g_extCount[g_extCalls] = *(uint32_t*)(dh + 0xfd0); return ++g_extCalls == 2 ? (void*)0x1234 : nullptr; }

static uint8_t* Map(const std::vector<uint8_t>& file, uint64_t base) {
    auto* nt = (const IMAGE_NT_HEADERS64*)(file.data() + ((const IMAGE_DOS_HEADER*)file.data())->e_lfanew);
    uint8_t* img = (uint8_t*)VirtualAlloc((void*)base, nt->OptionalHeader.SizeOfImage, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (!img) { printf("cannot map at %llX\n", (unsigned long long)base); exit(2); }
    memcpy(img, file.data(), nt->OptionalHeader.SizeOfHeaders);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++)
        memcpy(img + s[i].VirtualAddress, file.data() + s[i].PointerToRawData, s[i].SizeOfRawData < s[i].Misc.VirtualSize ? s[i].SizeOfRawData : s[i].Misc.VirtualSize);
    int64_t delta = (int64_t)img - (int64_t)nt->OptionalHeader.ImageBase;
    auto dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    for (uint32_t at = 0; delta && at < dir.Size;) {
        auto* b = (IMAGE_BASE_RELOCATION*)(img + dir.VirtualAddress + at);
        if (!b->SizeOfBlock) break;
        auto* e = (uint16_t*)(b + 1);
        for (size_t i = 0; i < (b->SizeOfBlock - 8) / 2; i++)
            if (e[i] >> 12 == IMAGE_REL_BASED_DIR64) *(uint64_t*)(img + b->VirtualAddress + (e[i] & 0xFFF)) += delta;
        at += b->SizeOfBlock;
    }
    return img;
}

// lateclash: what a plugin that loads after this one changes. A terrain call becomes a jump, the call that asks about a
// previs reference goes elsewhere, a previs map call and the door key are other code, GetFormID becomes a jump
static const struct { uint32_t at; uint8_t to; } kLate[] = {{0x4b6f44, 0xE9}, {0x509088, 0x11}, {0x50c5e6, 0x90}, {0x21b4388, 0xCC}, {0x1144ec0, 0xE9}};

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 4) { printf("usage: harness Fallout4.exe MediumMasters_test.dll out_dir [mode] [base]\n"); return 2; }
    FILE* f = fopen(argv[1], "rb"); if (!f) { printf("cannot open %s\n", argv[1]); return 2; }
    std::vector<uint8_t> file; fseek(f, 0, SEEK_END); file.resize(ftell(f)); fseek(f, 0, SEEK_SET);
    if (fread(file.data(), 1, file.size(), f) != file.size()) return 2;
    fclose(f);
    std::string mode = argc > 4 ? argv[4] : "plain";
    uint64_t base = argc > 5 ? strtoull(argv[5], nullptr, 16) : 0x140000000ULL;
    g_new = Map(file, base); g_old = Map(file, base + 0x100000000ULL);
    g_nearNew = Near(g_new); g_nearOld = Near(g_old);
    if (mode == "coreclash") g_new[0x4c4011] = 0x90;
    if (mode == "optclash") { g_new[0x658ed4] = 0xCC; g_new[0x50c5e6] = 0x90; g_new[0x2e8fef] = 0xCC; g_new[0x4b6f44] = 0x90; }
    std::vector<uint8_t> before(g_new, g_new + 0x2435000);

    HMODULE dll = LoadLibraryA(argv[2]); if (!dll) { printf("cannot load the DLL (%lu)\n", GetLastError()); return 2; }
#define GET(type, name) auto name = (type)GetProcAddress(dll, #name); if (!name) { printf("no " #name "\n"); return 2; }
    GET(bool (*)(uintptr_t, const char*), MM_TestPatch) GET(uint32_t (*)(), MM_TestMediumCount) GET(int (*)(), MM_TestCheckIntact)
    GET(int (*)(), MM_TestWarnings) GET(void (*)(const char* const*, uint32_t), MM_TestSetSaveNames) GET(long (*)(), MM_TestVisSkipped)
    GET(long (*)(), MM_TestLandDynamic) GET(long (*)(), MM_TestRefDynamic) GET(void (*)(), MM_TestCheckFullSlots) GET(void (*)(bool), MM_TestSetLoading) GET(bool (*)(uint32_t, uint32_t*), MM_TestResolve)
    GET(void (*)(void (*)()), MM_TestSetBeforeDeferred) GET(uint32_t* (*)(), MM_TestHaveMediums)
    // Runs a check as if no medium plugin were loaded: FD form IDs are then the 254th full plugin's, and stay as they are
    auto noMediums = [&](const std::function<void()>& check) { uint32_t* have = MM_TestHaveMediums(); Check("slot FD is the medium plugins'", *have, 1); *have = 0; check(); *have = 1; };
    if (mode == "lateclash") MM_TestSetBeforeDeferred([] { for (const auto& l : kLate) g_new[l.at] = l.to; });
    bool ok = MM_TestPatch((uintptr_t)g_new, (std::string(argv[3]) + "\\patch.log").c_str());
    if (mode == "coreclash") {
        Check("a changed core site: patching refused", ok, 0);
        Check("a changed core site: not one byte of the game changed", memcmp(before.data(), g_new, before.size()) == 0, 1);
        printf("%d passed, %d failed\n", g_pass, g_fail); return g_fail != 0;
    }
    Check("patched", ok, 1); if (!ok) return 1;
    if (mode == "lateclash") {
        auto same = [&](uint32_t at, size_t n) { return (uint64_t)(memcmp(&before[at], g_new + at, n) == 0); };
        for (const auto& l : kLate) Check("late change: left as the other plugin made it", g_new[l.at], l.to);
        Check("late change: terrain fix left out whole", same(0x3135b0, 14) && same(0x4b6ff4, 5) && same(0x4b6f45, 4), 1);
        Check("late change: previs reference call left out", same(0x509087, 1) && same(0x509089, 3), 1);
        Check("late change: previs map fix left out whole", same(0x4b8085, 0x24) && same(0xc2444a, 5) && same(0x50c5e7, 4), 1);
        Check("late change: door key left out", same(0x21b4389, 5), 1);
        Check("late change: script ID fix left out whole", same(0x1144ec1, 4) && same(0x1129ec0, 8), 1);
        Check("late change: the other optional fixes are in", !same(0x48bee2, 5) && !same(0x48522b, 5) && !same(0x4d54cb, 5) && !same(0x490a19, 5) && !same(0xc3f1cf, 5), 1);
        Check("late change: patches intact", MM_TestCheckIntact(), 0);
        printf("%d passed, %d failed\n", g_pass, g_fail); return g_fail != 0;
    }
    if (mode == "optclash") {
        Check("changed optional sites: left alone", g_new[0x658ed4] == 0xCC && g_new[0x50c5e6] == 0x90 && g_new[0x2e8fef] == 0xCC && g_new[0x4b6f44] == 0x90, 1);
        Check("changed previs map site: the other 10 are left alone too", memcmp(&before[0x4b8085], g_new + 0x4b8085, 0x24) == 0 && memcmp(&before[0xc2444a], g_new + 0xc2444a, 5) == 0, 1);
        Check("changed terrain site: the label check is left alone", memcmp(&before[0x3135b0], g_new + 0x3135b0, 14) == 0, 1);
    }
    FILE* o = fopen((std::string(argv[3]) + "\\patched.bin").c_str(), "wb"); fwrite(g_new, 1, 0x2435000, o); fclose(o);

    // ---- stand-ins, in both copies
    Fake(0x3123d0, (void*)&FakeGetFile); Fake(0x2fa650, (void*)&FakeTempFile); Fake(0x2f5630, (void*)&FakeOpen);
    Fake(0x2fa6e0, (void*)&FakeOwned); Fake(0x168d2a0, (void*)&FakeAttach); Fake(0x1659940, (void*)&ArrayAdd);

    File* full = MakeFile("Full.esp", 0); File* light = MakeFile("Light.esp", 0x200);
    File* m1 = MakeFile("MediumOne.esp", 0x400); File* m2 = MakeFile("MediumTwo.esm", 0x401);
    File* fileNew[8] = {}; File* smallNew[8] = {}; File* fileOld[8] = {}; File* smallOld[8] = {};
    File* filler[3] = {MakeFile("A.esm", 1), MakeFile("B.esm", 1), MakeFile("C.esm", 1)};
    uint8_t* dhNew = (uint8_t*)calloc(1, 0x2000); uint8_t* dhOld = (uint8_t*)calloc(1, 0x2000);
    *(uint8_t**)(g_new + 0x30e7100) = dhNew; *(uint8_t**)(g_old + 0x30e7100) = dhOld;
    Coll* live = (Coll*)(dhNew + 0xfc0); Coll* liveOld = (Coll*)(dhOld + 0xfc0);
    *live = {fileNew, 8, 0, 0, 0, smallNew, 8, 0, 0, 0}; *liveOld = {fileOld, 8, 0, 0, 0, smallOld, 8, 0, 0, 0};

    // 1. AddCompiledFile
    auto add = (void (*)(void*, void*))(g_new + 0x2e6dc0); auto addOld = (void (*)(void*, void*))(g_old + 0x2e6dc0);
    for (File* x : {filler[0], filler[1], filler[2], full, light}) {
        addOld(dhOld, x); uint32_t want = Usual(x, 1); x->b[0x370] = 0xFF; *(uint16_t*)(x->b + 0x372) = 0x77;
        add(dhNew, x); Check(std::string("add: index as the game gives it, ") + ((char*)x->b + 0x70), Usual(x, 1), want);
    }
    *(uint32_t*)(m1->b + 0x330) = 0x999;
    add(dhNew, m1); add(dhNew, m2); add(dhNew, m1); add(dhNew, light); add(dhNew, full);
    Check("add: 2 mediums, each once", MM_TestMediumCount(), 2);
    Check("add: 4 full and 1 light in the game's arrays", live->fsize == 4 && live->ssize == 1, 1);
    Check("add: MediumOne's IDs start FD00", Usual(m1, 0xF00D), 0xFD00F00D);
    Check("add: MediumTwo's IDs start FD01", Usual(m2, 0xF00D), 0xFD01F00D);
    Check("add: next object ID gets the index", *(uint32_t*)(m1->b + 0x330), 0xFD000999);
    memcpy(liveOld->files, live->files, sizeof(fileNew)); memcpy(liveOld->small, live->small, sizeof(smallNew));

    // 2. header flags: rdi = file, [rdi+2A4h] = the flags read
    {
        File h = {}; *(uint32_t*)(h.b + 0x334) = 0xFFFFFFFF;
        auto flags = [&](uint8_t* img, uint32_t read) { *(uint32_t*)(h.b + 0x334) = 0xFFFFFFFF; *(uint32_t*)(h.b + 0x2a4) = read;
            Regs r = {}; r.rdi = (uint64_t)h.b; r.rax = read; Run(img, 0x2f6217, {0x2f622c}, r); return *(uint32_t*)(h.b + 0x334); };
        Check("header: medium flag kept", flags(g_new, 0x401) & 0x791, 0x401);
        Check("header: medium flag cleared when the plugin hasn't got it", flags(g_new, 0x001) & 0x400, 0);
        Check("header: light and master flags as in the original", flags(g_new, 0x3FF), flags(g_old, 0x3FF) & ~0x400u);
    }
    // 3. form ID adjustment, and its copy in the record header reader (through to the function's end)
    struct { const char* n; File* f; uint32_t in, want; } ids[] = {{"full", full, 0x05001234, 0x03001234}, {"light", light, 0x01000ABC, 0xFE000ABC},
        {"medium 0", m1, 0x01008123, 0xFD008123}, {"medium 1", m2, 0x0100F00D, 0xFD01F00D}};
    for (auto& t : ids) {
        uint32_t id = t.in; ((void (*)(void*, uint32_t*))(g_new + 0x2f91c0))(t.f, &id);
        Check(std::string("adjust ID: ") + t.n, id, t.want);
        File reader = {}; Regs r = {}; r.rbx = (uint64_t)reader.b; r.rdi = (uint64_t)t.f; r.rsi = 5; r.rbp = 6; r.r12 = 7;
        auto st = [&](uint8_t* sp) { *(uint64_t*)(sp + 0x20) = 0x1111; *(uint64_t*)(sp + 0x38) = 0x2222; *(uint64_t*)(sp + 0x40) = 0x3333; };
        // the reader clears the top byte before
        *(uint32_t*)(reader.b + 0x2a8) = t.in & 0xFFFFFF; RunNew(0x2f9b15, {}, r, st, 0x28);
        Check(std::string("record header ID: ") + t.n, *(uint32_t*)(reader.b + 0x2a8), t.want);
        Check(std::string("record header returns true: ") + t.n, g_out.rax & 0xFF, 1);
        Check(std::string("record header restores registers: ") + t.n, g_out.rsi == 0x2222 && g_out.rbx == 0x3333 && g_out.rdi == 0x1111, 1);
        if (t.f == full || t.f == light) {
            auto st2 = [&](uint8_t* sp) { st(sp); *(uint32_t*)(reader.b + 0x2a8) = t.in & 0xFFFFFF; };
            Same(std::string("record header, ") + t.n, 0x2f9b15, {}, r, 0, st2, 0x28);
        }
    }
    // 4. form ID -> plugin
    struct { uint32_t id; File* want; } look[] = {{0xFD008123, m1}, {0xFD01F00D, m2}, {0xFD050001, nullptr}, {0xFE000ABC, light}, {0x03001234, full},
        {0xFE009001, nullptr}, {0x09000001, nullptr}};
    Fake(0x311b80, (void*)&FakeNoForm);
    for (auto& t : look) {
        char n[64]; snprintf(n, sizeof(n), " %08X", t.id);
        Check(std::string("plugin of") + n, (uint64_t)((void* (*)(void*, uint32_t))(g_new + 0x2ec910))(dhNew, t.id), (uint64_t)t.want);
        Check(std::string("form table: plugin of") + n, (uint64_t)((void* (*)(void*, uint32_t))(g_new + 0x32be70))(nullptr, t.id), (uint64_t)t.want);
    }
    Fake(0x311b80, (void*)&FakeFormByID);
    // form stream (whole function): two header fields, then a form ID by the stream's own plugin order
    {
        struct { uint8_t p[0x20]; Coll c; uint8_t z[0x40]; } stream = {};
        File* sf[4] = {filler[0], full, filler[1], filler[2]}; File* ss[3] = {m2, light, m1};
        stream.c = {sf, 4, 0, 4, 0, ss, 3, 0, 3, 0};
        auto read = [&](uint8_t* img, uint32_t id) { uint8_t* p = (uint8_t*)&id; *(uint8_t**)(stream.p + 0x10) = p; uint64_t out = 0;
            ((void (*)(void*, uint64_t*))(img + 0x444b70))(&stream, &out); return (uint32_t)out; };
        Check("form stream: 01001234 -> 03001234", read(g_new, 0x01001234), 0x03001234);
        Check("form stream: 01001234, original", read(g_old, 0x01001234), 0x03001234);
        Check("form stream: FE001ABC -> FE000ABC", read(g_new, 0xFE001ABC), 0xFE000ABC);
        Check("form stream: FD008123 = its first medium, MediumTwo -> FD018123", read(g_new, 0xFD008123), 0xFD018123);
        Check("form stream: FD01F00D = its second medium, MediumOne -> FD00F00D", read(g_new, 0xFD01F00D), 0xFD00F00D);
        Check("form stream: FD070001 -> none", read(g_new, 0xFD070001), 0);
        Regs r = {}; r.rdx = (uint64_t)&stream; r.rbx = 1; r.rsi = 2; r.rdi = 3;
        static uint64_t result; r.rbx = (uint64_t)&result;   // to the end of the function: "none" is reached another way in the patch
        for (uint32_t id : {0x01001234u, 0xFE001ABCu, 0x44000001u, 0xFE0FF001u}) {
            r.rax = id;
            auto st = [&](uint8_t* sp) { *(uint32_t*)(sp + 0x30) = id; *(uint64_t*)(sp + 0x40) = 0x99; };
            Same("form stream lookup to the end", 0x444bcf, {}, r, 0, st, 0x28);
        }
    }
    // 5. saves
    auto convert = (uint32_t (*)(void*, uint32_t))(g_new + 0xbedf40);
    {
        File* sf[4] = {filler[0], filler[1], filler[2], full}; File* ss[3] = {m2, light, m1};
        Coll save = {sf, 4, 0, 4, 0, ss, 3, 0, 3, 0};
        Check("save, no list: FD008123 -> FD018123", convert(&save, 0xFD008123), 0xFD018123);
        Check("save, no list: FD01F00D -> FD00F00D", convert(&save, 0xFD01F00D), 0xFD00F00D);
        Check("save: FE001ABC -> FE000ABC", convert(&save, 0xFE001ABC), 0xFE000ABC);
        Check("save: 03001234 -> 03001234", convert(&save, 0x03001234), 0x03001234);
        // a save with 254 full plugins, where FD is an ordinary slot, and a light plugin that is medium now (OG beta 10)
        static File* many[254]; many[0xFD] = full; Coll big = {many, 254, 0, 254, 0, ss, 3, 0, 3, 0};
        Check("save of 254 full plugins: FD001234 is the 254th's", convert(&big, 0xFD001234), 0x03001234);
        Check("save of 254 full plugins: FD011234", convert(&big, 0xFD011234), 0x03011234);
        Check("save of 254 full plugins: light FE002ABC, medium now", convert(&big, 0xFE002ABC), 0xFD000ABC);
        const char* names[] = {"MediumTwo.esm", "MediumOne.esp", "Removed.esp"};
        MM_TestSetSaveNames(names, 3);
        Check("save, list: FD008123 -> FD018123", convert(&save, 0xFD008123), 0xFD018123);
        Check("save, list: FD020001, removed plugin -> 0", convert(&save, 0xFD020001), 0);
        uint64_t slot = (uint64_t)g_new + 0xbeacd3 + *(int32_t*)(g_new + 0xbeaccf);
        *(Coll**)slot = &save; MM_TestSetLoading(true);
        uint32_t id = 0; bool r = MM_TestResolve(0xFD01F00D, &id);
        Check("co-save: FD01F00D -> FD00F00D", r ? id : 0, 0xFD00F00D);
        Check("the game's own caller: FD01F00D -> FD00F00D", ((uint32_t (*)(void*, uint32_t))(g_new + 0xbeacc0))(nullptr, 0xFD01F00D), 0xFD00F00D);
        Check("the game's own caller: FF000801 stays", ((uint32_t (*)(void*, uint32_t))(g_new + 0xbeacc0))(nullptr, 0xFF000801), 0xFF000801);
        MM_TestSetLoading(false); MM_TestSetSaveNames(nullptr, 0);
    }
    // 6. plugin lists: save, buffer, form stream
    const std::string all = "A.esm|B.esm|C.esm|Full.esp|Light.esp|MediumOne.esp|MediumTwo.esm|", plain = "A.esm|B.esm|C.esm|Full.esp|Light.esp|";
    Fake(0xc11a90, (void*)&BufCtor); Fake(0xc11d10, (void*)&BufString); Fake(0xc12280, (void*)&Nop); Fake(0xc11b40, (void*)&Nop); Fake(0xc11ab0, (void*)&Nop);
    Fake(0x444c60, (void*)&StreamString);
    g_list.clear(); ((void (*)(void*, void*))(g_old + 0xbef520))(nullptr, nullptr); Check("list to a buffer, original: full and light plugins", g_list == plain, 1);
    g_list.clear(); ((void (*)(void*, void*))(g_new + 0xbef520))(nullptr, nullptr); Check("list to a buffer: mediums follow the light ones", g_list == all, 1);
    Check("list to a buffer: 4 full, 3 others", g_buffer[0] == 4 && *(uint16_t*)&g_buffer[1] == 3, 1);
    {   // inside BGSSaveLoadGame's save function: from the empty buffer to the end of both loops
        auto save = [&](uint8_t* img) { g_list.clear(); g_buffer.assign(g_buffer.size(), 0); Regs r = {}; r.rbp = SP() + 0x1000; r.r15 = 0x55;
            return Run(img, 0xbee18d, {0xbee2a7}, r); };
        save(g_old); Check("save's list, original: full and light plugins", g_list == plain, 1);
        Check("save's list: reaches the end", save(g_new), 0); Check("save's list: mediums follow the light ones", g_list == all, 1);
        Check("save's list: 4 full, 3 others", g_buffer[0] == 4 && *(uint16_t*)&g_buffer[1] == 3, 1);
        Check("save's list: r15 kept", g_out.r15, 0x55);
    }
    {
        auto stream = [&](uint8_t* img) { static uint8_t out[64]; memset(out, 0, 64); uint64_t w[4] = {0, 0, (uint64_t)out, 0}; g_list.clear();
            ((void (*)(void*))(img + 0x444670))(w); return out; };
        uint8_t* b = stream(g_old); Check("form stream list, original", g_list == plain && b[0] == 2 && b[4] == 4 && b[8] == 1, 1);
        b = stream(g_new); Check("form stream list: mediums follow the light ones", g_list == all && b[0] == 2 && b[4] == 4 && b[8] == 3, 1);
    }
    // 7. loops over the plugins
    {
        Regs r = {}; r.rsi = (uint64_t)dhNew; r.r12 = 1; r.r15 = 2; g_list.clear();
        for (File* x : {m1, m2}) *(uint32_t*)(x->b + 0x32c) = 100;
        uint32_t* count = (uint32_t*)(g_new + 0x30eb1f4); *count = 0;
        RunNew(0x2e8249, {0x2e8299}, r); Check("open: light and medium plugins", g_list == "MediumOne.esp|MediumTwo.esm|Light.esp|", 1);
        Check("open: the mediums' records are counted", *count, 200);
        Check("open: registers kept", g_out.rsi == r.rsi && g_out.r12 == 1 && g_out.r15 == 2, 1);
        Fake(0x2ef920, (void*)&ForEachOne);
        if (mode != "optclash") {
            Check("any mods: yes with mediums only", ((uint8_t (*)(void*, uint8_t))(g_new + 0x2e8f90))(dhNew, 0), 1);
            Check("any mods, original: no", ((uint8_t (*)(void*, uint8_t))(g_old + 0x2e8f90))(dhOld, 0), 0);
        }
    }
    // 8. another thread's copy of a plugin gets no page cache for FD
    for (auto& t : ids) {
        File copy = {}; static uint64_t cacheSlot = 1; Regs r = {}; r.rdi = (uint64_t)t.f; r.rsi = (uint64_t)copy.b; r.rcx = 9; r.r8 = t.f->b[0x370]; r.r14 = 4;
        for (uint8_t* img : {g_new, g_old}) *(uint64_t**)(img + 0x30eb380) = &cacheSlot;
        g_attached = -1; RunNew(0x2f9f91, {0x2f9fbe}, r);
        Check(std::string("page cache for a thread's copy: ") + t.n, (uint64_t)g_attached, t.f == full ? 3 : (uint64_t)-1);
        Check(std::string("thread's copy has the small index: ") + t.n, *(uint16_t*)(copy.b + 0x372), *(uint16_t*)(t.f->b + 0x372));
    }
    // 9. object ID masks: each piece from the light check to the first use of the mask
    struct { const char* n; uint32_t at, end; uint8_t fileReg, maskReg; uint32_t live; } masks[] = {
        {"static collection 1", 0x43b278, 0x43b294, 1, 1, 0}, {"static collection 2", 0x43d370, 0x43d38c, 1, 1, 0}, {"cell block", 0x4c4011, 0x4c4024, 1, 0, 0},
        {"cell sub-block", 0x4c40a1, 0x4c40b4, 1, 0, 0}, {"FaceGen texture", 0x655897, 0x6558ab, 1, 1, 0}, {"FaceGen mesh", 0x658ed4, 0x658ef3, 1, 1, R8 | R9},
        {"voice", 0x693e00, 0x693e13, 1, 0, 0}, {"FaceGen tint", 0x6f43ba, 0x6f43dd, 1, 7, RAX | RDX | R8}, {"holotape 1", 0xad6368, 0xad637b, 1, 0, 0},
        {"holotape 2", 0xad6d0c, 0xad6d1f, 1, 0, 0}};
    static uint64_t cellPtr = 0x5555;
    for (auto& m : masks) {
        if (mode == "optclash" && m.at == 0x658ed4) continue;
        for (auto& t : ids) {
            Regs r = {}; r.rcx = (uint64_t)t.f; r.rbx = 0x11; r.rsi = 0x22; r.rdi = (uint64_t)t.f; r.rbp = 0x33; r.r14 = (uint64_t)&cellPtr; r.r12 = 0x44; r.r15 = 0x66;
            RunNew(m.at, {m.end}, r); uint32_t got = (uint32_t)((uint64_t*)&g_out)[m.maskReg];
            Check(std::string("ID mask, ") + m.n + ", " + t.n, got, t.f == full ? 0xFFFFFF : t.f == light ? 0xFFF : 0xFFFF);
            if (t.f == full || t.f == light) Same(std::string("ID mask, ") + m.n + ", " + t.n, m.at, {m.end}, r, m.live | (1u << m.maskReg));
        }
    }
    // 10. voice and precombine lookups in place
    for (auto& t : look) {
        char n[64]; snprintf(n, sizeof(n), " %08X", t.id);
        Regs r = {}; r.rax = t.id; r.rbx = 1; r.rsi = 0x77; r.rdi = 3; r.r14 = 4;
        RunNew(0x694ae3, {0x694b35, 0x694c29}, r); Check(std::string("voice file: plugin of") + n, g_exit == 0 ? g_out.rbx : 0, (uint64_t)t.want);
        uint64_t rsi; memcpy(&rsi, (uint8_t*)g_out.rsp + 0x150, 8); Check(std::string("voice file: rsi saved") + n, rsi, 0x77);
        r = {}; r.rax = t.id; r.r14 = t.id; r.rdi = 3; r.rsi = 5;
        RunNew(0x48bee2, {0x48bf2b, 0x48bf5b}, r); Check(std::string("precombine: plugin of") + n, g_exit == 0 ? g_out.rbx : 0, (uint64_t)t.want);
        if (t.want) Check(std::string("precombine: ID in the plugin of") + n, g_out.r14, t.want == m1 || t.want == m2 ? t.id & 0xFFFF : t.id & 0xFFFFFF);
        if (t.want == full || t.want == light) {
            Same(std::string("precombine lookup") + n, 0x48bee2, {0x48bf2b}, r, 0);
        }
    }
    // 11. .cdx, previs names, doors
    if (true) {
        struct { uint32_t in; } v[] = {{0x03001234}, {0xFE000ABC}, {0xFD008123}, {0xFD01F00D}, {0xFF000801}};
        for (auto& t : v) {
            bool med = t.in >> 24 == 0xFD; char n[64]; snprintf(n, sizeof(n), " %08X", t.in);
            for (uint32_t at : {0x4d54cbu, 0x4d5575u, 0x4d5635u, 0x4c7cd4u}) {
                Regs r = {}; r.rcx = t.in; r.rax = 0x99; r.rdi = 1;
                RunNew(at, {at + 6}, r); Check(std::string("previs name:") + n, g_out.rcx, t.in & (med ? 0xFFFF : 0xFFFFFF));
                Same(std::string("previs name registers") + n, at, {at + 6}, r, RAX | RDX | R8 | R9 | (med ? 0 : RCX));
            }
            Regs r = {}; r.rbx = t.in; r.rdx = 1; RunNew(0x21b4388, {0x21b4394}, r); Check(std::string("door key:") + n, g_out.rbx, 0xFE000000 | (t.in & (med ? 0xFFFF : 0xFFFFFF)));
            r = {}; r.rcx = t.in; RunNew(0x48522b, {0x485231}, r); Check(std::string(".cdx cell ID keeps:") + n, g_out.rcx, t.in & (med ? 0xFFFF0000 : 0xFF000000));
        }
        noMediums([&] {
            Regs r = {}; r.rcx = 0xFD01F00D; RunNew(0x4d54cb, {0x4d54d1}, r); Check("previs name, 254 full plugins: FD01F00D", g_out.rcx, 0x01F00D);
            r = {}; r.rbx = 0xFD01F00D; r.rdx = 1; RunNew(0x21b4388, {0x21b4394}, r); Check("door key, 254 full plugins: FD01F00D", g_out.rbx, 0xFE01F00D);
            r = {}; r.rcx = 0xFD12F00D; RunNew(0x48522b, {0x485231}, r); Check(".cdx cell ID, 254 full plugins: FD12F00D", g_out.rcx, 0xFD000000);
        });
        for (auto& t : ids) {
            uint32_t want = t.f == full ? 3 : t.f == light ? 0xFE : t.f == m1 ? 0xFD : 0x1FD;
            for (uint32_t at : {0x2e819bu, 0x2e81ddu}) {
                Regs r = {}; r.rbx = (uint64_t)t.f; r.rsi = 1; r.r14 = 2; RunNew(at, {at + 11 + 4}, r);
                Check(std::string(".cdx index: ") + t.n, g_out.rdx, want); Check(std::string(".cdx index, name: ") + t.n, g_out.rcx, (uint64_t)t.f + 0x70);
            }
            Regs r = {}; r.r15 = want; r.rdx = 0x1234; r.rax = 7; r.rcx = 8; r.rbp = SP() + 0x800; r.r14 = 9;
            RunNew(0x490a19, {0x490a22}, r);
            Check(std::string(".cdx key: ") + t.n, g_out.r15, t.f == m2 ? 0xFD01000000000000ULL : (uint64_t)(want & 0xFF) << 56);
            if (t.f == full || t.f == light) Same(std::string(".cdx key ") + t.n, 0x490a19, {0x490a22}, r, RAX | RCX | RDX);
            else { uint64_t s; memcpy(&s, (uint8_t*)g_out.rsp + 0x68, 8); Check(std::string(".cdx key keeps rax, rcx, rdx: ") + t.n, g_out.rax == 7 && g_out.rcx == 8 && s == 0x1234, 1); }
        }
    }
    // 12. previs object map: medium IDs stay out; medium land is a dynamic object
    if (mode != "optclash") {
        Fake(0x21ad560, (void*)&MapUpdate); Fake(0x21b2f80, (void*)&DynReg); Fake(0x21ada30, (void*)&CbId); Fake(0x21add90, (void*)&CbObj); Fake(0x4c0550, (void*)&ChildNode);
        int skipped = 0;
        for (uint32_t at : {0x4b2cb7u, 0x4b2ce9u, 0x4b87dau, 0x5091f4u, 0x50c5e6u, 0x50d81du, 0x518af9u, 0x7e4b03u, 0xc2444au})
            for (uint32_t id : {0x03001234u, 0xFE000ABCu, 0xFD01F00Du}) {
                g_mapId = 0; Regs r = {}; r.rcx = id; r.rdx = 0x42; r.rbx = 1; r.rdi = 2; RunNew(at, {at + 5}, r);
                char n[64]; snprintf(n, sizeof(n), "previs map at %X: %08X", at, id); Check(n, g_mapId, id >> 24 == 0xFD ? 0 : id); skipped += id >> 24 == 0xFD;
            }
        for (uint32_t id : {0x03001234u, 0xFD01F00Du}) { g_mapId = 0; Regs r = {}; r.rcx = id; RunNew(0x518b84, {}, r, {}, 0); Check("previs map, water removed (a jump)", g_mapId, id >> 24 == 0xFD ? 0 : id); skipped += id >> 24 == 0xFD; }
        Check("previs map: IDs kept out are counted", MM_TestVisSkipped(), skipped);
        for (uint32_t id : {0x03001234u, 0xFE000ABCu, 0xFD01F00Du}) {
            uint8_t landForm[0x40] = {}; *(uint64_t*)(landForm + 0x30) = 0xCE11; Regs r = {}; r.rbx = id; r.rdx = 0x4A; r.rsi = (uint64_t)landForm; r.rbp = SP() + 0x1000; r.r15 = 1; r.r13 = 2;
            g_mapId = g_cbId = 0; g_dynObj = g_cbObj = nullptr; RunNew(0x4b8083, {0x4b80a8}, r);
            bool med = id >> 24 == 0xFD; char n[64]; snprintf(n, sizeof(n), "land %08X: ", id);
            Check(std::string(n) + "map", g_mapId, med ? 0 : id); Check(std::string(n) + "callback by ID", g_cbId, med ? 0 : id);
            Check(std::string(n) + "dynamic object", (uint64_t)g_dynObj, med ? 0x4A : 0); Check(std::string(n) + "callback by object", (uint64_t)g_cbObj, med ? 0x7002 : 0);
        }
        noMediums([&] {
            uint8_t landForm[0x40] = {}; *(uint64_t*)(landForm + 0x30) = 0xCE11; Regs r = {}; r.rbx = 0xFD01F00D; r.rdx = 0x4A; r.rsi = (uint64_t)landForm; r.rbp = SP() + 0x1000;
            g_mapId = g_cbId = 0; g_dynObj = nullptr; RunNew(0x4b8083, {0x4b80a8}, r); Check("land, 254 full plugins: FD01F00D goes in the map", g_mapId == 0xFD01F00D && g_cbId == 0xFD01F00D && !g_dynObj, 1);
            g_mapId = 0; r = {}; r.rcx = 0xFD01F00D; r.rdx = 0x42; RunNew(0x50c5e6, {0x50c5eb}, r); Check("previs map, 254 full plugins: FD01F00D goes in", g_mapId, 0xFD01F00D);
        });
        Check("land: one drawn as dynamic", MM_TestLandDynamic(), 1);
        // 13. terrain: the label check is loose for medium IDs only while the game looks for land
        g_labelImage = g_new; Fake(0x2f7b70, (void*)&LandSeek);
        auto label = [&](uint32_t id, uint32_t l) { *(uint32_t*)(g_landForm + 0x14) = id; return (uint64_t)((bool (*)(void*, uint32_t))(g_new + 0x3135b0))(g_landForm, l); };
        Check("label check: 03000123 / 01000123", label(0x03000123, 0x01000123), 1); Check("label check: 03000124 / 01000123", label(0x03000124, 0x01000123), 0);
        Check("label check: FD010123 / 01000123 outside a land search: as the original", label(0xFD010123, 0x01000123), 0);
        for (uint32_t id : {0xFD010123u, 0x03000123u, 0xFE001123u}) { *(uint32_t*)(g_landForm + 0x14) = id; Regs r = {}; r.rcx = 1; r.rdx = 2; RunNew(0x4b6f44, {0x4b6f49}, r);
            char n[80]; snprintf(n, sizeof(n), "land search: label 01000123 for %08X", id); Check(n, g_labelResult, id >> 24 != 0xFE); }
        noMediums([&] { *(uint32_t*)(g_landForm + 0x14) = 0xFD010123; Regs r = {}; r.rcx = 1; r.rdx = 2; RunNew(0x4b6f44, {0x4b6f49}, r); Check("land search, 254 full plugins: label 01000123 for FD010123", g_labelResult, 0); });
    }
    // 13b. A cell's own previs references (its XPRI list): previs never finds a medium one, so the game's
    // TESObjectREFR::RegisterWithPrecomputedVisibility (0x509040) has to make it a dynamic object. The whole function runs, in
    // both images, with stand-ins for what it calls
    if (mode != "optclash") {
        std::vector<uint8_t> door(g_new + 0x21b4380, g_new + 0x21b43a0);   // has a patch in it: put back afterwards
        Fake(0x508f50, (void*)&RegStatic); Fake(0x2cfd20, (void*)&RegCellLoaded); Fake(0x2a0350, (void*)&RegExtra); Fake(0x21b4380, (void*)&RegDoor);
        Fake(0x516e80, (void*)&No); Fake(0x21b2f80, (void*)&DynReg); Fake(0x21ad560, (void*)&MapUpdate);
        static void* refVt[0x100]; static void* playerVt[0x100]; static void* player[4]; static uint8_t ref[0x200], baseForm[0x40], node[0x200];
        refVt[0x460 / 8] = (void*)&RegNode; playerVt[0x458 / 8] = (void*)&RegPlayer; player[0] = playerVt; g_reg.node = node;
        *(void**)ref = refVt; *(void**)(ref + 0xb8) = (void*)1; *(void**)(ref + 0xe0) = baseForm; *(void**)(ref + 0x100) = (void*)1; baseForm[0x1a] = 0x24;
        for (uint8_t* img : {g_new, g_old}) *(void**)(img + 0x5091c4 + *(int32_t*)(img + 0x5091c0)) = player;
        auto reg = [&](uint8_t* img, uint32_t id, bool isStatic, bool door) {
            g_mapId = 0; g_dynObj = nullptr; g_reg.isStatic = isStatic; g_reg.door = door; g_reg.doorId = 0; g_reg.doorCalls = 0;
            *(uint32_t*)(ref + 0x14) = id; ((void (*)(void*))(img + 0x509040))(ref);
        };
        long count = MM_TestRefDynamic();
        reg(g_old, 0xFD01F00D, true, false); Check("previs refs, original: a medium static is registered nowhere", !g_dynObj && !g_mapId, 1);
        reg(g_new, 0xFD01F00D, true, false); Check("previs refs: a medium static is a dynamic object", g_dynObj == node && !g_mapId, 1);
        Check("previs refs: ... and no door is recorded for it", g_reg.doorCalls, 0);
        reg(g_new, 0xFD01D00D, true, true); Check("previs refs: a medium door is a dynamic object", g_dynObj == node && !g_mapId, 1);
        Check("previs refs: ... and still recorded as closed, once", g_reg.doorId == 0xFD01D00D && g_reg.doorCalls == 1, 1);
        reg(g_new, 0xFD01F00D, false, true); Check("previs refs: a loose medium reference: as before", g_dynObj == node && !g_mapId && !g_reg.doorCalls, 1);
        Check("previs refs: counted", MM_TestRefDynamic() - count, 2);
        noMediums([&] { reg(g_new, 0xFD01D00D, true, true); }); Check("previs refs, 254 full plugins: FD01D00D is left to the map", !g_dynObj && g_reg.doorId == 0xFD01D00D, 1);
        for (uint32_t id : {0x0001F4DAu, 0x2A000801u, 0xFE012ABCu, 0xFF000ABCu})
            for (int k = 0; k < 4; k++) {
                reg(g_old, id, k & 1, k & 2); auto a = g_reg; uint32_t m = g_mapId; void* dyn = g_dynObj; reg(g_new, id, k & 1, k & 2);
                char n[90]; snprintf(n, sizeof(n), "previs refs: %08X, %s%s: as the original", id, k & 1 ? "in previs" : "loose", k & 2 ? ", door" : "");
                Check(n, a.doorId == g_reg.doorId && a.doorCalls == g_reg.doorCalls && m == g_mapId && dyn == g_dynObj && (k & 1 ? !dyn : dyn == node), 1);
            }
        memcpy(g_new + 0x21b4380, door.data(), door.size());
    }
    // 14. coc by name: the second pass gets the 2 mediums
    {
        Fake(0x2e3d50, (void*)&ExtCell); int32_t x = 0, y = 0; g_extCalls = 0;
        uint8_t* at = g_new + 0xc3f1cf; auto fn = (void* (*)(void*, const char*, int32_t*, int32_t*))(at + 5 + *(int32_t*)(at + 1));
        Check("coc by name: found in the second pass", (uint64_t)fn(dhNew, "Cell", &x, &y), 0x1234); Check("coc by name: 4 full, then 2 medium", g_extCount[0] == 4 && g_extCount[1] == 2, 1);
    }
    // 14b. F4SE's co-save functions, with a stand-in for F4SE's own module
    {
        HMODULE fake = LoadLibraryA("f4se_1_11_240_fake.dll"); if (!fake) { printf("no f4se_1_11_240_fake.dll\n"); return 2; }
        struct Ser { uint32_t version; void* p[10]; bool (*handle)(uint64_t, uint64_t*); bool (*form)(uint32_t, uint32_t*); };
        struct State { uint32_t uidPlugin, uid, savePlugin, wrong, type, version, length; char data[4096]; };
        void* iface = ((void* (*)())GetProcAddress(fake, "Fake_Interface"))(); Ser* ser = ((Ser * (*)()) GetProcAddress(fake, "Fake_Serialization"))();
        State* st = ((State * (*)()) GetProcAddress(fake, "Fake_State"))();
        ((void (*)(void*, uint32_t))GetProcAddress(dll, "MM_TestHookSerialization"))(iface, 5);
        Check("F4SE: co-save ID 'MMas' and save callback registered", st->uidPlugin == 5 && st->uid == 0x4D4D6173 && st->savePlugin == 5 && !st->wrong, 1);
        uint32_t id = 0; uint64_t h = 0;
        ser->form(0x03001234, &id); Check("F4SE: other IDs go to its own function", id, 0x03101234);
        ser->form(0xFD01F00D, &id); Check("F4SE: FD01F00D", id, 0xFD01F00D);
        Check("F4SE: FD05F00D, no such plugin", ser->form(0xFD05F00D, &id), 0);
        ser->handle(0xFFFF0000FD01F00DULL, &h); Check("F4SE: handle of FD01F00D", h, 0xFFFF0000FD01F00DULL);
        ser->handle(0xFFFF000003001234ULL, &h); Check("F4SE: other handles go to its own function", h, 0xFFFF000003001234ULL ^ 0x1000000000000ULL);
        ((bool (*)())GetProcAddress(fake, "Fake_Save"))();
        Check("F4SE: the medium list is in the co-save", std::string(st->data, st->length) == "MediumMasters 2 2\nMediumOne.esp\nMediumTwo.esm\nend\n" && st->type == 0x4D4C5354, 1);
        struct Ver { uint32_t data, plugin; char name[256], author[256]; uint32_t addr, layout, runtimes[16], se, res[2]; uint8_t rest[512]; };
        Ver* v = (Ver*)GetProcAddress(dll, "F4SEPlugin_Version");
        Check("F4SE: version data", v && v->data == 1 && !strcmp(v->name, "MediumMasters") && v->runtimes[0] == 0x010B0F00 && !v->runtimes[1] && v->addr == 0 && v->layout == 4 && !v->res[1], 1);
    }
    // 15. removing and clearing
    {
        Fake(0x2f0220, (void*)&No); Regs r = {}; r.rsi = (uint64_t)m1; r.rbp = (uint64_t)dhNew; r.rdx = 0x31;
        RunNew(0x2e6af1, {0x2e6af8}, r); Check("remove: rcx = the full list, rdx kept", g_out.rcx == (uint64_t)dhNew + 0xfc0 && g_out.rdx == 0x31, 1);
        Check("remove: MediumOne's IDs have no plugin", (uint64_t)((void* (*)(void*, uint32_t))(g_new + 0x2ec910))(dhNew, 0xFD000001), 0);
        Check("remove: MediumTwo keeps its index", (uint64_t)((void* (*)(void*, uint32_t))(g_new + 0x2ec910))(dhNew, 0xFD010001), (uint64_t)m2);
        r = {}; r.r13 = (uint64_t)dhNew; g_list.clear(); RunNew(0x2e8cc4, {0x2e8ccb}, r);
        Check("clear: r14 = the lists", g_out.r14, (uint64_t)dhNew + 0xfc0); Check("clear: MediumTwo cleaned up", g_list == "MediumTwo.esm|" && m2->b[0x370] == 0xFF, 1);
        Check("clear: no mediums left", MM_TestMediumCount(), 0);
    }
    // 15b. The list of mediums that goes with a save (<save>.fos.mm and the co-save), as in the OG harness; the save itself has
    // AE's layout (written by 0xbf5520): the live medium list is [MediumTwo.esm]
    {
        add(dhNew, MakeFile("MediumTwo.esm", 0x400));
        File* sf[4] = {filler[0], filler[1], filler[2], full}; File* ss[2] = {light, m2};
        Coll save = {sf, 4, 0, 4, 0, ss, 2, 0, 2, 0};
        auto setSaveNames = [&](const char* const* n, uint32_t c) { MM_TestSetSaveNames(n, c); };
        auto message = [&](uint32_t type, void* data) { ((void (*)(uint32_t, void*))GetProcAddress(dll, "MM_TestMessage"))(type, data); };
        Coll** saveSlot = (Coll**)(g_new + 0xbeacd3 + *(int32_t*)(g_new + 0xbeaccf));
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
        // The list in F4SE's co-save (<save>.f4se), written by the DLL's own callback into F4SE's file layout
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
            u32(o, 1); u32(o, 0x00070090); u32(o, 0x010B0F00); u32(o, 2);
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
            std::string h;                                         // header: version, save number, name, level, place, ...
            u32(h, 15); u32(h, 7); str(h, "Nora"); u32(h, 12); str(h, "Sanctuary"); str(h, "0d.1h.2m"); str(h, "HumanRace");
            h += std::string("\1\0", 2); u32(h, 0); u32(h, 0); u32(h, 0); u32(h, 0);   // sex, XP, XP needed, time
            u32(o, (uint32_t)h.size() + 8); o += h;
            u32(o, 4); u32(o, 2);                                  // ... screenshot width and height
            o.append(4 * 2 * 4, 'p');
            o += (char)version;
            str(o, "1.11.240.0");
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
        Coll* const kept = *saveSlot;
        *saveSlot = &save;
        DeleteFileA(file.c_str());
        message(4, saveName);
        Check("messages: PreSaveGame writes the .fos.mm", exists(file), 1);
        put("MediumMasters 2 2\nMediumOne.esp\nMediumTwo.esm\nend\n");
        message(2, saveName);
        Check("messages: PreLoadGame reads the save's list", convert(&save, 0xFD01F00D), 0xFD00F00D);
        message(3, nullptr);
        message(6, saveName);
        Check("messages: DeleteGame removes the .fos.mm", exists(file), 0);
        *saveSlot = kept;
        CreateDirectoryA(temp.c_str(), NULL);   // makes the write fail
        put("MediumOne.esp\r\n");
        writeList("Test");
        Check("save list: failed write removes the older list", exists(file), 0);
        RemoveDirectoryA(temp.c_str());
        setSaveNames(nullptr, 0);
        Regs r = {}; r.r13 = (uint64_t)dhNew; RunNew(0x2e8cc4, {0x2e8ccb}, r); Check("clear again: no mediums left", MM_TestMediumCount(), 0);
        Check("clear again: slot FD stays theirs", *MM_TestHaveMediums(), 1);
        r = {}; r.rsi = (uint64_t)dhNew; RunNew(0x2e8249, {0x2e8299}, r); Check("the next load without mediums: slot FD is a full plugin's", *MM_TestHaveMediums(), 0);
    }
    // 16. limits
    {
        File* big = MakeFile("TooBig.esp", 0x400); *(uint32_t*)(big->b + 0x330) = 0x10001; add(dhNew, big);
        Check("a medium flag on a plugin with IDs above FFFF: loads as a full one", big->b[0x370] == 4 && live->fsize == 5 && MM_TestMediumCount() == 0, 1);
        std::vector<File*> many; for (int i = 0; i < 257; i++) { char n[32]; snprintf(n, sizeof(n), "M%03d.esp", i); many.push_back(MakeFile(n, 0x400)); add(dhNew, many.back()); }
        Check("256 mediums fit", MM_TestMediumCount(), 256); Check("the 256th is FDFF", Usual(many[255], 1), 0xFDFF0001); Check("the 257th loads as a full plugin", many[256]->b[0x370], 5);
    }
    // 17. 254 full plugins and medium ones: slot FD is taken twice. Said on screen, and only then
    {
        static File* fulls[254]; for (File*& x : fulls) x = full;
        File** kept = live->files; uint32_t size = live->fsize; int shown = MM_TestWarnings();
        live->files = fulls; live->fsize = 253; MM_TestCheckFullSlots(); Check("full slots: 253 full plugins and mediums: no message", MM_TestWarnings() - shown, 0);
        live->fsize = 254; MM_TestCheckFullSlots(); Check("full slots: 254 full plugins and mediums: message box", MM_TestWarnings() - shown, 1);
        live->files = kept; live->fsize = size;
    }
    // 18. Scripts that work out form IDs, through the two functions the game gives its scripts. The arithmetic is the one of
    // a real mod: found = GetForm(self.GetFormID() - 32884A + id), and GetFormFromFile only if that finds nothing
    {
        typedef uint32_t (*ScriptID_t)(void*, uint32_t, void*);
        typedef void* (*ScriptForm_t)(void*, uint32_t, void*, uint32_t);
        ScriptID_t getID = (ScriptID_t)(g_new + 0x1144ec0);
        ScriptForm_t getForm = (ScriptForm_t)(g_new + 0x1129ec0);
        auto fixedCount = (long (*)())GetProcAddress(dll, "MM_TestScriptIDsFixed");
        auto message = (void (*)(uint32_t, void*))GetProcAddress(dll, "MM_TestMessage");
        Fake(0x311b80, (void*)&FakeScriptForm);   // TESForm::GetFormByNumericID; there are 256 mediums since 16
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
    }
    Check("patches intact", MM_TestCheckIntact(), 0); Check("no other warnings shown", MM_TestWarnings(), 1);
    g_new[0x2f91c0] = 0x90; Check("an overwritten core patch is noticed", MM_TestCheckIntact(), 1); Check("... and a warning is shown", MM_TestWarnings(), 2);
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail != 0;
}
