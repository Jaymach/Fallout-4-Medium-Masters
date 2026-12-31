// MediumMasters: Starfield-style medium master plugins for Fallout 4 1.10.163 (F4SE 0.6.23).
//
// A plugin whose TES4 record flags include 0x400 (Starfield's medium flag) and not 0x200 (light) loads as a medium
// master: it shares load-order slot FD with up to 255 others and its records get form IDs FDxxyyyy, where xx is the
// medium index (0-255) and yyyy the record's own object ID (0x0001-0xFFFF). So each medium plugin holds up to 65,535
// new records without using a full slot.
//
// How it works. The engine already has two plugin kinds: full files in slots 00-FD and light (small) files in FE.
// Medium files are a third kind, in a list of this DLL's own, so they count towards neither of the engine's two limits.
// They get form IDs of their own and are found again by them; the places that do this are patched:
//   - TESFile::LoadTESInfo keeps the 0x400 flag (the engine masks header flags to 0x391)
//   - TESFile::AdjustFormIDFileIndex gives medium records FDxxyyyy (every load-time form ID goes through it)
//   - medium files get a list of their own, outside the full and light arrays: the places that add a file put them there,
//     and the engine's loops over its arrays (open, clear, remove, mods loaded, save list, form stream) include them
//   - the 9 places that mask a form ID down to the file's own object ID use 0xFFFF for medium files
//   - the 7 places that go from a form ID back to its file understand FD (4 whole functions, 3 inlined copies)
//   - saves: a small companion file (<save>.fos.mm) records the medium files in index order, so a save's FD IDs
//     map by plugin name when the medium load order changes. IDs of plugins that were full or light in the save and
//     are medium now (or the other way round) keep their object ID in the plugin's new range
//   - F4SE's ResolveFormId and ResolveHandle, for co-save data, map the same way
// Every patch site is compared byte for byte with the 1.10.163 executable first. If any of the 31 core sites differs,
// nothing is patched; the FaceGeom name site, CheckModsLoaded and the deferred groups are checked on their own and skip
// only themselves.
//
// Terrain, precombines and previs for medium plugins (the medium half of ESLTerrainFix; light plugins are left to
// ESLTerrainFix.dll, which can stay installed - where it has patched a site first, MediumMasters chains to it):
//   - terrain: while the game reloads a cell's LAND (two searches from 0x1403A09E0), the form/group-label check at
//     0x1401547E0 compares only a medium form's 4-digit object ID
//   - previs (.uvd) names use a medium cell's 4-digit ID (precombined mesh names already did)
//   - a medium plugin's .cdx gets FD | medium index, and its keys the medium index in bits 48-55; cell IDs read from
//     a .cdx (CDX::GetRefrKeys) keep the medium index, which picks the plugin's precombined mesh folder
//   - previs sees a medium plugin's doors open and close
//   - the previs object map (UpdateIDto3DMap) never gets medium form IDs: the engine keys precombined meshes there as
//     FD000000 | grid | index, so medium IDs would collide with them
//   - medium LAND is registered as a dynamic object instead, as the game does for LAND made at run time; otherwise a
//     worldspace with previs would never draw it. The same goes for the references in a medium cell's own previs
//   - with 254 full plugins and no medium ones, slot FD is the last full plugin's, and all of this leaves it alone
// Scripts that work out a record's ID from another one's get the record of their own plugin (Form.GetFormID, Game.GetForm).
// Everything that isn't a medium (FD) form ID goes to the original code, or to ESLTerrainFix's code where it patched
// first. These sites are patched when F4SE reports all plugins loaded, so the DLL load order doesn't matter.
// Settings: MediumMasters.ini next to the DLL, [Fixes] bTerrain=1, bPrecombinesPrevis=1, bScriptIDs=1 (0 turns a group off).

#include <windows.h>
#include <shlobj.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdarg>
#include <cctype>
#include <string>
#include <vector>

// ---------------------------------------------------------------------------------------------------------------
// Minimal F4SE 0.6.23 plugin interface (layouts from f4se/PluginAPI.h)

typedef uint32_t PluginHandle;

struct F4SEInterface {
    uint32_t f4seVersion;
    uint32_t runtimeVersion;
    uint32_t editorVersion;
    uint32_t isEditor;
    void* (*QueryInterface)(uint32_t id);
    PluginHandle (*GetPluginHandle)(void);
    uint32_t (*GetReleaseIndex)(void);
};

struct PluginInfo {
    uint32_t infoVersion;
    const char* name;
    uint32_t version;
};

struct F4SEMessagingInterface {
    struct Message {
        const char* sender;
        uint32_t type;
        uint32_t dataLen;
        void* data;
    };
    typedef void (*EventCallback)(Message* msg);
    enum {
        kMessage_PostLoad, kMessage_PostPostLoad, kMessage_PreLoadGame, kMessage_PostLoadGame,
        kMessage_PreSaveGame, kMessage_PostSaveGame, kMessage_DeleteGame, kMessage_InputLoaded,
        kMessage_NewGame, kMessage_GameLoaded, kMessage_GameDataReady
    };
    uint32_t interfaceVersion;
    bool (*RegisterListener)(PluginHandle listener, const char* sender, EventCallback handler);
    bool (*Dispatch)(PluginHandle sender, uint32_t messageType, void* data, uint32_t dataLen, const char* receiver);
};

static const uint32_t kInterface_Messaging = 1;
static const uint32_t kRuntime_1_10_163 = 0x010A0A30;
static const uint32_t kPluginVersion = 1;
static const char kVersionText[] = "1.0.0 beta 13";

// ---------------------------------------------------------------------------------------------------------------
// Game layout (1.10.163)

static uintptr_t g_base = 0;
static inline uintptr_t Addr(uint64_t va) { return g_base + (uintptr_t)(va - 0x140000000ULL); }

struct TESFile;  // opaque; fields read by offset below
static inline uint32_t& FileFlags(TESFile* f) { return *(uint32_t*)((char*)f + 0x334); }          // TES4 record flags
static inline uint8_t& FileCompileIndex(TESFile* f) { return *(uint8_t*)((char*)f + 0x370); }
static inline uint16_t& FileSmallIndex(TESFile* f) { return *(uint16_t*)((char*)f + 0x372); }
static inline const char* FileName(TESFile* f) { return (const char*)f + 0x70; }

static const uint32_t kFlag_Light = 0x200;
static const uint32_t kFlag_Medium = 0x400;

// TESFileCollection: BSTArray<TESFile*> files (0x00 data, 0x10 size), BSTArray<TESFile*> smallFiles (0x18, 0x28)
struct TESFileCollection {
    TESFile** files;
    uint32_t filesCapacity;
    uint32_t pad0C;
    uint32_t filesSize;
    uint32_t pad14;
    TESFile** smallFiles;
    uint32_t smallCapacity;
    uint32_t pad24;
    uint32_t smallSize;
    uint32_t pad2C;
};
static_assert(sizeof(TESFileCollection) == 0x30, "TESFileCollection layout");

static inline char* DataHandler() { return *(char**)Addr(0x1458cf080); }
static inline TESFileCollection* LiveCollection() {
    char* dh = DataHandler();
    return dh ? (TESFileCollection*)(dh + 0xfc0) : nullptr;
}

typedef void* (*GetFormByNumericID_t)(uint32_t id);              // TESForm::GetFormByNumericID   0x140152c90
typedef TESFile* (*TESForm_GetFile_t)(void* form, int index);     // TESForm::GetFile              0x140153690
typedef TESFile* (*GetFileForTempID_t)(uint32_t id);              // TESFile::GetFileForTempID     0x140133390

// ---------------------------------------------------------------------------------------------------------------
// Log: Documents\My Games\Fallout4\F4SE\MediumMasters.log

static FILE* g_log = nullptr;
static std::string g_myGamesDir;   // the Documents "My Games\Fallout4" folder, with a trailing backslash

static void OpenLog() {
    char docs[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_MYDOCUMENTS, NULL, SHGFP_TYPE_CURRENT, docs))) {
        g_myGamesDir = std::string(docs) + "\\My Games\\Fallout4\\";
        std::string dir = g_myGamesDir + "F4SE\\";
        CreateDirectoryA(dir.c_str(), NULL);
        g_log = fopen((dir + "MediumMasters.log").c_str(), "w");
    }
}

static void Log(const char* fmt, ...) {
    if (!g_log) return;
    va_list args;
    va_start(args, fmt);
    vfprintf(g_log, fmt, args);
    va_end(args);
    fputc('\n', g_log);
    fflush(g_log);
}

// ---------------------------------------------------------------------------------------------------------------
// The live list of medium files. Medium files are in neither of the engine's two arrays (full and light): each place
// that adds a compiled file asks first whether the file is listed already, and those checks (Hook_IsListed) put medium
// files here instead. A file's medium index is its place in this list, and never changes while the file is loaded.
// In the file itself the compile index (0x370) is FD and the small index (0x372) is the medium index << 4, so the sum
// that other plugins use, compileIndex << 24 | smallIndex << 12 | object ID, gives FDmmyyyy. The engine copies both
// fields to its per-thread clones of a file.

static const uint32_t kMaxMedium = 256;

struct MediumTable {
    volatile uint32_t count;      // raised after the entry is written, so readers on other threads never see an empty one
    TESFile* medium[kMaxMedium];
};
static MediumTable s_live;
static SRWLOCK s_liveLock = SRWLOCK_INIT;
// Stands in for a file that was deleted from the in-game mods menu until the reload that follows, so the medium indexes
// after it stay right. It has a plugin-like name, because a save made in between lists it. No plugin can have that name
alignas(16) static uint8_t s_removedFile[0x400];
static const char kRemovedName[] = "<removed>.esp";
static bool s_eslPrecombineChained = false;          // ESLTerrainFix had patched the precombine mesh-name mask
static bool s_warnedFullSlots = false;               // 254 full plugins and medium ones (see CheckFullSlots)
static bool s_warnedMediumLimit = false;

// Names of the medium files of the save being loaded, in that save's medium index order (from <save>.f4se or <save>.fos.mm)
static std::vector<std::string> s_saveMediumNames;
static bool s_haveSaveMediumNames = false;

static inline bool IsMediumFlagged(TESFile* f) {
    uint32_t flags = FileFlags(f);
    return (flags & kFlag_Medium) && !(flags & kFlag_Light);
}

// HEDR's next object ID (TESFile +0x330, low 24 bits; the engine later puts the compile index in the top byte)
static inline uint32_t NextObjectID(TESFile* f) { return *(uint32_t*)((char*)f + 0x330) & 0xFFFFFF; }

static inline MediumTable* Table() { return &s_live; }

// Whose form IDs are FDxxxxxx? The medium plugins', unless there are none and the 254th full plugin has slot FD. The code
// stubs compare with *s_mediumTop: FD, or a value that no top byte has. (While the lists are being emptied and filled again
// the last answer stands, so what is unloaded then is treated as it was when it was loaded.)
static volatile uint32_t s_mediumTopFallback = 0xFD;
static volatile uint32_t* s_mediumTop = &s_mediumTopFallback;      // in the code cave once that exists
static void SetMediumTop(bool fullPluginHasFD) { *s_mediumTop = fullPluginHasFD ? 0xFFFFFFFF : 0xFD; }
static inline bool IsMediumTop(uint32_t id) { return (id >> 24) == *s_mediumTop; }

// The live medium file with that index, or null (also for a removed one)
static inline TESFile* LiveMedium(uint32_t m) {
    if (m >= s_live.count) return nullptr;
    TESFile* f = s_live.medium[m];
    return (void*)f == (void*)s_removedFile ? nullptr : f;
}

// A file in the live medium list, or the engine's per-thread copy of one (same name)
static inline bool IsActiveMedium(TESFile* f, uint32_t* indexOut) {
    if (!f || FileCompileIndex(f) != 0xFD || (FileFlags(f) & kFlag_Light)) return false;
    uint32_t m = FileSmallIndex(f) >> 4;
    if (m >= s_live.count) return false;
    TESFile* listed = s_live.medium[m];
    if (listed != f && _stricmp(FileName(listed), FileName(f)) != 0) return false;   // a full plugin in slot FD
    if (indexOut) *indexOut = m;
    return true;
}

// ---------------------------------------------------------------------------------------------------------------
// Replacements

// TESFile::AdjustFormIDFileIndex (0x140131fa0): a file's own form ID -> its load-order form ID.
static void __cdecl Hook_AdjustFormIDFileIndex(TESFile* file, uint32_t* formID) {
    uint32_t sourceTop = *formID >> 24;   // FD when the ID is already a medium one (a save or another collection)
    ((uint8_t*)formID)[3] = 0;
    uint32_t flags = FileFlags(file);
    uint32_t m;
    if (flags & kFlag_Light) {
        *formID &= 0xFFF;
        *formID |= 0xFE000000;
        *formID |= (uint32_t)FileSmallIndex(file) << 12;
    } else if (IsActiveMedium(file, &m)) {
        uint32_t object = *formID & 0xFFFFFF;
        if (object > 0xFFFF && sourceTop != 0xFD) {
            static int warned = 0;
            if (warned++ < 20)
                Log("WARNING: %s has object ID %06X, above the medium limit FFFF; it is cut to %04X and may collide",
                    FileName(file), object, object & 0xFFFF);
        }
        *formID = 0xFD000000 | (m << 16) | (object & 0xFFFF);
    } else {
        *formID |= (uint32_t)FileCompileIndex(file) << 24;
    }
}

// Does this collection hold medium files? The live one has them in the medium list; the lists of a save or a form
// stream have them among the light files (after them, or between them in saves of beta 4 and older).
static bool CollectionHasMedium(TESFileCollection* coll) {
    if (coll == LiveCollection()) return Table()->count != 0;
    if (coll->filesSize > 0xFD) return false;   // 254 full plugins: FD is the last one's slot
    for (uint32_t i = 0; i < coll->smallSize; i++) {
        TESFile* f = coll->smallFiles[i];
        if (f && !(FileFlags(f) & kFlag_Light) && (FileFlags(f) & kFlag_Medium)) return true;
    }
    return false;
}

// The m-th medium file of a collection
static TESFile* MediumOf(TESFileCollection* coll, uint32_t m) {
    if (coll == LiveCollection()) {
        return LiveMedium(m);
    }
    uint32_t n = 0;
    for (uint32_t i = 0; i < coll->smallSize; i++) {
        TESFile* f = coll->smallFiles[i];
        if (f && !(FileFlags(f) & kFlag_Light) && (FileFlags(f) & kFlag_Medium)) {
            if (n == m) return f;
            n++;
        }
    }
    return nullptr;
}

// The file a form ID belongs to, in a collection (0x140128bb0, and the core of the other lookups).
static TESFile* __cdecl Hook_CollectionLookup(TESFileCollection* coll, uint32_t formID) {
    uint32_t top = formID >> 24;
    if (top == 0xFE) {
        uint32_t i = (formID >> 12) & 0xFFF;
        return i < coll->smallSize ? coll->smallFiles[i] : nullptr;
    }
    if (top == 0xFD && CollectionHasMedium(coll))
        return MediumOf(coll, (formID >> 16) & 0xFF);
    return top < coll->filesSize ? coll->files[top] : nullptr;
}

static TESFile* __cdecl Hook_LiveLookup(uint32_t formID) {
    TESFileCollection* coll = LiveCollection();
    return coll ? Hook_CollectionLookup(coll, formID) : nullptr;
}

// TESDataHandler::GetCompiledFileForFormID (0x14011ae30)
static TESFile* __cdecl Hook_GetCompiledFileForFormID(char* dataHandler, uint32_t formID) {
    return Hook_CollectionLookup((TESFileCollection*)(dataHandler + 0xfc0), formID);
}

// BGSConstructFormsInAllFilesMap::GetFileForFormID (0x140179780)
static TESFile* __cdecl Hook_ConstructFormsGetFile(void* self, uint32_t formID) {
    (void)self;
    void* form = ((GetFormByNumericID_t)Addr(0x140152c90))(formID);
    if (form) return ((TESForm_GetFile_t)Addr(0x140153690))(form, -1);
    if ((formID >> 24) == 0) {
        TESFile* f = ((GetFileForTempID_t)Addr(0x140133390))(formID);
        if (f) return f;
    }
    return Hook_LiveLookup(formID);
}

// A loaded plugin of that name, whatever type it has now. Mediums first: they are the usual answer.
static TESFile* LiveFileByName(const std::string& name) {
    MediumTable* t = Table();
    for (uint32_t i = 0; i < t->count; i++)
        if (LiveMedium(i) && _stricmp(FileName(t->medium[i]), name.c_str()) == 0) return t->medium[i];
    TESFileCollection* coll = LiveCollection();
    if (!coll) return nullptr;
    for (uint32_t i = 0; i < coll->filesSize; i++)
        if (coll->files[i] && _stricmp(FileName(coll->files[i]), name.c_str()) == 0) return coll->files[i];
    for (uint32_t i = 0; i < coll->smallSize; i++)
        if (coll->smallFiles[i] && _stricmp(FileName(coll->smallFiles[i]), name.c_str()) == 0) return coll->smallFiles[i];
    return nullptr;
}

// A form ID from a save, whose file is now `file`, in the current load order. The plugin may have changed type since
// the save, so the load-order digits of the old type (FEmmm, FDmm) must not end up in the object ID. 0 if the ID can't
// exist in the file any more.
static uint32_t SavedIDToLive(TESFile* file, uint32_t formID, bool wasMedium) {
    uint32_t id = formID & 0xFFFFFF;
    if (wasMedium) {
        id &= 0xFFFF;
        if ((FileFlags(file) & kFlag_Light) && id > 0xFFF) return 0;   // now light: no room for it
    } else if (IsActiveMedium(file, nullptr)) {
        if ((formID >> 24) == 0xFE) id &= 0xFFF;
        else if (id > 0xFFFF) return 0;   // was full: the record was renumbered, and cutting the ID would give another one
    }
    Hook_AdjustFormIDFileIndex(file, &id);
    return id;
}

// Save load: a form ID in the save's load order -> the current load order (0x140cde410). 0 if its file is gone.
static uint32_t __cdecl Hook_SaveConvertFormID(TESFileCollection* saveColl, uint32_t formID) {
    TESFile* file = nullptr;
    bool wasMedium = false;
    if ((formID >> 24) == 0xFD && s_haveSaveMediumNames) {
        uint32_t m = (formID >> 16) & 0xFF;
        if (m < s_saveMediumNames.size()) file = LiveFileByName(s_saveMediumNames[m]);
        wasMedium = true;
    } else {
        file = Hook_CollectionLookup(saveColl, formID);
        wasMedium = (formID >> 24) == 0xFD && CollectionHasMedium(saveColl);
    }
    return file ? SavedIDToLive(file, formID, wasMedium) : 0;
}

// Puts a medium-flagged file in the medium list. False: it can't be medium and loads as a full plugin.
static bool AddMedium(TESFile* file) {
    AcquireSRWLockExclusive(&s_liveLock);
    uint32_t m = s_live.count;
    for (uint32_t i = 0; i < m; i++)
        if (s_live.medium[i] == file) {
            ReleaseSRWLockExclusive(&s_liveLock);
            return true;
        }
    bool ok = false;
    if (NextObjectID(file) > 0x10000) {
        // A plugin whose header says it has used object IDs above FFFF can't be medium (its records would be cut and
        // collide): the flag may be there by accident
        Log("WARNING: %s has the medium flag but its header's next object ID is %06X (above 010000); it loads as "
            "a full plugin. If it is meant to be medium, run the FO4Edit script on it again.",
            FileName(file), NextObjectID(file));
        FileFlags(file) &= ~kFlag_Medium;
    } else if (m >= kMaxMedium) {
        if (!s_warnedMediumLimit) Log("ERROR: more than 256 medium plugins; %s and later ones load as full plugins", FileName(file));
        s_warnedMediumLimit = true;
    } else {
        // As TESFile::SetCompileIndex (0x1401304E0), without its last step: that gives each compile index but FE a disk
        // page cache, which files that share an index can't share
        uint32_t& next = *(uint32_t*)((char*)file + 0x330);
        next = (next & 0xFFFFFF) | 0xFD000000;
        FileCompileIndex(file) = 0xFD;
        FileSmallIndex(file) = (uint16_t)(m << 4);
        s_live.medium[m] = file;
        MemoryBarrier();
        s_live.count = m + 1;
        SetMediumTop(false);
        Log("medium %02X: %s (form IDs FD%02X0001-FD%02XFFFF)", m, FileName(file), m, m);
        ok = true;
    }
    ReleaseSRWLockExclusive(&s_liveLock);
    return ok;
}

// TESFileCollection::IsInCollection (0x140129850) where a compiled file is about to be added (3 calls). A medium file
// goes in the medium list here and counts as listed, so the engine doesn't add it to an array of its own.
static bool __cdecl Hook_IsListed(TESFileCollection* coll, TESFile* file) {
    for (uint32_t i = 0; i < coll->filesSize; i++)
        if (coll->files[i] == file) return true;
    for (uint32_t i = 0; i < coll->smallSize; i++)
        if (coll->smallFiles[i] == file) return true;
    return coll == LiveCollection() && IsMediumFlagged(file) && AddMedium(file);
}

// Replaces the GetSmallFile call where a file is put in the full or light array
static bool __cdecl Hook_IsSmallForCollection(TESFile* file) {
    if (FileFlags(file) & kFlag_Light) return true;
    TESFileCollection* coll = LiveCollection();
    if (coll) SetMediumTop(coll->filesSize >= 0xFD && Table()->count == 0);   // this full plugin comes next
    return false;
}

// TESDataHandler::HotLoadPlugin has its own copy of that code: 0 full, 1 light, 2 listed as medium
static uint32_t __cdecl Hook_HotLoadKind(TESFile* file) {
    if (IsMediumFlagged(file) && AddMedium(file)) return 2;
    return Hook_IsSmallForCollection(file) ? 1 : 0;
}

// What the engine does with every file of its two arrays, for the medium list:
typedef bool (*FileOpen_t)(TESFile*, uint32_t, bool);   // TESFile::OpenTES          0x14012e470
typedef void (*FileFn_t)(TESFile*);                     // RemoveFromOwnedIDMap 0x140133420, ClearCompileIndex 0x140130530

// ... TESDataHandler::CompileFiles opens them and adds up their record counts (0x1458d3058)
static void __cdecl Hook_OpenMediums() {
    for (uint32_t i = 0; i < s_live.count; i++) {
        TESFile* f = LiveMedium(i);
        if (!f) continue;
        if (((FileOpen_t)Addr(0x14012e470))(f, 0, false)) *(uint32_t*)Addr(0x1458d3058) += *(uint32_t*)((char*)f + 0x32c);
    }
}

// ... TESDataHandler::ClearData frees their temporary IDs, clears their compile index and empties the arrays
static void __cdecl Hook_ClearMediums() {
    AcquireSRWLockExclusive(&s_liveLock);
    uint32_t count = s_live.count;
    for (uint32_t i = 0; i < count; i++) {
        TESFile* f = LiveMedium(i);
        if (!f) continue;
        ((FileFn_t)Addr(0x140133420))(f);
        ((FileFn_t)Addr(0x140130530))(f);
    }
    s_live.count = 0;
    ReleaseSRWLockExclusive(&s_liveLock);
}

// ... TESDataHandler::RemoveListFile takes a file out before it is deleted
static void __cdecl Hook_RemoveMedium(TESFile* file) {
    AcquireSRWLockExclusive(&s_liveLock);
    for (uint32_t i = 0; i < s_live.count; i++)
        if (s_live.medium[i] == file) {
            memcpy(s_removedFile + 0x70, kRemovedName, sizeof(kRemovedName));
            s_live.medium[i] = (TESFile*)s_removedFile;
        }
    ReleaseSRWLockExclusive(&s_liveLock);
}

// ... TESDataHandler::CheckModsLoaded: is any plugin loaded that isn't official?
static bool __cdecl Hook_AnyMedium() { return s_live.count != 0; }

// The plugin lists the engine writes to a save (BGSSaveLoadGame::SavePluginList) and to a form stream
// (BGSFormStreamer::WriteHeader) have full and light plugins only. Both functions get a TESDataHandler pointer whose
// light array is the light files followed by the medium ones: light files keep the index their form IDs have, and the
// save's own list still names every plugin. Those functions read nothing else through the pointer.
struct ListView {
    std::vector<TESFile*> small;
    TESFileCollection coll;
};
static char* MakeListView(ListView* view) {
    TESFileCollection* live = LiveCollection();
    view->small.assign(live->smallFiles, live->smallFiles + live->smallSize);
    for (uint32_t i = 0; i < s_live.count; i++) view->small.push_back(s_live.medium[i]);
    view->coll = *live;
    view->coll.smallFiles = view->small.data();
    view->coll.smallSize = view->coll.smallCapacity = (uint32_t)view->small.size();
    return (char*)&view->coll - 0xfc0;
}
static ListView s_saveView, s_streamView;
static char* __cdecl Hook_SaveListView() { return MakeListView(&s_saveView); }
static char* __cdecl Hook_StreamListView() { return MakeListView(&s_streamView); }

// The page cache step of TESFile::GetThreadSafeFileForThread, which clones a file for another thread: not for medium
// files (see AddMedium). A full plugin can only have FD if there are 254 of them.
typedef void (*AttachCache_t)(void* stream, void* cache, uint32_t index);   // BSFile::SetPageCache 0x141b55bd0
static void __cdecl Hook_AttachCache(void* stream, void* cache, uint32_t index) {
    TESFileCollection* coll = LiveCollection();
    if ((index & 0xFF) == 0xFD && s_live.count != 0 && coll && coll->filesSize <= 0xFD) return;
    ((AttachCache_t)Addr(0x141b55bd0))(stream, cache, index);
}

// TESObjectREFR::InitItemImpl asks whether a reference is new in its file by comparing the form ID's top byte with
// the file's compile index, which is FD for medium files.
static uint8_t __cdecl Hook_CompileIndexForIDs(TESFile* file) {
    if (IsActiveMedium(file, nullptr)) return 0xFD;
    return FileCompileIndex(file);
}

// The 9 places that mask a form ID to the file's own object ID: 0xFFF light, 0xFFFF medium, 0xFFFFFF full.
static uint32_t __cdecl Hook_LocalIDMask(TESFile* file) {
    if (!file) return 0xFFFFFF;
    if (FileFlags(file) & kFlag_Light) return 0xFFF;
    if (IsActiveMedium(file, nullptr)) return 0xFFFF;
    return 0xFFFFFF;
}

// Precombined mesh names: the cell's form ID masked to its file's own ID (vanilla masks everything with 0xFFFFFF).
static uint32_t __cdecl Hook_PrecombineLocalID(uint32_t formID, TESFile* file) {
    if (file && IsActiveMedium(file, nullptr)) return formID & 0xFFFF;
    // ESLTerrainFix's mask at 0x14036A26C lies inside this region: keep what it does (light cell -> 3-digit ID)
    if (s_eslPrecombineChained && (formID >> 24) == 0xFE) return formID & 0xFFF;
    return formID & 0xFFFFFF;
}

static int CheckPatchesIntact(const char* when);
static void CheckFullSlots();
static void ApplyDeferred();

// ---------------------------------------------------------------------------------------------------------------
// Terrain, previs and .cdx for medium plugins. Each hook handles only FD (medium) form IDs and passes everything else
// to what was there before: the original game code, or ESLTerrainFix's code where it had patched the site.

static HMODULE g_self = nullptr;

static int GetSetting(const char* key, int def) {
    char path[MAX_PATH] = {0};
    GetModuleFileNameA(g_self, path, MAX_PATH);
    char* dot = strrchr(path, '.');
    if (dot) strcpy(dot, ".ini");
    return (int)GetPrivateProfileIntA("Fixes", key, def, path);
}

// --- terrain: medium-aware form/group-label check, only inside the LAND reload's two searches
static DWORD g_tls = TLS_OUT_OF_INDEXES;
static inline bool InTerrainLoad() {
    DWORD err = GetLastError();
    bool in = g_tls != TLS_OUT_OF_INDEXES && TlsGetValue(g_tls) != nullptr;
    SetLastError(err);
    return in;
}
struct TerrainScope {
    void* prev;
    TerrainScope() {
        DWORD err = GetLastError();
        prev = TlsGetValue(g_tls);
        TlsSetValue(g_tls, (void*)1);
        SetLastError(err);
    }
    ~TerrainScope() {
        DWORD err = GetLastError();
        TlsSetValue(g_tls, prev);
        SetLastError(err);
    }
};

typedef bool (*LabelCheck_t)(const char* form, uint32_t label);
typedef bool (*FindForm_t)(void* file, void* form);                                            // TESFile::FindForm 0x140130A20
typedef bool (*FindLand_t)(void* world, int32_t x, int32_t y, void** file, uint32_t* offset);  // TESWorldSpace::FindLandDataInFile 0x140492D60
typedef uint32_t (*CdxIndex_t)(TESFile* file);
static LabelCheck_t s_prevLabelCheck = nullptr;   // ESLTerrainFix's check, or null for the original test
static FindForm_t s_prevFindForm = nullptr;       // the original function or ESLTerrainFix's wrapper
static FindLand_t s_prevFindLand = nullptr;
static CdxIndex_t s_prevCdxIndex = nullptr;       // ESLTerrainFix's index stub, or null for the plain compile index

static volatile LONG s_terrainMatches = 0;

// Replaces 0x1401547E0: rcx = form, edx = group label (a file-local FormID), returns al
static bool __cdecl Hook_FormMatchesGroupLabel(const char* form, uint32_t label) {
    uint32_t id = *(const uint32_t*)(form + 0x14);
    if (IsMediumTop(id) && InTerrainLoad()) {
        bool match = (label & 0xFFFFFF) == (id & 0xFFFF);
        if (match) {
            LONG n = InterlockedIncrement(&s_terrainMatches);
            if (n <= 10) Log("medium terrain match #%ld: form %08X <- group label %08X", n, id, label);
        }
        return match;
    }
    if (s_prevLabelCheck) return s_prevLabelCheck(form, label);
    return ((id ^ label) & 0xFFFFFF) == 0;
}

static bool __cdecl Hook_FindFormForLand(void* file, void* form) {
    TerrainScope scope;
    return s_prevFindForm(file, form);
}
static bool __cdecl Hook_FindLandDataForLand(void* world, int32_t x, int32_t y, void** file, uint32_t* offset) {
    TerrainScope scope;
    return s_prevFindLand(world, x, y, file, offset);
}

// --- .cdx: the index passed to BGSCombinedCellGeometryDB::CDX::Register: FD | medium index << 8 for a medium plugin,
// otherwise what was there before
static uint32_t __cdecl Hook_CdxIndex(TESFile* file) {
    uint32_t m;
    if (IsActiveMedium(file, &m)) return 0xFD | (m << 8);
    if (s_prevCdxIndex) return s_prevCdxIndex(file);
    return FileCompileIndex(file);
}

// F4SE's ResolveFormId (co-save data of other F4SE plugins) knows only full and light plugins: medium ones go first
typedef bool (*ResolveFormId_t)(uint32_t formId, uint32_t* formIdOut);
static ResolveFormId_t s_f4seResolveFormId = nullptr;

static volatile LONG s_f4seMediumResolved = 0, s_f4seMediumDropped = 0;   // medium IDs F4SE asked about during one load
static volatile LONG* s_visSkipped = nullptr;   // count of FD registrations kept out of the previs object map (in the cave)
static volatile LONG s_landDynamic = 0;         // medium LAND registered as a dynamic object
static bool s_loadingSave = false;              // between F4SE's PreLoadGame and PostLoadGame messages

// The plugin list of the save being loaded (BGSSaveLoadGame starts with it; LoadPluginList, 0x140cdf6d0, fills it
// before any form ID or co-save is read). Null outside a load: its file pointers may be out of date.
static TESFileCollection* SaveCollection() {
    return s_loadingSave ? *(TESFileCollection**)Addr(0x145a73360) : nullptr;
}

// Co-save form IDs that were medium in the save, or whose plugin is medium now. False: not one of those, F4SE's own
// function handles it. (For a plugin that is medium now, F4SE would answer FE000xxx, another plugin's ID: it reads the
// compile index FE as a full slot.) *idOut is 0 when the plugin is gone.
static bool ResolveSavedMedium(uint32_t formId, uint32_t* idOut) {
    uint32_t top = formId >> 24;
    if (top == 0xFF) return false;
    TESFileCollection* save = SaveCollection();
    if (top == 0xFD && (s_haveSaveMediumNames || (save && CollectionHasMedium(save)))) {
        *idOut = Hook_SaveConvertFormID(save, formId);
    } else if (top == 0xFD && !save && Table()->count != 0) {
        uint32_t m = (formId >> 16) & 0xFF;
        TESFile* file = LiveMedium(m);
        *idOut = file ? SavedIDToLive(file, formId, true) : 0;
    } else {
        TESFile* file = save ? Hook_CollectionLookup(save, formId) : nullptr;
        if (!file || !IsActiveMedium(file, nullptr)) return false;
        *idOut = SavedIDToLive(file, formId, false);
    }
    InterlockedIncrement(*idOut ? &s_f4seMediumResolved : &s_f4seMediumDropped);
    return true;
}

static bool Hook_F4SEResolveFormId(uint32_t formId, uint32_t* formIdOut) {
    uint32_t id = 0;
    if (ResolveSavedMedium(formId, &id)) {
        if (id) *formIdOut = id;
        return id != 0;
    }
    return s_f4seResolveFormId ? s_f4seResolveFormId(formId, formIdOut) : false;
}

// Terrain in cells with previs (TESObjectLAND::Attach3D, 0x1403a18f0). While previs is active the game draws only what
// it finds by form ID in the previs object map, and what is on its list of dynamic objects. Medium LAND can't be in the
// map (see the previs map patch), so it goes on the list, the way the game treats LAND made at run time: its node is
// registered as a dynamic object, and its visibility callback, which turns the cell's grass on and off, is keyed by the
// node. TESObjectLAND::Detach3D always takes back both kinds of registration. Calling this for a cell that is loaded
// but not attached is safe: TESObjectLAND::UpdateCullState hides the terrain until the cell is attached.
struct VisCallback {
    void* fn;
    void* cell;
};
typedef void (*UpdateIDto3DMap_t)(uint32_t id, void* obj);
typedef void (*AddCallbackForID_t)(uint32_t id, const VisCallback* cb);
typedef void (*AddCallbackForObj_t)(void* obj, const VisCallback* cb);
typedef void (*RegisterDynamicObject_t)(void* visibilityData, void* obj);
typedef void* (*GetChildNode_t)(void* cell, uint32_t child);

static void __cdecl Hook_LandUpdateMap(uint32_t id, void* landNode) {
    if (!IsMediumTop(id)) {
        ((UpdateIDto3DMap_t)Addr(0x142809160))(id, landNode);
        return;
    }
    if (!landNode) return;
    ((RegisterDynamicObject_t)Addr(0x1427af460))(*(void**)Addr(0x1458d0aa8), landNode);
    InterlockedIncrement(&s_landDynamic);
}

static void __cdecl Hook_LandAddCallback(uint32_t id, const VisCallback* cb) {
    if (!IsMediumTop(id)) {
        ((AddCallbackForID_t)Addr(0x142809310))(id, cb);
        return;
    }
    void* landNode = cb->cell ? ((GetChildNode_t)Addr(0x140109d10))(cb->cell, 2) : nullptr;
    if (landNode) ((AddCallbackForObj_t)Addr(0x142809720))(landNode, cb);
}

// A cell's own previs references (its XPRI list: loose statics and doors that previs hides and shows one by one).
// TESObjectREFR::RegisterWithPrecomputedVisibility (0x140401640) doesn't put them on the list of dynamic objects, because
// the previs object map has them; but previs looks its references up in slots 01-FE without FD, so it never finds a medium
// one, and nothing would draw it. For a medium reference the function is told that it is a loose one, after its door state
// is recorded as for the others. The matching Unregister function takes back both kinds, so it needs no change.
typedef bool (*UsesStaticVisibility_t)(void* ref, bool* occludes);         // 0x140401550
typedef void* (*GetExtraByType_t)(void* extraList, uint8_t type);          // ExtraDataList::GetByType 0x1400436a0
typedef void (*SetDoorIDOpen_t)(uint32_t id, bool open);                   // 0x1427b0320
static volatile LONG s_refDynamic = 0;          // times a medium previs reference was registered as a dynamic object

static bool __cdecl Hook_RegisterStaticRef(void* ref, bool* occludes) {
    bool isStatic = ((UsesStaticVisibility_t)Addr(0x140401550))(ref, occludes);
    uint32_t id = *(uint32_t*)((char*)ref + 0x14);
    if (!isStatic || !IsMediumTop(id)) return isStatic;
    if (((GetExtraByType_t)Addr(0x1400436a0))(*(void**)((char*)ref + 0x100), 0x6D)) ((SetDoorIDOpen_t)Addr(0x1427b0320))(id, false);
    InterlockedIncrement(&s_refDynamic);
    return false;
}

typedef bool (*ResolveHandle_t)(uint64_t handle, uint64_t* handleOut);
static ResolveHandle_t s_f4seResolveHandle = nullptr;

// F4SE's ResolveHandle (object handles in co-saves: the form ID is the low 32 bits)
static bool Hook_F4SEResolveHandle(uint64_t handle, uint64_t* handleOut) {
    uint32_t id = 0;
    if (ResolveSavedMedium((uint32_t)handle, &id)) {
        if (id) *handleOut = (handle & 0xFFFFFFFF00000000ULL) | id;
        return id != 0;
    }
    return s_f4seResolveHandle ? s_f4seResolveHandle(handle, handleOut) : false;
}

// ---------------------------------------------------------------------------------------------------------------
// Save companion file: <save>.fos.mm, the save's medium plugins in medium index order. Lines: "MediumMasters 2 <count>",
// one plugin name each, "end". A file that is cut short is not used: a wrong order would give every FD form ID in the save
// to the wrong plugin. Format 1 (beta 1) has only the names, so a cut between two lines can't be recognised there.
//
// The same text is also a record in F4SE's co-save (<save>.f4se), which save managers copy along with the save. Either
// file can be left behind from another save of the same name (a locked or read-only file, a partly restored backup), so
// when the two differ, the plugin list inside the save itself decides; if it can't, the co-save's list is used. The
// co-save is read here as a file, because F4SE only hands out its records after the game has converted the save's form IDs.

static const uint32_t kCoSaveUID = 0x4D4D6173;    // 'MMas'
static const uint32_t kCoSaveList = 0x4D4C5354;   // 'MLST'
static bool s_coSaveList = false;                 // F4SE calls OnF4SESave on every save

static std::string SavePath(const char* saveName, const char* extension) {
    std::string local = "Saves\\";
    char buf[MAX_PATH];
    const char* inis[] = {"Fallout4Custom.ini", "Fallout4.ini"};
    for (const char* ini : inis) {
        std::string path = g_myGamesDir + ini;
        if (GetPrivateProfileStringA("General", "sLocalSavePath", "", buf, sizeof(buf), path.c_str()) > 0) {
            local = buf;
            break;
        }
    }
    if (!local.empty() && local.back() != '\\' && local.back() != '/') local += "\\";
    return g_myGamesDir + local + saveName + extension;
}

// The live medium plugins as the text both files hold
static std::string MediumListText(const MediumTable* t) {
    std::string text = "MediumMasters 2 " + std::to_string(t->count) + "\n";
    for (uint32_t i = 0; i < t->count; i++) text += std::string(FileName(t->medium[i])) + "\n";
    return text + "end\n";
}

static void WriteSaveMediumList(const char* saveName) {
    std::string path = SavePath(saveName, ".fos.mm");
    MediumTable* t = Table();
    if (t->count == 0) {
        if (!DeleteFileA(path.c_str()) && GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES)
            Log("ERROR: the old %s could not be deleted: delete it before loading this save", path.c_str());
        return;
    }
    // Written under another name and then moved into place, so a crash or a full disk can't leave half a list
    std::string temp = path + ".tmp";
    std::string text = MediumListText(t);
    FILE* f = fopen(temp.c_str(), "wb");
    bool ok = f != nullptr;
    if (f) {
        ok = fwrite(text.data(), 1, text.size(), f) == text.size();
        ok = fclose(f) == 0 && ok;
    }
    if (ok && MoveFileExA(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return;
    Log("ERROR: could not write %s: %s", path.c_str(),
        s_coSaveList ? "only F4SE's co-save records this save's medium plugins; keep the .f4se file with it"
                     : "nothing records this save's medium plugins; keep the medium load order as it is, or save again");
    DeleteFileA(temp.c_str());
    // an older save's list under this name would be worse than none
    if (!DeleteFileA(path.c_str()) && GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES)
        Log("ERROR: the old %s could not be deleted either: delete it before loading this save", path.c_str());
}

static bool IsPluginName(const std::string& s) {
    if (s.size() < 5) return false;
    const char* ext = s.c_str() + s.size() - 4;
    return _stricmp(ext, ".esp") == 0 || _stricmp(ext, ".esm") == 0 || _stricmp(ext, ".esl") == 0;
}

// The names in a companion file's text; false if it is not a complete list
static bool ParseSaveMediumList(const std::string& text, std::vector<std::string>* names) {
    std::vector<std::string> lines;
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) return false;   // every line is ended when it is written
        std::string line = text.substr(at, end - at);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
        at = end + 1;
    }
    if (lines.empty()) return false;
    static const char kHeader[] = "MediumMasters 2 ";
    if (lines[0].compare(0, sizeof(kHeader) - 1, kHeader) == 0) {
        size_t count = strtoul(lines[0].c_str() + sizeof(kHeader) - 1, nullptr, 10);
        if (lines.size() != count + 2 || lines.back() != "end") return false;
        lines.erase(lines.begin());
        lines.pop_back();
    }
    if (lines.empty() || lines.size() > kMaxMedium) return false;
    for (const std::string& line : lines)
        if (!IsPluginName(line)) return false;
    names->swap(lines);
    return true;
}

// The list in an F4SE co-save. False if there is none, or it is not complete.
// Layout (F4SE 0.6.23, Serialization.cpp): header { 'F4SE', format 1, F4SE version, runtime, plugin count }, then per
// plugin { uid, chunk count, length } and its chunks { type, version, length } with their data.
static bool ReadCoSaveMediumList(const std::string& path, std::vector<std::string>* names) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    bool found = false;
    uint32_t header[5], plugin[3], chunk[3];
    _fseeki64(f, 0, SEEK_END);
    int64_t size = _ftelli64(f), at = sizeof(header);
    _fseeki64(f, 0, SEEK_SET);
    if (fread(header, sizeof(header), 1, f) == 1 && header[0] == 0x45533446 && header[1] == 1) {   // "F4SE"
        while (!found && at + (int64_t)sizeof(plugin) <= size) {
            if (_fseeki64(f, at, SEEK_SET) != 0 || fread(plugin, sizeof(plugin), 1, f) != 1) break;
            at += sizeof(plugin);
            int64_t end = at + plugin[2];
            if (end > size) break;
            if (plugin[0] == kCoSaveUID) {
                for (uint32_t i = 0; i < plugin[1] && at + (int64_t)sizeof(chunk) <= end; i++) {
                    if (_fseeki64(f, at, SEEK_SET) != 0 || fread(chunk, sizeof(chunk), 1, f) != 1) break;
                    at += sizeof(chunk);
                    if (at + (int64_t)chunk[2] > end) break;
                    if (chunk[0] == kCoSaveList && chunk[1] == 1 && chunk[2] <= 0x20000) {   // 256 names fit easily
                        std::string text(chunk[2], '\0');
                        if (fread(&text[0], 1, text.size(), f) == text.size()) found = ParseSaveMediumList(text, names);
                        break;
                    }
                    at += chunk[2];
                }
                break;
            }
            at = end;
        }
    }
    fclose(f);
    return found;
}

static bool SameNames(const std::vector<std::string>& a, const std::vector<std::string>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (_stricmp(a[i].c_str(), b[i].c_str()) != 0) return false;
    return true;
}

// The save's own list of light-array plugins (light and medium), in index order. False if the file isn't laid out as
// expected. Layout (1.10.163, form version 68): "FO4_SAVEGAME", header size, header (its last 8 bytes are the screenshot's
// width and height), screenshot (4 bytes a pixel), form version (1 byte), game version (string), size of the plugin info,
// then the full plugins (1-byte count) and the light ones (2-byte count). Strings have a 2-byte length.
static bool ReadSaveSmallPlugins(const std::string& path, std::vector<std::string>* names) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    std::string info;
    char magic[12];
    uint32_t headerSize = 0, shot[2], infoSize = 0;
    uint8_t formVersion = 0;
    uint16_t length = 0;
    bool ok = fread(magic, sizeof(magic), 1, f) == 1 && memcmp(magic, "FO4_SAVEGAME", sizeof(magic)) == 0 &&
              fread(&headerSize, 4, 1, f) == 1 && headerSize >= 8 && headerSize <= 0x10000 &&
              _fseeki64(f, 16 + (int64_t)headerSize - 8, SEEK_SET) == 0 && fread(shot, sizeof(shot), 1, f) == 1 &&
              shot[0] <= 0x4000 && shot[1] <= 0x4000 && _fseeki64(f, (int64_t)shot[0] * shot[1] * 4, SEEK_CUR) == 0 &&
              fread(&formVersion, 1, 1, f) == 1 && formVersion >= 68 && fread(&length, 2, 1, f) == 1 && length <= 64 &&
              _fseeki64(f, length, SEEK_CUR) == 0 && fread(&infoSize, 4, 1, f) == 1 && infoSize >= 3 && infoSize <= 0x200000;
    if (ok) {
        info.resize(infoSize);
        ok = fread(&info[0], 1, infoSize, f) == infoSize;
    }
    fclose(f);
    if (!ok) return false;

    size_t at = 1;
    auto next = [&](std::string* out) {
        uint16_t n;
        if (info.size() - at < 2) return false;
        memcpy(&n, &info[at], 2);
        at += 2;
        if (info.size() - at < n) return false;
        out->assign(info, at, n);
        at += n;
        return true;
    };
    std::string name;
    for (uint32_t i = 0; i < (uint8_t)info[0]; i++)
        if (!next(&name)) return false;
    uint16_t count;
    if (info.size() - at < 2) return false;
    memcpy(&count, &info[at], 2);
    at += 2;
    names->clear();
    for (uint32_t i = 0; i < count; i++) {
        if (!next(&name)) return false;
        names->push_back(name);
    }
    return true;
}

// Whether a list of medium plugins can be the save's: all of them are in the save, in the same order. (The save doesn't
// say which of its light-array plugins were medium, so more than one list can fit.)
static bool FitsSave(const std::vector<std::string>& mediums, const std::vector<std::string>& saveSmall) {
    size_t found = 0;
    for (const std::string& name : saveSmall)
        if (found < mediums.size() && _stricmp(name.c_str(), mediums[found].c_str()) == 0) found++;
    return found == mediums.size();
}

// Whether they are the last plugins of the save's list, where beta 5 and later put them (beta 4 and older saved light and
// medium plugins mixed)
static bool EndsSave(const std::vector<std::string>& mediums, const std::vector<std::string>& saveSmall) {
    return mediums.size() <= saveSmall.size() &&
           SameNames(std::vector<std::string>(saveSmall.end() - mediums.size(), saveSmall.end()), mediums);
}

// The two lists differ and both fit the save: true if the .fos.mm one is the save's
static bool PreferFileList(const std::vector<std::string>& fromFile, const std::vector<std::string>& fromCoSave,
                           const std::vector<std::string>& saveSmall) {
    bool fileEnds = EndsSave(fromFile, saveSmall);
    if (fileEnds != EndsSave(fromCoSave, saveSmall)) return fileEnds;
    // If the .fos.mm list only continues the other one, it can't be wrong: the indexes they share mean the same
    // plugins. Otherwise there is no telling, and the co-save's list is used.
    return fromFile.size() > fromCoSave.size() &&
           SameNames(std::vector<std::string>(fromFile.begin(), fromFile.begin() + fromCoSave.size()), fromCoSave);
}

static void ReadSaveMediumList(const char* saveName) {
    s_saveMediumNames.clear();
    s_haveSaveMediumNames = false;
    std::string path = SavePath(saveName, ".fos.mm");
    std::vector<std::string> fromFile, fromCoSave;
    bool haveCoSave = ReadCoSaveMediumList(SavePath(saveName, ".f4se"), &fromCoSave);
    bool haveFile = false, fileThere = false;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        fileThere = true;
        std::string text;
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
        bool readOk = ferror(f) == 0;
        fclose(f);
        haveFile = readOk && ParseSaveMediumList(text, &fromFile);
        if (!haveFile) Log("ERROR: save %s: %s is incomplete and is not used", saveName, path.c_str());
    }
    // A list that can't be this save's was left by another save of that name
    std::vector<std::string> saveSmall;
    bool haveSmall = (haveCoSave || haveFile) && ReadSaveSmallPlugins(SavePath(saveName, ".fos"), &saveSmall);
    if (haveSmall && haveCoSave && !FitsSave(fromCoSave, saveSmall)) {
        Log("WARNING: save %s: the medium list in its F4SE co-save doesn't fit the save and is not used", saveName);
        haveCoSave = false;
    }
    if (haveSmall && haveFile && !FitsSave(fromFile, saveSmall)) {
        Log("WARNING: save %s: the medium list in %s doesn't fit the save and is not used", saveName, path.c_str());
        haveFile = false;
    }
    if (haveCoSave && haveFile && !SameNames(fromFile, fromCoSave)) {
        haveCoSave = !(haveSmall && PreferFileList(fromFile, fromCoSave, saveSmall));
        Log("WARNING: save %s: the medium lists in its .fos.mm and .f4se files differ; one was left by another save of that "
            "name. Using the one in the %s", saveName, haveCoSave ? "F4SE co-save" : ".fos.mm, which fits the save");
    }
    if (haveCoSave) {
        s_saveMediumNames.swap(fromCoSave);
    } else if (haveFile) {
        s_saveMediumNames.swap(fromFile);
    } else {
        // No medium plugins in that save, or neither file was kept with it: the save's own plugin order is used
        if (fileThere || Table()->count != 0)
            Log("save %s: no list of medium plugins (.fos.mm or F4SE co-save); using the save's own plugin order", saveName);
        return;
    }
    s_haveSaveMediumNames = true;
    Log("save %s: %u medium plugins recorded (%s)", saveName, (unsigned)s_saveMediumNames.size(),
        haveCoSave ? "F4SE co-save" : ".fos.mm");
}

// ---------------------------------------------------------------------------------------------------------------
// Scripts that work out form IDs
//
// Some scripts find a record of their own plugin by arithmetic: self.GetFormID() - <self's ID in the plugin> + <the other
// record's ID>, handed to Game.GetForm. In a full plugin that works for any ID. A converted plugin's records keep the last
// four digits of their old IDs at best, and the digits above them are the medium number now: old IDs that differ there
// (32884A and 1C15A5) make the result step out of the plugin's own 64K IDs into another medium plugin's, or out of slot FD.
// The script then gets nothing, or somebody else's record. (GetFormFromFile has no such trouble: it cuts the ID.)
//
// So: remember the medium forms whose IDs a script call stack asked for. When that stack then calls GetForm with an ID that
// nobody gave it, in a plugin it asked no ID of, the ID is the last one plus such a difference: its last four digits are
// looked up in the plugin of that last one. IDs that GetFormID ever gave out are left alone, whoever asks: those are kept
// and compared IDs, not worked out ones.

struct ScriptIDs {
    uint32_t stackID;
    uint32_t count;       // of ids in use; ids[0] is the last one asked for
    uint32_t ids[8];
    ULONGLONG time;
};
static const uint32_t kScriptStacks = 1024;
static const ULONGLONG kScriptIDLife = 60000;            // ms
static ScriptIDs s_scriptIDs[kScriptStacks];              // by stack ID, the newer stack wins
static uint32_t s_idsGivenOut[(1 << 24) / 32];            // one bit for each FDxxxxxx
static SRWLOCK s_scriptLock = SRWLOCK_INIT;
static volatile LONG s_scriptIDsFixed = 0;

static void ForgetScriptIDs() {                           // stack IDs start again with every load
    AcquireSRWLockExclusive(&s_scriptLock);
    memset(s_scriptIDs, 0, sizeof(s_scriptIDs));
    ReleaseSRWLockExclusive(&s_scriptLock);
}

static bool IsMediumID(uint32_t id) { return (id >> 24) == 0xFD && ((id >> 16) & 0xFF) < s_live.count; }

// Form.GetFormID (0x1413ee8c0)
static uint32_t __cdecl Hook_ScriptGetFormID(void* vm, uint32_t stackID, void* form) {
    (void)vm;
    uint32_t id = *(uint32_t*)((char*)form + 0x14);
    if (!IsMediumID(id)) return id;
    AcquireSRWLockExclusive(&s_scriptLock);
    s_idsGivenOut[(id & 0xFFFFFF) >> 5] |= 1u << (id & 31);
    ScriptIDs* e = &s_scriptIDs[stackID % kScriptStacks];
    if (e->stackID != stackID) { e->stackID = stackID; e->count = 0; }
    uint32_t at = 0;
    while (at < e->count && e->ids[at] != id) at++;
    if (at == e->count) {
        if (e->count < 8) e->count++;
        else at = 7;
    }
    memmove(&e->ids[1], &e->ids[0], at * sizeof(uint32_t));
    e->ids[0] = id;
    e->time = GetTickCount64();
    ReleaseSRWLockExclusive(&s_scriptLock);
    return id;
}

// The ID a script meant by `id`, or `id`
static uint32_t ScriptMeantID(uint32_t stackID, uint32_t id) {
    // The difference of two object IDs is less than a whole slot, so only FC-FE can come from a medium ID
    if ((id >> 24) < 0xFC || (id >> 24) > 0xFE || (id & 0xFFFF) == 0) return id;
    uint32_t last = 0;
    AcquireSRWLockShared(&s_scriptLock);
    const ScriptIDs* e = &s_scriptIDs[stackID % kScriptStacks];
    bool known = (id >> 24) == 0xFD && (s_idsGivenOut[(id & 0xFFFFFF) >> 5] >> (id & 31) & 1);
    if (!known && e->stackID == stackID && e->count && GetTickCount64() - e->time < kScriptIDLife) {
        last = e->ids[0];
        for (uint32_t i = 0; i < e->count; i++)
            if (e->ids[i] >> 16 == id >> 16) last = 0;    // in a plugin it asked an ID of: as it is
    }
    ReleaseSRWLockShared(&s_scriptLock);
    if (!last || !IsMediumID(last)) return id;
    uint32_t apart = id > last ? id - last : last - id;
    if (apart > 0xFFFFFF) return id;
    GetFormByNumericID_t find = (GetFormByNumericID_t)Addr(0x140152c90);
    uint32_t meant = (last & 0xFFFF0000) | (id & 0xFFFF);
    if (!find(meant)) return id;
    if (!IsMediumID(id) && find(id)) return id;           // a record of a full or light plugin: too far off to be chance
    return meant;
}

// Game.GetForm (0x1413c5850)
static void* __cdecl Hook_ScriptGetForm(void* vm, uint32_t stackID, void* unused, uint32_t id) {
    (void)vm;
    (void)unused;
    uint32_t meant = ScriptMeantID(stackID, id);
    if (meant != id && InterlockedIncrement(&s_scriptIDsFixed) <= 20)
        Log("script lookup: a script of %s worked out form ID %08X, outside its plugin; it gets %08X",
            FileName(LiveMedium((meant >> 16) & 0xFF)), id, meant);
    return ((GetFormByNumericID_t)Addr(0x140152c90))(meant);
}

static void OnF4SEMessage(F4SEMessagingInterface::Message* msg) {
    switch (msg->type) {
    case F4SEMessagingInterface::kMessage_PreSaveGame:
        if (msg->data) WriteSaveMediumList((const char*)msg->data);
        break;
    case F4SEMessagingInterface::kMessage_PreLoadGame:
        InterlockedExchange(&s_f4seMediumResolved, 0);
        InterlockedExchange(&s_f4seMediumDropped, 0);
        ForgetScriptIDs();
        s_loadingSave = true;
        s_saveMediumNames.clear();
        s_haveSaveMediumNames = false;
        if (msg->data) ReadSaveMediumList((const char*)msg->data);
        break;
    case F4SEMessagingInterface::kMessage_PostLoadGame:
        if (s_visSkipped)
            Log("previs map: %ld medium registrations kept out so far this session; %ld medium terrain cells and %ld medium previs "
                "references drawn as dynamic", *s_visSkipped, s_landDynamic, s_refDynamic);
        if (s_f4seMediumResolved || s_f4seMediumDropped)
            Log("F4SE co-save: %ld medium form IDs resolved, %ld dropped (plugin no longer loaded, or no room for the ID in its new type)",
                s_f4seMediumResolved, s_f4seMediumDropped);
        s_loadingSave = false;
        s_saveMediumNames.clear();
        s_haveSaveMediumNames = false;
        break;
    case F4SEMessagingInterface::kMessage_NewGame:
        ForgetScriptIDs();
        s_loadingSave = false;
        s_saveMediumNames.clear();
        s_haveSaveMediumNames = false;
        break;
    case F4SEMessagingInterface::kMessage_DeleteGame:
        if (msg->data) DeleteFileA(SavePath((const char*)msg->data, ".fos.mm").c_str());
        break;
    case F4SEMessagingInterface::kMessage_GameDataReady:
        if (msg->data) Log("data loaded: %u medium plugins", Table()->count);
        CheckPatchesIntact("data loaded");
        CheckFullSlots();
        break;
    case F4SEMessagingInterface::kMessage_PostLoad:
        ApplyDeferred();
        CheckPatchesIntact("all F4SE plugins loaded");
        break;
    }
}

// ---------------------------------------------------------------------------------------------------------------
// Patching

struct Site {
    const char* name;
    uint64_t va;
    const char* original;   // hex of the bytes the patch replaces
};

// Every byte a patch overwrites, as in the 1.10.163 executable.
static const Site kSites[] = {
    {"LoadTESInfo clear mask", 0x14012f2b6, "81a7340300006efcffff"},
    {"LoadTESInfo keep mask", 0x14012f2cd, "2591030000"},
    {"AdjustFormIDFileIndex", 0x140131fa0, "c64203008b"},
    {"AddCompiledFile", 0x1401158e3, "e898c60100"},
    {"CompileFiles 1", 0x140116dd0, "e8abb10100"},
    {"CompileFiles 2", 0x140116ef0, "e88bb00100"},
    {"HotLoadPlugin", 0x14011c318, "498bcde8605c0100"},
    {"AddCompiledFile: is it listed", 0x1401158d7, "e8743f0100"},
    {"CompileFiles 1: is it listed", 0x140116dc0, "e88b2a0100"},
    {"CompileFiles 2: is it listed", 0x140116ee4, "e867290100"},
    {"CompileFiles: open files", 0x140116fab, "8b85e80f0000"},
    {"ClearData", 0x1401179fe, "4d8daec00f0000"},
    {"RemoveListFile", 0x1401155c6, "488d8dc00f0000"},
    {"SavePluginList", 0x140cdf58d, "488b3decfabe04"},
    {"FormStreamer WriteHeader", 0x14030bbc2, "488b1db7345c05"},
    {"Thread clone page cache", 0x140132cd0, "e8fb2ea201"},
    {"TESObjectREFR::InitItemImpl compile index", 0x1403ed60e, "e8bd2ed4ff"},
    {"SCOL InitItemImpl mask", 0x1402fcea4, "e8d750e3ff84c0740eb9ff0f0000eb0c"},
    {"SCOL BuildCreatedNIFName mask", 0x1402fe880, "e8fb36e3ff84c0740eb9ff0f0000eb0c"},
    {"FaceGen file name mask", 0x1405b5867, "e814c7b7ffb9ffffff00baff0f000084c00f45ca"},
    {"Response audio mask", 0x140612580, "e8fbf9b1ff84c0b8ff0f00007505"},
    {"FaceGen tint mask", 0x140693af9, "e882e4a9ffb9ff0f0000bfffffff0084c0"},
    {"Holotape mask", 0x140b835fc, "e87fe95aff84c0b8ff0f00007505"},
    {"Cell block key mask", 0x1403ae771, "e80a38d8ff84c0b8ff0f00007505"},
    {"Cell sub-block key mask", 0x1403ae801, "e87a37d8ff84c0b8ff0f00007505"},
    {"Collection lookup", 0x140128bb0, "8bc24c8bc1"},
    {"GetCompiledFileForFormID", 0x14011ae30, "488bc18bca"},
    {"ConstructForms GetFileForFormID", 0x140179780, "40534883ec"},
    {"Save form ID conversion", 0x140cde410, "4883ec288b"},
    {"ReadForm lookup", 0x14030c093,
     "8bc848897c2438c1e91881f9fe0000007515c1e80c25ff0f00003b4248734f8bc8488b4238eb093b4a307342488b4220488b3cc8"},
    {"Voice path lookup", 0x14061362a,
     "488b154fba2b058bc8c1e91881f9fe000000751bc1e80c25ff0f00003b82e80f000073728bc8488b82d80f0000eb0f3b8ad00f0000735f488b82c00f0000488b1cc8"},
};

// Precombine lookup region, patched with the deferred group: bytes 9-14 are "and ebp, 0FFFFFFh", which ESLTerrainFix
// may have replaced with a call to its stub
static const char kPrecombineRegion[] =
    "488b15164e56058bc881e5ffffff00c1e91881f9fe000000751bc1e80c25ff0f00003b82e80f0000734e8bc8488b82d80f0000eb0f3b8ad00f0000733b488b82c00f0000488b1cc8";

// What ESLTerrainFix 1.2 leaves at its targets (the start of each of its stubs)
static const char kEslMaskEbpStub[] = "5089e8c1e8183dfe000000";
static const char kEslMaskEcxStub[] = "5089c8c1e8183dfe000000";
static const char kEslMaskEdiStub[] = "5089f8c1e8183dfe000000";   // 1.3 and later
static const char kEslCdxIndexStub[] = "0fb681700300003dfe000000";
static const char kEslCdxKeyStub[] = "514c89e948c1e908";

static std::vector<uint8_t> Hex(const char* s) {
    std::vector<uint8_t> out;
    for (size_t i = 0; s[i] && s[i + 1]; i += 2) {
        char b[3] = {s[i], s[i + 1], 0};
        out.push_back((uint8_t)strtoul(b, nullptr, 16));
    }
    return out;
}

static bool BytesAt(uintptr_t at, const char* hex) {
    std::vector<uint8_t> want = Hex(hex);
    return memcmp((void*)at, want.data(), want.size()) == 0;
}
// Target of a rel32 call/jmp at `at` with opcode `op`, or 0
static uintptr_t Rel32Target(uintptr_t at, uint8_t op) {
    const uint8_t* p = (const uint8_t*)at;
    if (p[0] != op) return 0;
    int32_t d;
    memcpy(&d, p + 1, 4);
    return at + 5 + (intptr_t)d;
}
static bool IsAbsJump(uintptr_t at) { return BytesAt(at, "ff2500000000"); }
static uintptr_t AbsJumpTarget(uintptr_t at) { uint64_t t; memcpy(&t, (const void*)(at + 6), 8); return (uintptr_t)t; }

// One mask site: "and reg, 0FFFFFFh" as shipped (returns 1), or ESLTerrainFix's "call stub; nop" (returns 2, stub out)
static int MaskSiteState(uint64_t va, const char* original, const char* eslStub, uintptr_t* stubOut) {
    uintptr_t at = Addr(va);
    if (BytesAt(at, original)) return 1;
    uintptr_t t = Rel32Target(at, 0xE8);
    if (t && ((const uint8_t*)at)[5] == 0x90 && BytesAt(t, eslStub)) { *stubOut = t; return 2; }
    return 0;
}

[[maybe_unused]] static bool VerifyGroup(const Site* sites, size_t n, const char* group) {
    bool ok = true;
    for (size_t i = 0; i < n; i++) {
        std::vector<uint8_t> want = Hex(sites[i].original);
        if (memcmp((void*)Addr(sites[i].va), want.data(), want.size()) != 0) {
            Log("ERROR: %s: %s at %llX does not match 1.10.163; that group is not patched", group, sites[i].name,
                (unsigned long long)sites[i].va);
            ok = false;
        }
    }
    return ok;
}

static bool VerifySites() {
    bool ok = true;
    for (const Site& s : kSites) {
        std::vector<uint8_t> want = Hex(s.original);
        if (memcmp((void*)Addr(s.va), want.data(), want.size()) != 0) {
            Log("ERROR: %s at %llX does not match 1.10.163; nothing patched", s.name, (unsigned long long)s.va);
            ok = false;
        }
    }
    return ok;
}

// Code cave within +/-2 GB of the executable, so rel32 calls and jumps reach it
static uint8_t* s_cave = nullptr;
static size_t s_caveUsed = 0;
static const size_t kCaveSize = 0x1000;

static bool AllocCave() {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    uintptr_t gran = si.dwAllocationGranularity;
    uintptr_t start = g_base & ~(gran - 1);
    uintptr_t low = start > 0x70000000ULL ? start - 0x70000000ULL : gran;
    for (uintptr_t a = start - gran; a > low && a < start; a -= gran) {
        void* p = VirtualAlloc((void*)a, kCaveSize, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        if (p) {
            s_cave = (uint8_t*)p;
            volatile uint32_t* top = (volatile uint32_t*)s_cave;
            *top = *s_mediumTop;
            s_mediumTop = top;
            s_caveUsed = 16;
            return true;
        }
    }
    return false;
}

struct Code {
    std::vector<uint8_t> b;
    size_t topAt = 0;                                  // where the displacement of cmpMediumTop is
    void put(std::initializer_list<uint8_t> x) { b.insert(b.end(), x); }
    void u32(uint32_t v) { for (int i = 0; i < 4; i++) b.push_back((uint8_t)(v >> (8 * i))); }
    void u64(uint64_t v) { for (int i = 0; i < 8; i++) b.push_back((uint8_t)(v >> (8 * i))); }
    void cmpMediumTop() { put({0x3B, 0x05}); topAt = b.size(); u32(0); }   // cmp eax, [s_mediumTop] (it is in the cave too)
};

static uint8_t* EmitCave(const Code& c) {
    s_caveUsed = (s_caveUsed + 15) & ~(size_t)15;
    if (s_caveUsed + c.b.size() > kCaveSize) return nullptr;
    uint8_t* p = s_cave + s_caveUsed;
    memcpy(p, c.b.data(), c.b.size());
    if (c.topAt) {
        int32_t d = (int32_t)((intptr_t)s_mediumTop - (intptr_t)(p + c.topAt + 4));
        memcpy(p + c.topAt, &d, 4);
    }
    s_caveUsed += c.b.size();
    return p;
}

// jmp [rip+0]; dq target
static uint8_t* AbsJumpStub(void* target) {
    Code c;
    c.put({0xFF, 0x25, 0, 0, 0, 0});
    c.u64((uint64_t)target);
    return EmitCave(c);
}

// sub rsp,28h; call [rip+X]; add rsp,28h; <tail>; ret; X: dq target
static uint8_t* CallCave(void* target, std::initializer_list<uint8_t> tail) {
    Code c;
    c.put({0x48, 0x83, 0xEC, 0x28});
    size_t callAt = c.b.size();
    c.put({0xFF, 0x15, 0, 0, 0, 0});
    c.put({0x48, 0x83, 0xC4, 0x28});
    c.put(tail);
    c.put({0xC3});
    while (c.b.size() % 8) c.put({0xCC});
    size_t dataAt = c.b.size();
    c.u64((uint64_t)target);
    int32_t disp = (int32_t)(dataAt - (callAt + 6));
    memcpy(&c.b[callAt + 2], &disp, 4);
    return EmitCave(c);
}

struct Written {
    uintptr_t at;
    std::vector<uint8_t> bytes;
};
static std::vector<Written> s_written;

static void WriteBytes(uintptr_t at, const std::vector<uint8_t>& bytes) {
    s_written.push_back({at, bytes});
    DWORD old;
    VirtualProtect((void*)at, bytes.size(), PAGE_EXECUTE_READWRITE, &old);
    memcpy((void*)at, bytes.data(), bytes.size());
    VirtualProtect((void*)at, bytes.size(), old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)at, bytes.size());
}

static void Rel32(std::vector<uint8_t>& v, size_t at, uintptr_t from, void* to) {
    int64_t d = (int64_t)(uintptr_t)to - (int64_t)(from + at + 4);
    int32_t d32 = (int32_t)d;
    memcpy(&v[at], &d32, 4);
}

// call or jmp rel32 at va
static void Write5(uint64_t va, uint8_t opcode, void* to) {
    uintptr_t at = Addr(va);
    std::vector<uint8_t> v = {opcode, 0, 0, 0, 0};
    Rel32(v, 1, at, to);
    WriteBytes(at, v);
}

// A site region of `length` bytes: `prefix`, then call cave, then optional bytes, a short jmp to `resume`, int3/nop fill
static void PatchRegion(uint64_t va, size_t length, std::initializer_list<uint8_t> prefix, void* cave,
                        std::initializer_list<uint8_t> afterCall, uint64_t resume) {
    uintptr_t at = Addr(va);
    std::vector<uint8_t> v(prefix);
    size_t callAt = v.size();
    v.push_back(0xE8);
    v.insert(v.end(), {0, 0, 0, 0});
    Rel32(v, callAt + 1, at, cave);
    v.insert(v.end(), afterCall);
    if (resume) {
        int64_t d = (int64_t)(resume - (va + v.size() + 2));
        v.push_back(0xEB);
        v.push_back((uint8_t)(int8_t)d);
    }
    while (v.size() < length) v.push_back(0x90);
    WriteBytes(at, v);
}

static void ShowWarningBox(const char* text) {
    MessageBoxA(NULL, text, "MediumMasters", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND | MB_TOPMOST);
}
static void (*s_showWarning)(const char* text) = &ShowWarningBox;   // the test harness counts warnings instead

static size_t s_coreWrites = 0;   // how many of s_written the core patches made; the deferred groups come after them
static bool s_warnedOverwritten = false;

// Returns the number of patches that are no longer as written. A lost core patch puts saves at risk, so it is also said
// on screen, once. The FaceGeom name site and the deferred groups only fix how things look.
static int CheckPatchesIntact(const char* when) {
    int changed = 0;
    bool core = false;
    for (size_t i = 0; i < s_written.size(); i++) {
        const Written& w = s_written[i];
        if (memcmp((void*)w.at, w.bytes.data(), w.bytes.size()) == 0) continue;
        if (w.at == Addr(0x140117d64)) {   // an achievements patch that ran later: as harmless as one that ran first
            Log("(%s) CheckModsLoaded was changed by another plugin, such as an achievements patch; medium plugins work normally",
                when);
            continue;
        }
        bool isCore = i < s_coreWrites && w.at != Addr(0x1405b9004);
        Log("ERROR (%s): the patch at %llX was overwritten by another plugin; %s", when,
            (unsigned long long)(w.at - g_base + 0x140000000ULL),
            isCore ? "medium plugins are not safe to use" : "that fix may not work for medium plugins");
        core |= isCore;
        changed++;
    }
    if (!changed) Log("patches intact (%s)", when);
    if (core && !s_warnedOverwritten) {
        s_warnedOverwritten = true;
        s_showWarning("Another F4SE plugin has overwritten game code that MediumMasters needs, so medium plugins are not safe to "
                      "use.\n\n"
                      "Do not load or make saves with medium plugins: their records could be lost or mixed up.\n\n"
                      "The places are listed in\n"
                      "Documents\\My Games\\Fallout4\\F4SE\\MediumMasters.log");
    }
    return changed;
}

// With 254 full plugins the last one is in slot FD, and its form IDs are the medium plugins' too
static void CheckFullSlots() {
    TESFileCollection* coll = LiveCollection();
    if (s_warnedFullSlots || !coll || coll->filesSize <= 0xFD || Table()->count == 0) return;
    s_warnedFullSlots = true;
    TESFile* last = coll->files[0xFD];
    Log("ERROR: %u full plugins and %u medium ones: %s has slot FD, which the medium plugins use, so their form IDs clash. "
        "With medium plugins only 253 full ones (00-FC) fit", coll->filesSize, Table()->count, last ? FileName(last) : "?");
    s_showWarning("There are 254 full plugins, and medium plugins need the last full slot (FD) for themselves.\n\n"
                  "Records of the last full plugin and of the medium plugins can replace each other. Do not play or save like "
                  "this: remove one full plugin, or make one light or medium.");
}

// sub rsp,28h; <before>; call [rip+X]; <after>; add rsp,28h; <tail>; ret; X: dq target
static uint8_t* FrameCave(void* target, std::initializer_list<uint8_t> before, std::initializer_list<uint8_t> after,
                          std::initializer_list<uint8_t> tail) {
    Code c;
    c.put({0x48, 0x83, 0xEC, 0x28});
    c.put(before);
    size_t callAt = c.b.size();
    c.put({0xFF, 0x15, 0, 0, 0, 0});
    c.put(after);
    c.put({0x48, 0x83, 0xC4, 0x28});
    c.put(tail);
    c.put({0xC3});
    while (c.b.size() % 8) c.put({0xCC});
    int32_t disp = (int32_t)(c.b.size() - (callAt + 6));
    memcpy(&c.b[callAt + 2], &disp, 4);
    c.u64((uint64_t)target);
    return EmitCave(c);
}

// The places where the engine goes through its file arrays (all in kSites)
static void PatchMediumList() {
    // HotLoadPlugin: file in r13. 0/1 goes on to the engine's full/light choice, 2 returns to the code after both
    {
        Code c;
        c.put({0x4C, 0x89, 0xE9});                    // mov rcx, r13
        c.put({0x48, 0x83, 0xEC, 0x28});              // sub rsp, 28h
        c.put({0x48, 0xB8});                          // mov rax, Hook_HotLoadKind
        c.u64((uint64_t)&Hook_HotLoadKind);
        c.put({0xFF, 0xD0});                          // call rax
        c.put({0x48, 0x83, 0xC4, 0x28});              // add rsp, 28h
        c.put({0x83, 0xF8, 0x02});                    // cmp eax, 2
        c.put({0x75, 0x0E});                          // jne done
        c.put({0x48, 0xB9});                          // mov rcx, 14011C3BDh
        c.u64((uint64_t)Addr(0x14011c3bd));
        c.put({0x48, 0x89, 0x0C, 0x24});              // mov [rsp], rcx
        c.put({0xC3});                                // done: ret
        PatchRegion(0x14011c318, 8, {}, EmitCave(c), {}, 0);
    }
    // CompileFiles, before it opens the light files: rdx must stay 0 and eax gets the light count
    PatchRegion(0x140116fab, 6, {},
                FrameCave((void*)&Hook_OpenMediums, {}, {}, {0x31, 0xD2, 0x8B, 0x85, 0xE8, 0x0F, 0x00, 0x00}), {}, 0);
    // ClearData: lea r13, [r14+0FC0h]
    PatchRegion(0x1401179fe, 7, {},
                FrameCave((void*)&Hook_ClearMediums, {}, {}, {0x4D, 0x8D, 0xAE, 0xC0, 0x0F, 0x00, 0x00}), {}, 0);
    // RemoveListFile: file in rsi, rdx in use; lea rcx, [rbp+0FC0h]
    PatchRegion(0x1401155c6, 7, {},
                FrameCave((void*)&Hook_RemoveMedium, {0x48, 0x89, 0x54, 0x24, 0x20, 0x48, 0x89, 0xF1},
                          {0x48, 0x8B, 0x54, 0x24, 0x20}, {0x48, 0x8D, 0x8D, 0xC0, 0x0F, 0x00, 0x00}), {}, 0);
    // CheckModsLoaded: result = [rsp+38h] (here 8 further up) or any medium. Checked on its own: the achievement patches of
    // Buffout 4 and Addictol overwrite the whole function so that it always says no, and then there is nothing to add
    if (BytesAt(Addr(0x140117d64), "0fb6442438"))
        PatchRegion(0x140117d64, 5, {},
                    FrameCave((void*)&Hook_AnyMedium, {}, {},
                              {0x0F, 0xB6, 0xC0, 0x0F, 0xB6, 0x4C, 0x24, 0x40, 0x09, 0xC8}), {}, 0);
    else
        Log("CheckModsLoaded was already changed by another plugin, such as Buffout 4's or Addictol's achievements patch; "
            "left as it is (medium plugins work normally)");
    // SavePluginList: rdi, FormStreamer WriteHeader: rbx (rcx and rdx in use there) = the TESDataHandler to read from
    PatchRegion(0x140cdf58d, 7, {}, FrameCave((void*)&Hook_SaveListView, {}, {}, {0x48, 0x89, 0xC7}), {}, 0);
    {
        Code c;
        c.put({0x51, 0x52, 0x48, 0x83, 0xEC, 0x28});  // push rcx; push rdx; sub rsp, 28h
        c.put({0x48, 0xB8});                          // mov rax, Hook_StreamListView
        c.u64((uint64_t)&Hook_StreamListView);
        c.put({0xFF, 0xD0});                          // call rax
        c.put({0x48, 0x83, 0xC4, 0x28, 0x5A, 0x59});  // add rsp, 28h; pop rdx; pop rcx
        c.put({0x48, 0x89, 0xC3, 0xC3});              // mov rbx, rax; ret
        PatchRegion(0x14030bbc2, 7, {}, EmitCave(c), {}, 0);
    }
    Write5(0x140132cd0, 0xE8, AbsJumpStub((void*)&Hook_AttachCache));
}

static bool ApplyPatches() {
    if (!VerifySites()) return false;
    if (!AllocCave()) {
        Log("ERROR: no memory near the executable for patch code; nothing patched");
        return false;
    }
    // 1. Keep the medium flag when the TES4 header is read: clear and keep mask 0x391 -> 0x791
    WriteBytes(Addr(0x14012f2bc), {0x6E, 0xF8, 0xFF, 0xFF});
    WriteBytes(Addr(0x14012f2ce), {0x91, 0x07, 0x00, 0x00});

    // 2. Whole-function replacements
    Write5(0x140131fa0, 0xE9, AbsJumpStub((void*)&Hook_AdjustFormIDFileIndex));
    Write5(0x140128bb0, 0xE9, AbsJumpStub((void*)&Hook_CollectionLookup));
    Write5(0x14011ae30, 0xE9, AbsJumpStub((void*)&Hook_GetCompiledFileForFormID));
    Write5(0x140179780, 0xE9, AbsJumpStub((void*)&Hook_ConstructFormsGetFile));
    Write5(0x140cde410, 0xE9, AbsJumpStub((void*)&Hook_SaveConvertFormID));

    // 3. Full or light array: the GetSmallFile call becomes Hook_IsSmallForCollection (file in rcx, bool in al)
    void* isSmall = AbsJumpStub((void*)&Hook_IsSmallForCollection);
    Write5(0x1401158e3, 0xE8, isSmall);
    Write5(0x140116dd0, 0xE8, isSmall);
    Write5(0x140116ef0, 0xE8, isSmall);
    // Medium files go in the medium list, at the check whether the file is listed already
    void* isListed = AbsJumpStub((void*)&Hook_IsListed);
    Write5(0x1401158d7, 0xE8, isListed);
    Write5(0x140116dc0, 0xE8, isListed);
    Write5(0x140116ee4, 0xE8, isListed);
    PatchMediumList();
    Write5(0x1403ed60e, 0xE8, AbsJumpStub((void*)&Hook_CompileIndexForIDs));

    // 4. Local ID masks: the call and the mask choice become one call that leaves the mask in the register used next
    void* maskToEcx = CallCave((void*)&Hook_LocalIDMask, {0x89, 0xC1});   // mov ecx, eax
    void* maskToEax = CallCave((void*)&Hook_LocalIDMask, {});
    void* maskToEdi = CallCave((void*)&Hook_LocalIDMask, {0x89, 0xC7});   // mov edi, eax
    PatchRegion(0x1402fcea4, 0x10, {}, maskToEcx, {}, 0x1402fcec0);       // SCOL InitItemImpl
    PatchRegion(0x1402fe880, 0x10, {}, maskToEcx, {}, 0x1402fe89c);       // SCOL BuildCreatedNIFName
    PatchRegion(0x1405b5867, 0x14, {}, maskToEcx, {}, 0);                 // FaceGen file name (falls through)
    PatchRegion(0x140612580, 0x0E, {}, maskToEax, {}, 0x140612593);       // response audio
    PatchRegion(0x140693af9, 0x11, {}, maskToEdi, {0x31, 0xC9}, 0);       // FaceGen tint: xor ecx,ecx sets ZF so cmovne keeps edi
    // FaceGeom NIF name (TESNPC::GetFaceGenGeomFileName): checked on its own, so a mismatch here skips only this
    // cosmetic fix instead of all medium support. xor eax,eax after the call so the game's cmovne keeps ecx.
    if (BytesAt(Addr(0x1405b9004), "e8778fb7ffb9ffffff00"))
        PatchRegion(0x1405b9004, 0x0A, {}, maskToEcx, {0x31, 0xC0}, 0);
    else
        Log("ERROR: FaceGeom name site at 1405B9004 does not match 1.10.163 (another plugin patched it?); medium NPCs "
            "at medium index 01 or higher may not find their FaceGen meshes");
    PatchRegion(0x140b835fc, 0x0E, {}, maskToEax, {}, 0x140b8360f);       // holotape
    PatchRegion(0x1403ae771, 0x0E, {}, maskToEax, {}, 0x1403ae784);       // cell block key
    PatchRegion(0x1403ae801, 0x0E, {}, maskToEax, {}, 0x1403ae814);       // cell sub-block key

    // 5. Inlined form ID -> file lookups
    // ReadForm: collection at rdx+20h, form ID in eax, file -> rdi (rdi saved first, as the original does)
    void* readFormCave = CallCave((void*)&Hook_CollectionLookup, {0x48, 0x8B, 0xF8});   // mov rdi, rax
    PatchRegion(0x14030c093, 0x34,
                {0x48, 0x89, 0x7C, 0x24, 0x38,    // mov [rsp+38h], rdi
                 0x48, 0x8D, 0x4A, 0x20,          // lea rcx, [rdx+20h]
                 0x8B, 0xD0},                     // mov edx, eax
                readFormCave, {}, 0x14030c0c7);

    // Voice path: form ID in eax, file -> rbx
    void* audioCave = CallCave((void*)&Hook_LiveLookup, {0x48, 0x8B, 0xD8});   // mov rbx, rax
    PatchRegion(0x14061362a, 0x42, {0x8B, 0xC8}, audioCave, {}, 0x14061366c);

    s_coreWrites = s_written.size();
    Log("patched %u core sites; code at %p", (unsigned)(sizeof(kSites) / sizeof(kSites[0])), s_cave);
    return true;
}

static void AbsJump(Code& c, uintptr_t target) {
    c.put({0xFF, 0x25, 0, 0, 0, 0});
    c.u64((uint64_t)target);
}

static bool s_corePatched = false;
static bool s_deferredDone = false;

// Doors with previs. The game keeps a set of the doors that are closed (0x1427b0320 adds a closed door and removes an open
// one), keyed by FE000000 | (form ID & 0FFFFFFh), and asks it, with the ID stored in the .uvd, whether a door is open
// (0x1427b0800: it is if it isn't in the set). The stored ID has no medium index, so the closed doors of every medium
// plugin but the first were never found: previs treated them as open and drew what is behind them. FD: key it by its
// 4-digit ID. Anything else: ESLTerrainFix's stub (1.3 on), or the original "and edi, 0FFFFFFh".
static void PatchPrevisDoors() {
    static const uint64_t kDoorKey = 0x1427b0337;
    uintptr_t eslEdi = 0;
    int st = MaskSiteState(kDoorKey, "81e7ffffff00", kEslMaskEdiStub, &eslEdi);
    if (!st) {
        Log("ERROR: previs door site %llX matches neither 1.10.163 nor ESLTerrainFix; previs will treat closed medium doors as open",
            (unsigned long long)kDoorKey);
        return;
    }
    Code c;
    c.put({0x50});                                   // push rax
    c.put({0x89, 0xF8});                             // mov eax, edi
    c.put({0xC1, 0xE8, 0x18});                       // shr eax, 24
    c.cmpMediumTop();                                // cmp eax, FD if it is the medium plugins'
    c.put({0x58});                                   // pop rax  (flags kept)
    c.put({0x75, 0x07});                             // jne other
    c.put({0x81, 0xE7, 0xFF, 0xFF, 0x00, 0x00});     // and edi, 0FFFFh
    c.put({0xC3});                                   // ret
    if (st == 2) AbsJump(c, eslEdi);                 // other: ESLTerrainFix's stub (it returns to the game)
    else { c.put({0x81, 0xE7, 0xFF, 0xFF, 0xFF, 0x00}); c.put({0xC3}); }   // other: and edi, 0FFFFFFh; ret
    uint8_t* stub = EmitCave(c);
    if (!stub) { Log("ERROR: no room for the previs door fix; not installed"); return; }
    PatchRegion(kDoorKey, 6, {}, stub, {}, 0);
    Log("medium previs door fix installed%s", st == 2 ? " (chained to ESLTerrainFix for other plugins)" : "");
}

// TESDataHandler::GetExtCellDataFromFileByEditorID (0x140112fb0): "coc" (and the start cell) to an exterior cell by
// name. It reads the full plugins only, so a second pass gives it the medium ones, through a copy of the data handler
// with their list in place of the full one. It uses nothing else of the data handler but the worldspace array.
static void* __cdecl Hook_GetExtCellByEditorID(char* dataHandler, const char* name, int32_t* x, int32_t* y) {
    typedef void*(__cdecl * Fn)(char*, const char*, int32_t*, int32_t*);
    Fn fn = (Fn)Addr(0x140112fb0);
    void* world = fn(dataHandler, name, x, y);
    if (world || !dataHandler) return world;
    std::vector<TESFile*> files;
    for (uint32_t i = 0; i < Table()->count; i++) {
        TESFile* f = LiveMedium(i);
        if (f && !(FileFlags(f) & 0x10)) files.push_back(f);   // 0x10 (optimized file) takes another path
    }
    if (files.empty()) return nullptr;
    std::vector<char> view(dataHandler, dataHandler + 0x1000);
    *(TESFile***)(view.data() + 0xfc0) = files.data();
    *(uint32_t*)(view.data() + 0xfd0) = (uint32_t)files.size();
    return fn(view.data(), name, x, y);
}

static void PatchCallPair(const char* what, const uint64_t (&sites)[2], uint64_t target, void* hook) {
    for (uint64_t va : sites)
        if (Rel32Target(Addr(va), 0xE8) != Addr(target)) {
            Log("ERROR: %s: call at %llX does not match 1.10.163 (another plugin patched it?); not installed", what,
                (unsigned long long)va);
            return;
        }
    void* stub = AbsJumpStub(hook);
    for (uint64_t va : sites) Write5(va, 0xE8, stub);
}

// The sites ESLTerrainFix may also patch, done once every F4SE plugin has loaded (so it has patched first, if present)
static void ApplyDeferred() {
    if (!s_corePatched || s_deferredDone) return;
    s_deferredDone = true;
    bool eslLoaded = GetModuleHandleA("ESLTerrainFix.dll") != nullptr;
    Log("ESLTerrainFix.dll %s", eslLoaded ? "is loaded: medium code chains to it where it patched" : "is not loaded");

    // 0. "coc", always
    {
        static const uint64_t kExtCell[2] = {0x140d3f65d, 0x140e9a9f3};
        PatchCallPair("coc to exterior cells of medium plugins", kExtCell, 0x140112fb0, (void*)&Hook_GetExtCellByEditorID);
    }

    // 1. Precombine lookup region (medium file lookup and mesh names), always
    {
        uintptr_t at = Addr(0x14036a263);
        std::vector<uint8_t> want = Hex(kPrecombineRegion);
        bool ok = memcmp((void*)at, want.data(), 9) == 0 && memcmp((void*)(at + 15), want.data() + 15, want.size() - 15) == 0;
        uintptr_t eslStub = 0;
        int st = ok ? MaskSiteState(0x14036a26c, "81e5ffffff00", kEslMaskEbpStub, &eslStub) : 0;
        if (!st) Log("ERROR: precombine lookup at 14036A263 does not match 1.10.163 or ESLTerrainFix; medium precombines not patched");
        else {
            s_eslPrecombineChained = st == 2;
            Code c;
            c.put({0x48, 0x83, 0xEC, 0x28});          // sub rsp, 28h
            c.put({0x89, 0x4C, 0x24, 0x20});          // mov [rsp+20h], ecx
            size_t call1 = c.b.size();
            c.put({0xFF, 0x15, 0, 0, 0, 0});          // call [L1]  LiveLookup(id)
            c.put({0x48, 0x8B, 0xD8});                // mov rbx, rax
            c.put({0x8B, 0x4C, 0x24, 0x20});          // mov ecx, [rsp+20h]
            c.put({0x48, 0x8B, 0xD0});                // mov rdx, rax
            size_t call2 = c.b.size();
            c.put({0xFF, 0x15, 0, 0, 0, 0});          // call [L2]  PrecombineLocalID(id, file)
            c.put({0x8B, 0xE8});                      // mov ebp, eax
            c.put({0x48, 0x83, 0xC4, 0x28});          // add rsp, 28h
            c.put({0xC3});
            while (c.b.size() % 8) c.put({0xCC});
            size_t l1 = c.b.size();
            c.u64((uint64_t)&Hook_LiveLookup);
            size_t l2 = c.b.size();
            c.u64((uint64_t)&Hook_PrecombineLocalID);
            int32_t d1 = (int32_t)(l1 - (call1 + 6)), d2 = (int32_t)(l2 - (call2 + 6));
            memcpy(&c.b[call1 + 2], &d1, 4);
            memcpy(&c.b[call2 + 2], &d2, 4);
            void* cave = EmitCave(c);
            PatchRegion(0x14036a263, 0x48, {0x8B, 0xC8}, cave, {}, 0x14036a2ab);   // mov ecx, eax; call; jmp
            Log("precombine lookup patched%s", s_eslPrecombineChained ? " (keeps ESLTerrainFix's light mesh names)" : "");
        }
    }

    // 1a. BGSCombinedCellGeometryDB::CDX::GetRefrKeys (0x14035deb0) replaces the load task's form ID with the cell's own:
    // the top byte it had, and the low 24 bits stored in the .cdx, which don't know the medium index. Without this every
    // medium plugin's precombined meshes would be looked for in the folder of medium plugin 00. FD: keep the top 16 bits
    // (the stored ID is at most FFFF there); anything else: the original "and ecx, 0FF000000h".
    if (BytesAt(Addr(0x14035df25), "8b8e34010000") && BytesAt(Addr(0x14035df3d), "81e1000000ff") &&
        BytesAt(Addr(0x14035df62), "898634010000c6863701000000098e34010000")) {
        Code c;
        c.put({0x8B, 0xC1});                             // mov eax, ecx     ; eax is free here
        c.put({0xC1, 0xE8, 0x18});                       // shr eax, 24
        c.cmpMediumTop();                                // cmp eax, FD if it is the medium plugins'
        c.put({0x75, 0x07});                             // jne other
        c.put({0x81, 0xE1, 0x00, 0x00, 0xFF, 0xFF});     // and ecx, 0FFFF0000h
        c.put({0xC3});
        c.put({0x81, 0xE1, 0x00, 0x00, 0x00, 0xFF});     // other: and ecx, 0FF000000h ; original
        c.put({0xC3});
        PatchRegion(0x14035df3d, 6, {}, EmitCave(c), {}, 0);
        Log("precombine cell IDs from .cdx files patched");
    } else {
        Log("ERROR: CDX::GetRefrKeys at 14035DF3D does not match 1.10.163 (another plugin patched it?); precombined meshes "
            "load for the first medium plugin only");
    }

    // 1b. Previs object map (BSPreCulledObjects::UpdateIDto3DMap, 0x142809160). The engine keys its own precombined
    // meshes there as FD000000 | (cellX & 31) << 19 | (cellY & 31) << 14 | index (interiors: x = y = 0), so a medium
    // reference or LAND registered under its FDmmyyyy form ID can overwrite or remove a precombine's entry. The 10 call
    // sites that pass a real form ID skip FD IDs; the 4 precombine sites are untouched. The previs culling loops never
    // build FDmmyyyy anyway, so an entry of that kind would never be found: what would need one is registered as a dynamic
    // object instead (LAND: Hook_LandUpdateMap; references in a medium cell's own previs: Hook_RegisterStaticRef).
    {
        static const uint64_t kVisSites[10] = {
            0x14039cf37, 0x14039cf69,   // TESObjectLAND::SetFormID
            0x1403a1a3b,                // TESObjectLAND::Attach3D
            0x1403a205e,                // TESObjectLAND::Detach3D
            0x1404017fa,                // TESObjectREFR::RegisterWithPrecomputedVisibility
            0x140405a9d,                // TESObjectREFR::Set3DVerySimple
            0x140410ad9,                // TESObjectREFR::AddWaterRefToWaterSystem
            0x140410b64,                // TESObjectREFR::RemoveWaterRefFromWaterSystem (tail jump)
            0x1407d1d0f,                // BGSAutoWater::GeneratePlaceableWater
            0x140d2422c,                // DeferredDeleter::Add
        };
        uintptr_t target = Addr(0x142809160);
        bool ok = true;
        for (uint64_t va : kVisSites) {
            uint8_t op = va == 0x140410b64 ? 0xE9 : 0xE8;
            if (Rel32Target(Addr(va), op) != target) {
                Log("ERROR: previs map site %llX does not match 1.10.163", (unsigned long long)va);
                ok = false;
            }
        }
        if (!ok) Log("ERROR: previs map fix not installed: medium references can collide with precombined meshes in previs culling");
        else {
            // mov eax, ecx; shr eax, 24; cmp eax, FD (see s_mediumTop); jne on; lock inc [count]; ret; on: jmp UpdateIDto3DMap
            Code c;
            c.put({0x89, 0xC8, 0xC1, 0xE8, 0x18});
            c.cmpMediumTop();
            c.put({0x75, 0x00});
            size_t jne = c.b.size() - 1;
            c.put({0xF0, 0xFF, 0x05, 0, 0, 0, 0});           // lock inc dword ptr [rip+X]
            size_t inc = c.b.size() - 7;
            c.put({0xC3});
            c.b[jne] = (uint8_t)(c.b.size() - (jne + 1));
            AbsJump(c, target);
            while (c.b.size() % 4) c.put({0xCC});
            size_t cnt = c.b.size();
            c.u32(0);
            int32_t d = (int32_t)(cnt - (inc + 7));
            memcpy(&c.b[inc + 3], &d, 4);
            uint8_t* cave = EmitCave(c);
            if (!cave) Log("ERROR: no room for the previs map fix; not installed");
            else {
                s_visSkipped = (volatile LONG*)(cave + cnt);
                // The hooks call the functions that Attach3D itself calls for LAND made at run time: check they are there
                static const struct { uint64_t va, to; } kLandCalls[] = {
                    {0x1403a19c0, 0x140109d10},   // TESObjectCELL::GetChildNode
                    {0x1403a19d2, 0x1427af460},   // MultiCellVisibilityData::RegisterDynamicObject
                    {0x1403a19f4, 0x142809720},   // BSPreCulledObjects::AddVisibilityCallBackForObj
                    {0x1403a1a59, 0x142809310},   // BSPreCulledObjects::AddVisibilityCallBackForID
                };
                bool land = BytesAt(Addr(0x1403a19c5), "488b0ddcf05205");   // mov rcx, [1458D0AA8h]
                for (const auto& call : kLandCalls) land = land && Rel32Target(Addr(call.va), 0xE8) == Addr(call.to);
                uint8_t* landMap = land ? AbsJumpStub((void*)&Hook_LandUpdateMap) : nullptr;
                uint8_t* landCallback = landMap ? AbsJumpStub((void*)&Hook_LandAddCallback) : nullptr;
                land = landCallback != nullptr;
                for (uint64_t va : kVisSites)
                    Write5(va, va == 0x140410b64 ? 0xE9 : 0xE8, land && va == 0x1403a1a3b ? landMap : cave);
                if (land) Write5(0x1403a1a59, 0xE8, landCallback);
                else Log("ERROR: TESObjectLAND::Attach3D does not match 1.10.163: terrain of medium worldspaces may not be "
                         "drawn where the worldspace has previs");
                Log("previs map fix installed: medium form IDs are kept out of the previs object map (10 sites)%s",
                    land ? "; medium terrain is drawn as a dynamic object" : "");
            }
        }
    }

    // 1c. A medium cell's own previs references (see Hook_RegisterStaticRef)
    if (Rel32Target(Addr(0x140401687), 0xE8) == Addr(0x140401550) && BytesAt(Addr(0x14040168c), "84c07426")) {
        Write5(0x140401687, 0xE8, AbsJumpStub((void*)&Hook_RegisterStaticRef));
        Log("previs reference fix installed: a medium cell's own previs references are drawn as dynamic objects");
    } else {
        Log("ERROR: call at 140401687 does not match 1.10.163 (another plugin patched it?): references in the previs of medium "
            "plugins may not be drawn");
    }

    // 1d. Scripts that work out form IDs (see Hook_ScriptGetForm)
    if (GetSetting("bScriptIDs", 1) == 0) Log("script form ID fix off (bScriptIDs=0)");
    else if (BytesAt(Addr(0x1413ee8c0), "418b4014c3") && BytesAt(Addr(0x1413c5850), "418bc9e938d4d8fe")) {
        Write5(0x1413ee8c0, 0xE9, AbsJumpStub((void*)&Hook_ScriptGetFormID));
        Write5(0x1413c5850, 0xE9, AbsJumpStub((void*)&Hook_ScriptGetForm));
        Log("script form ID fix installed: IDs that scripts work out from a medium form's ID stay in its plugin");
    } else {
        Log("ERROR: GetFormID or GetForm does not match 1.10.163 (another plugin patched it?): scripts that work out form IDs "
            "may get another medium plugin's records");
    }

    // 2. Terrain
    if (GetSetting("bTerrain", 1) == 0) Log("medium terrain fix off (bTerrain=0)");
    else {
        uintptr_t label = Addr(0x1401547e0), seek = Addr(0x1403a0a8f), world = Addr(0x1403a0b3f);
        uintptr_t seekT = Rel32Target(seek, 0xE8), worldT = Rel32Target(world, 0xE8);
        // ESLTerrainFix 1.0.0 replaced only the label check; from 1.1.0 on it wraps the two calls as well
        bool callsOrig = seekT == Addr(0x140130a20) && worldT == Addr(0x140492d60);
        bool orig = BytesAt(label, "8b411433c2a9ffffff000f94c0c3") && callsOrig;
        bool esl = IsAbsJump(label) && (callsOrig || (seekT && IsAbsJump(seekT) && worldT && IsAbsJump(worldT)));
        if (!orig && !esl) Log("ERROR: terrain sites match neither 1.10.163 nor ESLTerrainFix; medium terrain fix not installed");
        else if ((g_tls = TlsAlloc()) == TLS_OUT_OF_INDEXES) Log("ERROR: no TLS slot; medium terrain fix not installed");
        else {
            s_prevLabelCheck = esl ? (LabelCheck_t)AbsJumpTarget(label) : nullptr;
            s_prevFindForm = (FindForm_t)seekT;
            s_prevFindLand = (FindLand_t)worldT;
            Write5(0x1403a0a8f, 0xE8, AbsJumpStub((void*)&Hook_FindFormForLand));
            Write5(0x1403a0b3f, 0xE8, AbsJumpStub((void*)&Hook_FindLandDataForLand));
            if (esl) {
                std::vector<uint8_t> v = {0xFF, 0x25, 0, 0, 0, 0};
                uint64_t t = (uint64_t)&Hook_FormMatchesGroupLabel;
                for (int i = 0; i < 8; i++) v.push_back((uint8_t)(t >> (8 * i)));
                WriteBytes(label, v);                                   // same 14-byte form ESLTerrainFix used
            } else Write5(0x1401547e0, 0xE9, AbsJumpStub((void*)&Hook_FormMatchesGroupLabel));
            Log("medium terrain fix installed%s", !esl ? "" : callsOrig ? " (chained to ESLTerrainFix 1.0.0 for other plugins)"
                                                                        : " (chained to ESLTerrainFix for other plugins)");
            if (esl && callsOrig)
                Log("ESLTerrainFix 1.0.0 is installed: it changes a check the whole game uses and can hide NPCs that light plugins "
                    "add; update it to 1.2.0");
        }
    }

    // 3. Previs names and .cdx
    if (GetSetting("bPrecombinesPrevis", 1) == 0) { Log("medium previs/.cdx fix off (bPrecombinesPrevis=0)"); return; }
    PatchPrevisDoors();
    static const uint64_t kPrevis[3] = {0x1403be4db, 0x1403be585, 0x1403be645};
    static const uint64_t kCdxCall[2] = {0x140116e8e, 0x140116f3b};
    static const uint64_t kCdxMovzx[2] = {0x140116e97, 0x140116f44};
    int states = 0;   // bit 0: original seen, bit 1: ESLTerrainFix seen, bit 2: neither
    uintptr_t eslEcx = 0, eslIdx = 0, eslKey = 0;
    for (uint64_t va : kPrevis) {
        uintptr_t t = 0;
        int st = MaskSiteState(va, "81e1ffffff00", kEslMaskEcxStub, &t);
        states |= st == 1 ? 1 : st == 2 ? 2 : 4;
        if (st == 2) { if (eslEcx && eslEcx != t) states |= 4; eslEcx = t; }
    }
    for (int i = 0; i < 2; i++) {
        uintptr_t t = Rel32Target(Addr(kCdxCall[i]), 0xE8);
        if (t == Addr(0x1401304d0) && BytesAt(Addr(kCdxMovzx[i]), "0fb6d0")) states |= 1;
        else if (t && BytesAt(t, kEslCdxIndexStub) && BytesAt(Addr(kCdxMovzx[i]), "89c290")) {
            states |= 2;
            if (eslIdx && eslIdx != t) states |= 4;
            eslIdx = t;
        } else states |= 4;
    }
    {
        uintptr_t at = Addr(0x14036e0e0), t = Rel32Target(at, 0xE8);
        if (BytesAt(at, "49c1e538453be6")) states |= 1;
        else if (t && BytesAt(at + 5, "9090") && BytesAt(t, kEslCdxKeyStub)) { states |= 2; eslKey = t; }
        else states |= 4;
    }
    if (states != 1 && states != 2) {
        Log("ERROR: previs/.cdx sites match neither 1.10.163 nor ESLTerrainFix throughout (state %d); medium previs/.cdx fix not installed", states);
        return;
    }
    bool esl = states == 2;

    // previs: FD -> ecx & 0FFFFh; anything else -> ESLTerrainFix's stub, or the original "and ecx, 0FFFFFFh"
    Code c;
    c.put({0x50});                                   // push rax
    c.put({0x89, 0xC8});                             // mov eax, ecx
    c.put({0xC1, 0xE8, 0x18});                       // shr eax, 24
    c.cmpMediumTop();                                // cmp eax, FD if it is the medium plugins'
    c.put({0x58});                                   // pop rax  (flags kept)
    c.put({0x75, 0x00});                             // jne other (offset set below)
    size_t jneOtherP = c.b.size() - 1;
    c.put({0x81, 0xE1, 0xFF, 0xFF, 0x00, 0x00});     // and ecx, 0FFFFh
    c.put({0xC3});                                   // ret
    c.b[jneOtherP] = (uint8_t)(c.b.size() - (jneOtherP + 1));
    if (esl) AbsJump(c, eslEcx);                     // other: jmp ESLTerrainFix's stub (it returns to the game)
    else { c.put({0x81, 0xE1, 0xFF, 0xFF, 0xFF, 0x00}); c.put({0xC3}); }   // other: and ecx, 0FFFFFFh; ret
    void* previsStub = EmitCave(c);
    for (uint64_t va : kPrevis) PatchRegion(va, 6, {}, previsStub, {}, 0);

    // .cdx index
    s_prevCdxIndex = esl ? (CdxIndex_t)eslIdx : nullptr;
    void* cdxIndex = AbsJumpStub((void*)&Hook_CdxIndex);
    for (uint64_t va : kCdxCall) Write5(va, 0xE8, cdxIndex);
    if (!esl) for (uint64_t va : kCdxMovzx) WriteBytes(Addr(va), {0x89, 0xC2, 0x90});   // mov edx, eax; nop

    // .cdx key: index FD -> (FD << 56) | (medium index << 48); anything else -> ESLTerrainFix's stub or the original
    Code k;
    k.put({0x50});                                   // push rax
    k.put({0x44, 0x89, 0xE8});                       // mov eax, r13d
    k.put({0x3C, 0xFD});                             // cmp al, 0FDh
    k.put({0x58});                                   // pop rax  (flags kept)
    k.put({0x75, 0x00});                             // jne other (offset set below)
    size_t jneOther = k.b.size() - 1;
    k.put({0x51});                                   // push rcx
    k.put({0x4C, 0x89, 0xE9});                       // mov rcx, r13
    k.put({0x48, 0xC1, 0xE9, 0x08});                 // shr rcx, 8
    k.put({0x81, 0xE1, 0xFF, 0x00, 0x00, 0x00});     // and ecx, 0FFh       ; medium index
    k.put({0x48, 0xC1, 0xE1, 0x30});                 // shl rcx, 48
    k.put({0x49, 0xC1, 0xE5, 0x38});                 // shl r13, 56         ; original
    k.put({0x49, 0x09, 0xCD});                       // or r13, rcx
    k.put({0x59});                                   // pop rcx
    k.put({0x45, 0x3B, 0xE6});                       // cmp r12d, r14d      ; original (flags used next)
    k.put({0xC3});
    k.b[jneOther] = (uint8_t)(k.b.size() - (jneOther + 1));
    if (esl) AbsJump(k, eslKey);                     // other: ESLTerrainFix's stub
    else { k.put({0x49, 0xC1, 0xE5, 0x38}); k.put({0x45, 0x3B, 0xE6}); k.put({0xC3}); }   // other: original
    void* keyStub = EmitCave(k);
    PatchRegion(0x14036e0e0, 7, {}, keyStub, {}, 0);
    Log("medium previs/.cdx fix installed%s", esl ? " (chained to ESLTerrainFix for other plugins)" : "");
}

// F4SE 0.6.23's serialization interface: version, then 12 function pointers; ResolveFormId is the last.
struct F4SESerializationInterface {
    typedef void (*EventCallback)(const F4SESerializationInterface* ser);
    uint32_t version;
    void (*SetUniqueID)(uint32_t plugin, uint32_t uid);
    void* SetRevertCallback;
    void (*SetSaveCallback)(uint32_t plugin, EventCallback callback);
    void* SetLoadCallback;
    void* SetFormDeleteCallback;
    bool (*WriteRecord)(uint32_t type, uint32_t version, const void* buf, uint32_t length);
    void* OpenRecord;
    void* WriteRecordData;
    void* GetNextRecordInfo;
    void* ReadRecordData;
    ResolveHandle_t ResolveHandle;
    ResolveFormId_t ResolveFormId;
};
static const uint32_t kInterface_Serialization = 4;

// The medium list, in every co-save that has medium plugins
static void OnF4SESave(const F4SESerializationInterface* ser) {
    MediumTable* t = Table();
    if (t->count == 0) return;
    std::string text = MediumListText(t);
    if (!ser->WriteRecord(kCoSaveList, 1, text.data(), (uint32_t)text.size()))
        Log("ERROR: could not write the medium list to the F4SE co-save; keep the .fos.mm file with the save");
}

// Whether a function is F4SE's own; *owner gets the file name of the module it is in
static bool IsF4SEFunction(const void* fn, std::string* owner) {
    HMODULE module = nullptr;
    char name[MAX_PATH] = {0};
    *owner = "memory outside any module";
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)fn,
                            &module) || !module)
        return false;
    GetModuleFileNameA(module, name, MAX_PATH);
    *owner = name;
    for (char* c = name; *c; c++) *c = (char)tolower((unsigned char)*c);
    return module != GetModuleHandleA(NULL) && strstr(name, "f4se_1_10_163") != nullptr;
}

static void HookF4SESerialization(const F4SEInterface* f4se, uint32_t plugin) {
    F4SESerializationInterface* ser = (F4SESerializationInterface*)f4se->QueryInterface(kInterface_Serialization);
    if (!ser || ser->version != 1) {
        Log("WARNING: F4SE serialization interface not found; co-save data for medium forms may not survive a reload, and only the "
            ".fos.mm file records a save's medium plugins");
        return;
    }
    // Only use pointers that lead into F4SE's own module (the expected layout). The save callback doesn't depend on who
    // holds ResolveFormId: another plugin may have wrapped that one before us.
    std::string owner;
    if (IsF4SEFunction((const void*)ser->SetUniqueID, &owner) && IsF4SEFunction((const void*)ser->SetSaveCallback, &owner)) {
        ser->SetUniqueID(plugin, kCoSaveUID);
        ser->SetSaveCallback(plugin, &OnF4SESave);
        s_coSaveList = true;
    } else {
        Log("WARNING: F4SE's save functions lead to %s, not F4SE; only the .fos.mm file records a save's medium plugins",
            owner.c_str());
    }
    if (!IsF4SEFunction((const void*)ser->ResolveFormId, &owner)) {
        Log("WARNING: ResolveFormId leads to %s, not F4SE; not wrapped, so co-save data for medium forms may not survive a reload",
            owner.c_str());
        return;
    }
    bool handleOk = IsF4SEFunction((const void*)ser->ResolveHandle, &owner);
    s_f4seResolveFormId = ser->ResolveFormId;
    if (handleOk) s_f4seResolveHandle = ser->ResolveHandle;
    DWORD old;
    VirtualProtect(&ser->ResolveHandle, 2 * sizeof(void*), PAGE_READWRITE, &old);
    ser->ResolveFormId = &Hook_F4SEResolveFormId;
    if (handleOk) ser->ResolveHandle = &Hook_F4SEResolveHandle;
    VirtualProtect(&ser->ResolveHandle, 2 * sizeof(void*), old, &old);
    Log("wrapped F4SE ResolveFormId%s for medium form IDs", handleOk ? " and ResolveHandle" : "");
}

// ---------------------------------------------------------------------------------------------------------------
// F4SE entry points

static PluginHandle g_handle = 0;

extern "C" {

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) g_self = inst;
    return TRUE;
}

__declspec(dllexport) bool F4SEPlugin_Query(const F4SEInterface* f4se, PluginInfo* info) {
    info->infoVersion = 1;
    info->name = "MediumMasters";
    info->version = kPluginVersion;
    if (f4se->isEditor) return false;
    if (f4se->runtimeVersion != kRuntime_1_10_163) return false;
    g_handle = f4se->GetPluginHandle();
    return true;
}

#ifdef MM_TEST
static int s_testWarnings = 0;
__declspec(dllexport) int MM_TestWarnings() { return s_testWarnings; }
// Test entry: patch an executable image mapped at `base` (the test harness maps Fallout4.exe itself)
__declspec(dllexport) bool MM_TestPatch(uintptr_t base, const char* logPath) {
    g_log = fopen(logPath, "w");
    g_base = base;
    s_showWarning = [](const char*) { s_testWarnings++; };
    s_corePatched = ApplyPatches();
    if (s_corePatched) ApplyDeferred();
    return s_corePatched;
}
__declspec(dllexport) bool MM_TestResolve(uint32_t id, uint32_t* out) { return Hook_F4SEResolveFormId(id, out); }
__declspec(dllexport) bool MM_TestResolveHandle(uint64_t h, uint64_t* out) { return Hook_F4SEResolveHandle(h, out); }
__declspec(dllexport) uint8_t MM_TestCompileIndexForIDs(TESFile* f) { return Hook_CompileIndexForIDs(f); }
__declspec(dllexport) bool MM_TestIsSmallForCollection(TESFile* f) { return Hook_IsSmallForCollection(f); }
__declspec(dllexport) uint32_t MM_TestMediumCount() { return s_live.count; }
__declspec(dllexport) int MM_TestCheckIntact() { return CheckPatchesIntact("test"); }
__declspec(dllexport) void MM_TestSetTerrainScope(bool on) { TlsSetValue(g_tls, on ? (void*)1 : nullptr); }
__declspec(dllexport) uint32_t MM_TestCdxIndex(TESFile* f) { return Hook_CdxIndex(f); }
__declspec(dllexport) long MM_TestVisSkipped() { return s_visSkipped ? *s_visSkipped : -1; }
__declspec(dllexport) void MM_TestF4SECounts(long* resolved, long* dropped) { *resolved = s_f4seMediumResolved; *dropped = s_f4seMediumDropped; }
__declspec(dllexport) uint32_t MM_TestPrecombineLocalID(uint32_t id, TESFile* f) { return Hook_PrecombineLocalID(id, f); }
__declspec(dllexport) uint8_t* MM_TestCave(size_t* used) {
    *used = s_caveUsed;
    return s_cave;
}
__declspec(dllexport) void MM_TestSetLoading(bool on) { s_loadingSave = on; }
__declspec(dllexport) void MM_TestMessage(uint32_t type, void* data) {
    F4SEMessagingInterface::Message msg = {};
    msg.type = type;
    msg.data = data;
    OnF4SEMessage(&msg);
}
__declspec(dllexport) void MM_TestSetMyGamesDir(const char* dir) { g_myGamesDir = dir; }
__declspec(dllexport) void MM_TestWriteSaveList(const char* saveName) { WriteSaveMediumList(saveName); }
__declspec(dllexport) void MM_TestHookSerialization(const F4SEInterface* f4se, uint32_t plugin) { HookF4SESerialization(f4se, plugin); }
// Runs the co-save callback with a stand-in for F4SE's WriteRecord
__declspec(dllexport) void MM_TestF4SESave(bool (*write)(uint32_t, uint32_t, const void*, uint32_t)) {
    F4SESerializationInterface ser = {};
    ser.version = 1;
    ser.WriteRecord = write;
    OnF4SESave(&ser);
}
// Reads the save's list (co-save or .fos.mm); returns the number of names, or -1 if there is no usable list
__declspec(dllexport) int MM_TestReadSaveList(const char* saveName) {
    ReadSaveMediumList(saveName);
    return s_haveSaveMediumNames ? (int)s_saveMediumNames.size() : -1;
}
// The number of light-array plugins a .fos file lists, or -1 if it can't be read
__declspec(dllexport) int MM_TestReadSaveSmall(const char* path) {
    std::vector<std::string> names;
    return ReadSaveSmallPlugins(path, &names) ? (int)names.size() : -1;
}
__declspec(dllexport) long MM_TestScriptIDsFixed() { return s_scriptIDsFixed; }
__declspec(dllexport) long MM_TestRefDynamic() { return s_refDynamic; }
__declspec(dllexport) void MM_TestCheckFullSlots() { s_warnedFullSlots = false; CheckFullSlots(); }
__declspec(dllexport) long MM_TestLandDynamic() { return s_landDynamic; }
__declspec(dllexport) void MM_TestSetSaveNames(const char* const* names, uint32_t count) {
    s_saveMediumNames.assign(names, names + count);
    s_haveSaveMediumNames = count != 0;
}
#endif

__declspec(dllexport) bool F4SEPlugin_Load(const F4SEInterface* f4se) {
    OpenLog();
    Log("MediumMasters %s for Fallout 4 1.10.163", kVersionText);
    g_base = (uintptr_t)GetModuleHandleA(NULL);
    if (!ApplyPatches()) {
        // The game runs on without medium support and medium-flagged plugins load as full ones, but saves made with medium
        // plugins would lose those plugins' records, so say it where it will be seen
        s_showWarning("MediumMasters could not be installed, so medium plugins will load as full plugins.\n\n"
                      "Do not load a save made with medium plugins: their records would be lost from it.\n\n"
                      "Another F4SE plugin has probably changed the same game code. See\n"
                      "Documents\\My Games\\Fallout4\\F4SE\\MediumMasters.log");
        return true;
    }
    s_corePatched = true;
    F4SEMessagingInterface* messaging = (F4SEMessagingInterface*)f4se->QueryInterface(kInterface_Messaging);
    if (messaging) messaging->RegisterListener(g_handle, "F4SE", OnF4SEMessage);
    else {
        Log("WARNING: no F4SE messaging; saves will not record the medium load order");
        ApplyDeferred();
    }
    HookF4SESerialization(f4se, g_handle);
    return true;
}

}
