// MediumMasters: Starfield-style medium master plugins for Fallout 4 Anniversary Edition 1.11.240 (F4SE 0.7.9).
//
// The AE version of the OG plugin (../src/MediumMasters.cpp, 1.10.163, beta 12). What it does and the files it writes are the
// same; read that file's header first. The differences:
//   - the places to patch are found by their code (signatures.h, made by tools/gen_signatures.py), not by address. Each has to
//     be there exactly once. If a core one isn't, nothing is patched; any other skips only its own fix
//   - AE has one function that gives a plugin its index (TESDataHandler::AddCompiledFile), where OG has three copies and a
//     fourth in HotLoadPlugin, so one hook there does what seven patches do in OG
//   - AE has the form ID adjustment inlined in the record header reader, a second place that writes the plugin list of a save,
//     a second holotape name, and a fourth place that makes a previs file name (inlined in cell loading)
//   - AE compares a save's plugins with the loaded ones (0x11b6970). It needs no patch: the save's list has full plugins only,
//     so medium ones are left out the way light ones are
//   - AE's TESObjectREFR::InitItemImpl needs no patch: a medium file's compile index is FD already
//   - ESLTerrainFix is for OG only, so there is nothing to chain to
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
// Minimal F4SE 0.7.9 plugin interface (layouts from f4se/PluginAPI.h)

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

struct F4SEPluginVersionData {
    uint32_t dataVersion;
    uint32_t pluginVersion;
    char name[256];
    char author[256];
    uint32_t addressIndependence;     // 1: finds its addresses by signature. Left 0, so that F4SE goes by the version list
    uint32_t structureIndependence;   // 4: uses the 1.11.137+ structure layout
    uint32_t compatibleVersions[16];
    uint32_t seVersionRequired;
    uint32_t reservedNonBreaking;
    uint32_t reservedBreaking;
    uint8_t reserved[512];
};
static_assert(sizeof(F4SEPluginVersionData) == 0x45C, "F4SEPluginVersionData layout");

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
static const uint32_t kRuntime_1_11_240 = 0x010B0F00;
static const uint32_t kPluginVersion = 4;
static const char kVersionText[] = "0.1.3 (AE)";

// ---------------------------------------------------------------------------------------------------------------
// Game layout (1.11.240; the same as 1.10.163)

static uintptr_t g_base = 0;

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

typedef void* (*GetFormByNumericID_t)(uint32_t id);
typedef TESFile* (*TESForm_GetFile_t)(void* form, int index);
typedef TESFile* (*GetFileForTempID_t)(uint32_t id);
typedef bool (*FileOpen_t)(TESFile*, uint32_t, bool);
typedef void (*FileFn_t)(TESFile*);
typedef void (*AttachCache_t)(void* stream, void* cache, uint32_t index);
typedef void (*AddFile_t)(char* dataHandler, TESFile* file);
struct VisCallback {
    void* fn;
    void* cell;
};
typedef void (*UpdateIDto3DMap_t)(uint32_t id, void* obj);
typedef void (*AddCallbackForID_t)(uint32_t id, const VisCallback* cb);
typedef void (*AddCallbackForObj_t)(void* obj, const VisCallback* cb);
typedef void (*RegisterDynamicObject_t)(void* visibilityData, void* obj);
typedef void* (*GetChildNode_t)(void* cell, uint32_t child);
typedef void* (*GetExtCell_t)(char* dataHandler, const char* name, int32_t* x, int32_t* y);

// The game's functions and data the hooks use, found from the code at the patch sites (ResolveGame)
static struct {
    char** dataHandler;                       // TESDataHandler singleton
    GetFormByNumericID_t getFormByID;         // TESForm::GetFormByNumericID
    TESForm_GetFile_t formGetFile;            // TESForm::GetFile
    GetFileForTempID_t fileForTempID;         // TESFile::GetFileForTempID
    FileOpen_t openFile;                      // TESFile::OpenTES
    uint32_t* recordCount;                    // records of all plugins, for the loading screen
    FileFn_t removeOwnedIDs;                  // TESFile::RemoveFromOwnedIDMap
    FileFn_t clearCompileIndex;               // TESFile::ClearCompileIndex
    TESFileCollection** saveFiles;            // plugin list of the save being loaded
    AttachCache_t attachCache;                // BSFile::SetPageCache
    AddFile_t addFile;                        // TESDataHandler::AddCompiledFile, past the patch
    UpdateIDto3DMap_t updateMap;              // BSPreCulledObjects::UpdateIDto3DMap
    AddCallbackForID_t callbackForID;         // BSPreCulledObjects::AddVisibilityCallBackForID
    AddCallbackForObj_t callbackForObj;       // BSPreCulledObjects::AddVisibilityCallBackForObj
    RegisterDynamicObject_t registerDynamic;  // MultiCellVisibilityData::RegisterDynamicObject
    void** visibilityData;
    GetChildNode_t childNode;                 // TESObjectCELL::GetChildNode
    GetExtCell_t extCell;                     // TESDataHandler::GetExtCellDataFromFileByEditorID
} g_game;

static inline char* DataHandler() { return *g_game.dataHandler; }
static inline TESFileCollection* LiveCollection() {
    char* dh = DataHandler();
    return dh ? (TESFileCollection*)(dh + 0xfc0) : nullptr;
}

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

// Whether slot FD is the medium plugins'. Without any it can be the 254th full plugin's, which needs no special care. Not the
// count: that is 0 once the game has cleared its lists, when objects of medium plugins may still be on their way out. This
// stays until the plugins are loaded again (Hook_OpenMediums)
static volatile uint32_t s_haveMediums = 0;

// A form ID in slot FD while that slot is the medium plugins'
static inline bool InMediumSlot(uint32_t id) { return (id >> 24) == 0xFD && s_haveMediums != 0; }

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

// TESFile::AdjustFormIDFileIndex: a file's own form ID -> its load-order form ID.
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

// The file a form ID belongs to, in a collection (the core of the other lookups).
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

// TESDataHandler::GetCompiledFileForFormID
static TESFile* __cdecl Hook_GetCompiledFileForFormID(char* dataHandler, uint32_t formID) {
    return Hook_CollectionLookup((TESFileCollection*)(dataHandler + 0xfc0), formID);
}

// BGSConstructFormsInAllFilesMap::GetFileForFormID
static TESFile* __cdecl Hook_ConstructFormsGetFile(void* self, uint32_t formID) {
    (void)self;
    void* form = g_game.getFormByID(formID);
    if (form) return g_game.formGetFile(form, -1);
    if ((formID >> 24) == 0) {
        TESFile* f = g_game.fileForTempID(formID);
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

// Save load: a form ID in the save's load order -> the current load order. 0 if its file is gone.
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
        // As TESFile::SetCompileIndex, without its last step: that gives each compile index but FE a disk
        // page cache, which files that share an index can't share
        uint32_t& next = *(uint32_t*)((char*)file + 0x330);
        next = (next & 0xFFFFFF) | 0xFD000000;
        FileCompileIndex(file) = 0xFD;
        FileSmallIndex(file) = (uint16_t)(m << 4);
        s_live.medium[m] = file;
        MemoryBarrier();
        s_haveMediums = 1;
        s_live.count = m + 1;
        Log("medium %02X: %s (form IDs FD%02X0001-FD%02XFFFF)", m, FileName(file), m, m);
        ok = true;
    }
    ReleaseSRWLockExclusive(&s_liveLock);
    return ok;
}

// TESDataHandler::AddCompiledFile, the one place where AE gives a plugin its index (OG has three copies of the code). A medium
// file goes in the medium list; anything else goes on to the game's own function.
static void __cdecl Hook_AddFile(char* dataHandler, TESFile* file) {
    TESFileCollection* coll = LiveCollection();
    if ((char*)coll == dataHandler + 0xfc0 && IsMediumFlagged(file)) {
        bool listed = false;   // in one of the engine's arrays already, if it was too much for the medium list before
        for (uint32_t i = 0; i < coll->filesSize && !listed; i++) listed = coll->files[i] == file;
        if (!listed && AddMedium(file)) return;
    }
    g_game.addFile(dataHandler, file);
}

// What the engine does with every file of its two arrays, for the medium list:
// ... TESDataHandler::CompileFiles opens them and adds up their record counts
static void __cdecl Hook_OpenMediums() {
    s_haveMediums = s_live.count != 0;
    for (uint32_t i = 0; i < s_live.count; i++) {
        TESFile* f = LiveMedium(i);
        if (!f) continue;
        if (g_game.openFile(f, 0, false)) *g_game.recordCount += *(uint32_t*)((char*)f + 0x32c);
    }
}

// ... TESDataHandler::ClearData frees their temporary IDs, clears their compile index and empties the arrays
static void __cdecl Hook_ClearMediums() {
    AcquireSRWLockExclusive(&s_liveLock);
    uint32_t count = s_live.count;
    for (uint32_t i = 0; i < count; i++) {
        TESFile* f = LiveMedium(i);
        if (!f) continue;
        g_game.removeOwnedIDs(f);
        g_game.clearCompileIndex(f);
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
static void __cdecl Hook_AttachCache(void* stream, void* cache, uint32_t index) {
    TESFileCollection* coll = LiveCollection();
    if ((index & 0xFF) == 0xFD && s_live.count != 0 && coll && coll->filesSize <= 0xFD) return;
    g_game.attachCache(stream, cache, index);
}

// The 10 places that mask a form ID to the file's own object ID: 0xFFF light, 0xFFFF medium, 0xFFFFFF full.
static uint32_t __cdecl Hook_LocalIDMask(TESFile* file) {
    if (!file) return 0xFFFFFF;
    if (FileFlags(file) & kFlag_Light) return 0xFFF;
    if (IsActiveMedium(file, nullptr)) return 0xFFFF;
    return 0xFFFFFF;
}

// Precombined mesh names: the cell's form ID masked to its file's own ID (vanilla masks everything with 0xFFFFFF).
static uint32_t __cdecl Hook_PrecombineLocalID(uint32_t formID, TESFile* file) {
    if (file && IsActiveMedium(file, nullptr)) return formID & 0xFFFF;
    return formID & 0xFFFFFF;
}

static int CheckPatchesIntact(const char* when);
static void CheckFullSlots();
static void ApplyDeferred();

// ---------------------------------------------------------------------------------------------------------------
// Terrain, previs and .cdx for medium plugins. Each hook handles only FD (medium) form IDs and passes everything else
// to the original game code.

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

typedef bool (*FindForm_t)(void* file, void* form);                                            // TESFile::FindForm
typedef bool (*FindLand_t)(void* world, int32_t x, int32_t y, void** file, uint32_t* offset);  // TESWorldSpace::FindLandDataInFile
static FindForm_t s_prevFindForm = nullptr;       // the original functions
static FindLand_t s_prevFindLand = nullptr;

static volatile LONG s_terrainMatches = 0;

// Replaces the game's check: rcx = form, edx = group label (a file-local FormID), returns al
static bool __cdecl Hook_FormMatchesGroupLabel(const char* form, uint32_t label) {
    uint32_t id = *(const uint32_t*)(form + 0x14);
    if (InMediumSlot(id) && InTerrainLoad()) {
        bool match = (label & 0xFFFFFF) == (id & 0xFFFF);
        if (match) {
            LONG n = InterlockedIncrement(&s_terrainMatches);
            if (n <= 10) Log("medium terrain match #%ld: form %08X <- group label %08X", n, id, label);
        }
        return match;
    }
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
    return FileCompileIndex(file);
}

// F4SE's ResolveFormId (co-save data of other F4SE plugins) knows only full and light plugins: medium ones go first
typedef bool (*ResolveFormId_t)(uint32_t formId, uint32_t* formIdOut);
static ResolveFormId_t s_f4seResolveFormId = nullptr;

static volatile LONG s_f4seMediumResolved = 0, s_f4seMediumDropped = 0;   // medium IDs F4SE asked about during one load
static volatile LONG* s_visSkipped = nullptr;   // count of FD registrations kept out of the previs object map (in the cave)
static volatile LONG s_landDynamic = 0;         // medium LAND registered as a dynamic object
static bool s_loadingSave = false;              // between F4SE's PreLoadGame and PostLoadGame messages

// The plugin list of the save being loaded (BGSSaveLoadGame starts with it; LoadPluginList fills it
// before any form ID or co-save is read). Null outside a load: its file pointers may be out of date.
static TESFileCollection* SaveCollection() {
    return s_loadingSave ? *g_game.saveFiles : nullptr;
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

// Terrain in cells with previs (TESObjectLAND::Attach3D). While previs is active the game draws only what
// it finds by form ID in the previs object map, and what is on its list of dynamic objects. Medium LAND can't be in the
// map (see the previs map patch), so it goes on the list, the way the game treats LAND made at run time: its node is
// registered as a dynamic object, and its visibility callback, which turns the cell's grass on and off, is keyed by the
// node. TESObjectLAND::Detach3D always takes back both kinds of registration. Calling this for a cell that is loaded
// but not attached is safe: TESObjectLAND::UpdateCullState hides the terrain until the cell is attached.
static void __cdecl Hook_LandUpdateMap(uint32_t id, void* landNode) {
    if (!InMediumSlot(id)) {
        g_game.updateMap(id, landNode);
        return;
    }
    if (!landNode) return;
    g_game.registerDynamic(*g_game.visibilityData, landNode);
    InterlockedIncrement(&s_landDynamic);
}

static void __cdecl Hook_LandAddCallback(uint32_t id, const VisCallback* cb) {
    if (!InMediumSlot(id)) {
        g_game.callbackForID(id, cb);
        return;
    }
    void* landNode = cb->cell ? g_game.childNode(cb->cell, 2) : nullptr;
    if (landNode) g_game.callbackForObj(landNode, cb);
}

// A cell's own previs references (its XPRI list: loose statics and doors that previs hides and shows one by one).
// TESObjectREFR::RegisterWithPrecomputedVisibility doesn't put them on the list of dynamic objects, because the previs object
// map has them; but previs looks its references up in slots 01-FE without FD, so it never finds a medium one, and nothing would
// draw it. For a medium reference the function is told that it is a loose one, after its door state is recorded as for the
// others. The matching Unregister function takes back both kinds, so it needs no change.
typedef bool (*UsesStaticVisibility_t)(void* ref, bool* occludes);
typedef void* (*GetExtraByType_t)(void* extraList, uint8_t type);
typedef void (*SetDoorIDOpen_t)(uint32_t id, bool open);
static UsesStaticVisibility_t s_usesStaticVisibility = nullptr;
static GetExtraByType_t s_getExtraByType = nullptr;
static SetDoorIDOpen_t s_setDoorIDOpen = nullptr;
static volatile LONG s_refDynamic = 0;          // times a medium previs reference was registered as a dynamic object

static bool __cdecl Hook_RegisterStaticRef(void* ref, bool* occludes) {
    bool isStatic = s_usesStaticVisibility(ref, occludes);
    uint32_t id = *(uint32_t*)((char*)ref + 0x14);
    if (!isStatic || !InMediumSlot(id)) return isStatic;
    if (s_getExtraByType(*(void**)((char*)ref + 0x100), 0x6D)) s_setDoorIDOpen(id, false);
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
// Layout (F4SE 0.6.23 and 0.7.9, Serialization.cpp): header { 'F4SE', format 1, F4SE version, runtime, plugin count }, then per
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

// Form.GetFormID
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
    uint32_t meant = (last & 0xFFFF0000) | (id & 0xFFFF);
    if (!g_game.getFormByID(meant)) return id;
    if (!IsMediumID(id) && g_game.getFormByID(id)) return id;           // a record of a full or light plugin: too far off to be chance
    return meant;
}

// Game.GetForm
static void* __cdecl Hook_ScriptGetForm(void* vm, uint32_t stackID, void* unused, uint32_t id) {
    (void)vm;
    (void)unused;
    uint32_t meant = ScriptMeantID(stackID, id);
    if (meant != id && InterlockedIncrement(&s_scriptIDsFixed) <= 20)
        Log("script lookup: a script of %s worked out form ID %08X, outside its plugin; it gets %08X",
            FileName(LiveMedium((meant >> 16) & 0xFF)), id, meant);
    return g_game.getFormByID(meant);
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
// Finding the places to patch

struct Signature {
    const char* name;
    const char* what;
    const char* code;      // hex, ?? for any byte
    uint32_t offset;       // of the place the plugin uses, from the start of the code
    int core;
    uint32_t rva1_11_240;   // for the log and the tests only
};
#include "signatures.h"
static uintptr_t s_site[kSigCount];   // 0: not found
static std::vector<uint8_t> s_seen[kSigCount];   // the optional places' code at startup, see DropChangedSites

// Finds every signature in the game's code. Each has to be there exactly once.
static bool FindSites() {
    const IMAGE_NT_HEADERS64* nt = (const IMAGE_NT_HEADERS64*)(g_base + ((const IMAGE_DOS_HEADER*)g_base)->e_lfanew);
    const IMAGE_SECTION_HEADER* text = IMAGE_FIRST_SECTION(nt);
    const uint8_t* begin = (const uint8_t*)g_base + text->VirtualAddress;
    const uint8_t* end = begin + text->Misc.VirtualSize;
    struct Pattern {
        std::vector<uint8_t> bytes, mask;
        size_t anchor;     // place of the four fixed bytes that are looked for first
        uint32_t key;
        uint32_t found;
    };
    std::vector<Pattern> patterns(kSigCount);
    for (int s = 0; s < kSigCount; s++) {
        Pattern& p = patterns[s];
        for (const char* c = kSignatures[s].code; c[0] && c[1]; c += 2) {
            char b[3] = {c[0], c[1], 0};
            p.mask.push_back(c[0] != '?');
            p.bytes.push_back(c[0] == '?' ? 0 : (uint8_t)strtoul(b, nullptr, 16));
        }
        p.found = 0;
        // the four fixed bytes in a row with the most different values are the rarest guess
        int best = -1;
        for (size_t i = 0; i + 4 <= p.bytes.size(); i++) {
            if (!(p.mask[i] && p.mask[i + 1] && p.mask[i + 2] && p.mask[i + 3])) continue;
            int score = 0;
            for (int k = 0; k < 4; k++) score += p.bytes[i + k] != 0 && p.bytes[i + k] != 0xFF && p.bytes[i + k] != 0x48;
            if (score > best) { best = score; p.anchor = i; memcpy(&p.key, &p.bytes[i], 4); }
        }
        s_site[s] = 0;
    }
    std::vector<uint8_t> first(65536, 0);   // by the anchor's first two bytes
    for (const Pattern& p : patterns) first[p.key & 0xFFFF] = 1;
    for (const uint8_t* at = begin; at + 4 <= end; at++) {
        uint16_t two;
        memcpy(&two, at, 2);
        if (!first[two]) continue;
        uint32_t four;
        memcpy(&four, at, 4);
        for (int s = 0; s < kSigCount; s++) {
            Pattern& p = patterns[s];
            if (four != p.key || (size_t)(at - begin) < p.anchor) continue;
            const uint8_t* start = at - p.anchor;
            if ((size_t)(end - start) < p.bytes.size()) continue;
            size_t i = 0;
            while (i < p.bytes.size() && (!p.mask[i] || start[i] == p.bytes[i])) i++;
            if (i < p.bytes.size()) continue;
            if (++p.found == 1) s_site[s] = (uintptr_t)start + kSignatures[s].offset;
        }
    }
    bool ok = true;
    for (int s = 0; s < kSigCount; s++) {
        if (patterns[s].found == 1) {
            Log("found %-17s at %07llX", kSignatures[s].name, (unsigned long long)(s_site[s] - g_base));
            continue;
        }
        s_site[s] = 0;
        Log("%s: %s (%s) found %u times instead of once; %s", kSignatures[s].core ? "ERROR" : "WARNING", kSignatures[s].name,
            kSignatures[s].what, patterns[s].found, kSignatures[s].core ? "nothing is patched" : "that fix is left out");
        if (kSignatures[s].core) ok = false;
    }
    return ok;
}

static void RememberOptionalSites() {
    for (int s = 0; s < kSigCount; s++) {
        s_seen[s].clear();
        if (kSignatures[s].core || !s_site[s] || s == kFaceGeom || s == kAnyMods) continue;   // these two are patched already
        const uint8_t* start = (const uint8_t*)(s_site[s] - kSignatures[s].offset);
        s_seen[s].assign(start, start + strlen(kSignatures[s].code) / 2);
    }
}

// The optional places are patched after every F4SE plugin has loaded. One that another plugin has changed since startup is
// left to it: overwriting it would undo that plugin's fix, and calls to the game's functions are read from the code there
static void DropChangedSites() {
    for (int s = 0; s < kSigCount; s++) {
        if (s_seen[s].empty() || !s_site[s]) continue;
        uintptr_t start = s_site[s] - kSignatures[s].offset;
        if (memcmp((const void*)start, s_seen[s].data(), s_seen[s].size()) == 0) continue;
        Log("WARNING: %s (%s) at %07llX was changed by another plugin after startup; that fix is left out", kSignatures[s].name,
            kSignatures[s].what, (unsigned long long)(s_site[s] - g_base));
        s_site[s] = 0;
    }
}

static uintptr_t Rel32At(uintptr_t at) {   // target of the relative address stored at `at`, which ends its instruction
    int32_t d;
    memcpy(&d, (const void*)at, 4);
    return at + 4 + (intptr_t)d;
}

static bool BytesAt(uintptr_t at, std::initializer_list<uint8_t> want) { return memcmp((const void*)at, want.begin(), want.size()) == 0; }
// Target of a call or jmp rel32, or 0
static uintptr_t CallAt(uintptr_t at, uint8_t opcode = 0xE8) { return *(const uint8_t*)at == opcode ? Rel32At(at + 1) : 0; }

// Addresses of the game's functions and data, from the code found. The offsets are fixed because the patterns are.
static bool ResolveGame() {
    uintptr_t cons = s_site[kConstructGetFile], open = s_site[kOpenFiles], clear = s_site[kClearFiles];
    g_game.getFormByID = (GetFormByNumericID_t)CallAt(cons + 0x0A);
    g_game.formGetFile = (TESForm_GetFile_t)CallAt(cons + 0x21, 0xE9);
    g_game.fileForTempID = (GetFileForTempID_t)CallAt(cons + 0x3A);
    g_game.dataHandler = (char**)Rel32At(cons + 0x47);
    g_game.openFile = (FileOpen_t)CallAt(open - 0x1E);
    g_game.recordCount = (uint32_t*)Rel32At(open - 0x0D);
    g_game.removeOwnedIDs = (FileFn_t)CallAt(clear + 0x27);
    g_game.clearCompileIndex = (FileFn_t)CallAt(clear + 0x2F);
    g_game.saveFiles = (TESFileCollection**)Rel32At(s_site[kSaveGamePtr] + 3);
    g_game.attachCache = (AttachCache_t)CallAt(s_site[kThreadClone]);
    // The same things are reachable from other places: they have to agree
    uintptr_t dh = (uintptr_t)g_game.dataHandler, isLight = CallAt(s_site[kScol1]);
    bool ok = g_game.getFormByID && g_game.formGetFile && g_game.fileForTempID && g_game.openFile && g_game.removeOwnedIDs &&
              g_game.clearCompileIndex && g_game.attachCache &&
              dh == Rel32At(s_site[kSaveList] + 3) && dh == Rel32At(s_site[kSaveList2] + 3) &&
              dh == Rel32At(s_site[kStreamList] + 3) && dh == Rel32At(s_site[kVoiceFile] + 3) &&
              CallAt(s_site[kSaveGamePtr] + 7, 0xE9) == s_site[kSaveConvert] &&
              CallAt(s_site[kSaveConvert] + 0x4E) == s_site[kAdjustFormID] &&
              CallAt(s_site[kReadForm] + 0x4D) == s_site[kAdjustFormID] &&
              BytesAt((uintptr_t)g_game.clearCompileIndex, {0xC6, 0x81, 0x70, 0x03, 0x00, 0x00, 0xFF, 0xC3}) &&   // [rcx+370h] = FF
              isLight && BytesAt(isLight, {0x8B, 0x81, 0x34, 0x03, 0x00, 0x00, 0xC1, 0xE8, 0x09, 0x24, 0x01, 0xC3});
    for (int s : {kScol2, kCellBlock, kCellSubBlock, kFaceName, kVoice, kFaceTint, kHolotape1, kHolotape2})
        ok = ok && CallAt(s_site[s]) == isLight;
    if (!ok) Log("ERROR: the places found don't belong together; nothing is patched");
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------
// Patching

// Code cave within +/-2 GB of the executable, so rel32 calls and jumps reach it
static uint8_t* s_cave = nullptr;
static size_t s_caveUsed = 0;
static const size_t kCaveSize = 0x2000;

static bool AllocCave() {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    uintptr_t gran = si.dwAllocationGranularity;
    uintptr_t start = g_base & ~(gran - 1);
    uintptr_t low = start > 0x70000000ULL ? start - 0x70000000ULL : 0;
    for (uintptr_t a = start - gran; a > low && a < start; a -= gran) {
        void* p = VirtualAlloc((void*)a, kCaveSize, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        if (p) {
            s_cave = (uint8_t*)p;
            return true;
        }
    }
    return false;
}

struct Code {
    std::vector<uint8_t> b;
    void put(std::initializer_list<uint8_t> x) { b.insert(b.end(), x); }
    void u32(uint32_t v) { for (int i = 0; i < 4; i++) b.push_back((uint8_t)(v >> (8 * i))); }
    void u64(uint64_t v) { for (int i = 0; i < 8; i++) b.push_back((uint8_t)(v >> (8 * i))); }
};

static uint8_t* EmitCave(const Code& c) {
    s_caveUsed = (s_caveUsed + 15) & ~(size_t)15;
    if (s_caveUsed + c.b.size() > kCaveSize) return nullptr;
    uint8_t* p = s_cave + s_caveUsed;
    memcpy(p, c.b.data(), c.b.size());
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
    int kind;
};
enum { kCore, kOptional };   // what is lost if another plugin overwrites the patch
static int s_writing = kCore;
static std::vector<Written> s_written;

static void WriteBytes(uintptr_t at, const std::vector<uint8_t>& bytes) {
    s_written.push_back({at, bytes, s_writing});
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

// call or jmp rel32
static void Write5(uintptr_t at, uint8_t opcode, void* to) {
    std::vector<uint8_t> v = {opcode, 0, 0, 0, 0};
    Rel32(v, 1, at, to);
    WriteBytes(at, v);
}

// A site region of `length` bytes: `prefix`, then call cave, then optional bytes, a short jmp to `resume`, int3/nop fill
static void PatchRegion(uintptr_t at, size_t length, std::initializer_list<uint8_t> prefix, void* cave,
                        std::initializer_list<uint8_t> afterCall, uintptr_t resume) {
    std::vector<uint8_t> v(prefix);
    size_t callAt = v.size();
    v.push_back(0xE8);
    v.insert(v.end(), {0, 0, 0, 0});
    Rel32(v, callAt + 1, at, cave);
    v.insert(v.end(), afterCall);
    if (resume) {
        int64_t d = (int64_t)(resume - (at + v.size() + 2));
        v.push_back(0xEB);
        v.push_back((uint8_t)(int8_t)d);
    }
    while (v.size() < length) v.push_back(0x90);
    WriteBytes(at, v);
}

// Follows "cmp eax, 0FDh": keeps "equal" only if there are medium plugins (see InMediumSlot). Uses rax
static void AndAnyMedium(Code& c) {
    c.put({0x75, 0x12});                             // jne over the rest
    c.put({0x48, 0xB8}); c.u64((uint64_t)&s_haveMediums);   // mov rax, &s_haveMediums
    c.put({0x83, 0x38, 0x00});                       // cmp dword ptr [rax], 0
    c.put({0x0F, 0x95, 0xC0});                       // setne al
    c.put({0x3C, 0x01});                             // cmp al, 1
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

static void ShowWarningBox(const char* text) {
    MessageBoxA(NULL, text, "MediumMasters", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND | MB_TOPMOST);
}
static void (*s_showWarning)(const char* text) = &ShowWarningBox;   // the test harness counts warnings instead
static bool s_warnedOverwritten = false;

// Returns the number of patches that are no longer as written. A lost core patch puts saves at risk, so it is also said
// on screen, once.
static int CheckPatchesIntact(const char* when) {
    int changed = 0;
    bool core = false;
    for (const Written& w : s_written) {
        if (memcmp((void*)w.at, w.bytes.data(), w.bytes.size()) == 0) continue;
        if (s_site[kAnyMods] && w.at == s_site[kAnyMods]) {   // an achievements patch that ran later: as harmless as one that ran first
            Log("(%s) CheckModsLoaded was changed by another plugin, such as an achievements patch; medium plugins work normally", when);
            continue;
        }
        Log("ERROR (%s): the patch at %07llX was overwritten by another plugin; %s", when, (unsigned long long)(w.at - g_base),
            w.kind == kCore ? "medium plugins are not safe to use" : "that fix may not work for medium plugins");
        core |= w.kind == kCore;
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

static void AbsJump(Code& c, uintptr_t target) {
    c.put({0xFF, 0x25, 0, 0, 0, 0});
    c.u64((uint64_t)target);
}

static bool s_corePatched = false;
static bool s_deferredDone = false;

static bool ApplyPatches() {
    if (!FindSites() || !ResolveGame()) return false;
    if (!AllocCave()) {
        Log("ERROR: no memory near the executable for patch code; nothing patched");
        return false;
    }
    s_writing = kCore;
    // 1. Keep the medium flag when the TES4 header is read: clear and keep mask 0x391 -> 0x791
    WriteBytes(s_site[kHeaderFlags] + 6, {0x6E, 0xF8, 0xFF, 0xFF});
    WriteBytes(s_site[kHeaderFlags] + 11, {0x91, 0x07, 0x00, 0x00});

    // 2. Whole-function replacements
    void* adjust = AbsJumpStub((void*)&Hook_AdjustFormIDFileIndex);
    Write5(s_site[kAdjustFormID], 0xE9, adjust);
    Write5(s_site[kGetFileForID], 0xE9, AbsJumpStub((void*)&Hook_GetCompiledFileForFormID));
    Write5(s_site[kConstructGetFile], 0xE9, AbsJumpStub((void*)&Hook_ConstructFormsGetFile));
    Write5(s_site[kSaveConvert], 0xE9, AbsJumpStub((void*)&Hook_SaveConvertFormID));

    // 3. The record header reader has its own copy of the form ID adjustment: file in rdi, ID at [rbx+2A8h].
    // mov rcx, rdi; lea rdx, [rbx+2A8h]; call; jmp to the code after both branches
    PatchRegion(s_site[kRecordHeader], 0x59, {0x48, 0x89, 0xF9, 0x48, 0x8D, 0x93, 0xA8, 0x02, 0x00, 0x00}, adjust, {},
                s_site[kRecordHeader] + 0x59);

    // 4. AddCompiledFile: its first instruction (mov [rsp+8], rbx) moves to a stub that goes on after it
    {
        Code c;
        c.put({0x48, 0x89, 0x5C, 0x24, 0x08});
        AbsJump(c, s_site[kAddFile] + 5);
        g_game.addFile = (AddFile_t)EmitCave(c);
        Write5(s_site[kAddFile], 0xE9, AbsJumpStub((void*)&Hook_AddFile));
    }

    // 5. The places where the engine goes through its file arrays
    // CompileFiles, before it opens the light files: mov eax, [rsi+0FE8h]
    PatchRegion(s_site[kOpenFiles], 6, {}, FrameCave((void*)&Hook_OpenMediums, {}, {}, {0x8B, 0x86, 0xE8, 0x0F, 0x00, 0x00}), {}, 0);
    // ClearData: lea r14, [r13+0FC0h]
    PatchRegion(s_site[kClearFiles], 7, {},
                FrameCave((void*)&Hook_ClearMediums, {}, {}, {0x4D, 0x8D, 0xB5, 0xC0, 0x0F, 0x00, 0x00}), {}, 0);
    // RemoveListFile: file in rsi, rdx in use; lea rcx, [rbp+0FC0h]
    PatchRegion(s_site[kRemoveFile], 7, {},
                FrameCave((void*)&Hook_RemoveMedium, {0x48, 0x89, 0x54, 0x24, 0x20, 0x48, 0x89, 0xF1},
                          {0x48, 0x8B, 0x54, 0x24, 0x20}, {0x48, 0x8D, 0x8D, 0xC0, 0x0F, 0x00, 0x00}), {}, 0);
    // The plugin lists of a save (rsi and rdi; eax is in use) and of a form stream (rbp; rcx is in use): the TESDataHandler
    // they read from
    PatchRegion(s_site[kSaveList], 7, {},
                FrameCave((void*)&Hook_SaveListView, {0x48, 0x89, 0x44, 0x24, 0x20},
                          {0x48, 0x89, 0xC6, 0x48, 0x8B, 0x44, 0x24, 0x20}, {}), {}, 0);
    PatchRegion(s_site[kSaveList2], 7, {},
                FrameCave((void*)&Hook_SaveListView, {0x48, 0x89, 0x44, 0x24, 0x20},
                          {0x48, 0x89, 0xC7, 0x48, 0x8B, 0x44, 0x24, 0x20}, {}), {}, 0);
    PatchRegion(s_site[kStreamList], 7, {},
                FrameCave((void*)&Hook_StreamListView, {0x48, 0x89, 0x4C, 0x24, 0x20},
                          {0x48, 0x89, 0xC5, 0x48, 0x8B, 0x4C, 0x24, 0x20}, {}), {}, 0);
    Write5(s_site[kThreadClone], 0xE8, AbsJumpStub((void*)&Hook_AttachCache));

    // 6. Local ID masks: the call and the mask choice become one call that leaves the mask in the register used next
    void* maskToEcx = CallCave((void*)&Hook_LocalIDMask, {0x89, 0xC1});   // mov ecx, eax
    void* maskToEax = CallCave((void*)&Hook_LocalIDMask, {});
    void* maskToEdi = CallCave((void*)&Hook_LocalIDMask, {0x89, 0xC7});   // mov edi, eax
    for (int s : {kScol1, kScol2}) PatchRegion(s_site[s], 0x10, {}, maskToEcx, {}, s_site[s] + 0x1C);
    for (int s : {kCellBlock, kCellSubBlock, kVoice, kHolotape1, kHolotape2})
        PatchRegion(s_site[s], 0x0E, {}, maskToEax, {}, s_site[s] + 0x13);
    PatchRegion(s_site[kFaceName], 0x14, {}, maskToEcx, {}, 0);           // falls through
    // FaceGen tint: the call leaves the mask in edi; the two masks and the cmovne that chose between them go
    Write5(s_site[kFaceTint], 0xE8, maskToEdi);
    WriteBytes(s_site[kFaceTint] + 0x11, {0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90});
    WriteBytes(s_site[kFaceTint] + 0x20, {0x90, 0x90, 0x90});

    // 7. Inlined form ID -> file lookups
    // ReadForm: collection at rdx+20h, form ID in eax, file -> rdi (rdi saved first, as the original does)
    PatchRegion(s_site[kReadForm], 0x34,
                {0x48, 0x89, 0x7C, 0x24, 0x38,    // mov [rsp+38h], rdi
                 0x48, 0x8D, 0x4A, 0x20,          // lea rcx, [rdx+20h]
                 0x8B, 0xD0},                     // mov edx, eax
                CallCave((void*)&Hook_CollectionLookup, {0x48, 0x8B, 0xF8}), {}, s_site[kReadForm] + 0x34);   // mov rdi, rax
    // Voice file: form ID in eax, file -> rbx; the original saves rsi among the lookup
    PatchRegion(s_site[kVoiceFile], 0x52,
                {0x48, 0x89, 0xB4, 0x24, 0x50, 0x01, 0x00, 0x00,    // mov [rsp+150h], rsi
                 0x8B, 0xC8},                                       // mov ecx, eax
                CallCave((void*)&Hook_LiveLookup, {0x48, 0x8B, 0xD8}), {}, s_site[kVoiceFile] + 0x52);        // mov rbx, rax

    // 8. Only how things look or what the game says: left out on their own if they don't match
    s_writing = kOptional;
    // FaceGen mesh: the call leaves the mask in eax, and the 0FFFh the cmovne takes becomes that
    if (s_site[kFaceGeom]) {
        Write5(s_site[kFaceGeom], 0xE8, maskToEax);
        WriteBytes(s_site[kFaceGeom] + 0x17, {0x89, 0xC2, 0x90, 0x90, 0x90});   // mov edx, eax
    }
    // CheckModsLoaded: result = [rsp+38h] (here 8 further up) or any medium. Achievements patches replace this function so
    // that it always says no; then the pattern isn't found and there is nothing to add
    if (s_site[kAnyMods])
        PatchRegion(s_site[kAnyMods], 5, {},
                    FrameCave((void*)&Hook_AnyMedium, {}, {},
                              {0x0F, 0xB6, 0xC0, 0x0F, 0xB6, 0x4C, 0x24, 0x40, 0x09, 0xC8}), {}, 0);

    RememberOptionalSites();

    int core = 0;
    for (int s = 0; s < kSigCount; s++) core += kSignatures[s].core;
    Log("patched %d core sites; code at %p", core, s_cave);
    return true;
}

// TESDataHandler::GetExtCellDataFromFileByEditorID: "coc" (and the start cell) to an exterior cell by name. It reads the full
// plugins only, so a second pass gives it the medium ones, through a copy of the data handler with their list in place of the
// full one. It uses nothing else of the data handler but the worldspace array.
static void* __cdecl Hook_GetExtCellByEditorID(char* dataHandler, const char* name, int32_t* x, int32_t* y) {
    void* world = g_game.extCell(dataHandler, name, x, y);
    if (world || !dataHandler) return world;
    std::vector<TESFile*> files;
    for (uint32_t i = 0; i < Table()->count; i++) {
        TESFile* f = LiveMedium(i);
        if (f && !(FileFlags(f) & 0x10)) files.push_back(f);   // 0x10 (optimized file) takes another path
    }
    if (files.empty()) return nullptr;
    std::vector<char> view(dataHandler, dataHandler + 0x1020);
    *(TESFile***)(view.data() + 0xfc0) = files.data();
    *(uint32_t*)(view.data() + 0xfd0) = (uint32_t)files.size();
    return g_game.extCell(view.data(), name, x, y);
}

// all of these found?
static bool Have(std::initializer_list<int> sites) {
    for (int s : sites) if (!s_site[s]) return false;
    return true;
}

// Replaces "and <reg>, 0FFFFFFh" (6 bytes) by a call that uses 0FFFFh for an FD form ID. movEax: mov eax, <reg>; andReg: the
// first two bytes of the and. Registers and stack stay as they were; the flags are not used after any of these places.
static uint8_t* LowIDStub(std::initializer_list<uint8_t> movEax, std::initializer_list<uint8_t> andReg) {
    Code c;
    c.put({0x50});                                   // push rax
    c.put(movEax);
    c.put({0xC1, 0xE8, 0x18});                       // shr eax, 24
    c.put({0x3D, 0xFD, 0x00, 0x00, 0x00});           // cmp eax, 0FDh
    AndAnyMedium(c);
    c.put({0x58});                                   // pop rax  (flags kept)
    c.put({0x75, 0x07});                             // jne other
    c.put(andReg); c.put({0xFF, 0xFF, 0x00, 0x00});  // and reg, 0FFFFh
    c.put({0xC3});
    c.put(andReg); c.put({0xFF, 0xFF, 0xFF, 0x00});  // other: and reg, 0FFFFFFh
    c.put({0xC3});
    return EmitCave(c);
}

static void PatchPrecombines() {
    // Plugin and mesh names: form ID in eax; file -> rbx, the ID in the file -> r14d
    if (!s_site[kPrecombine] || Rel32At(s_site[kPrecombine] + 3) != (uintptr_t)g_game.dataHandler) {
        Log("ERROR: precombine lookup doesn't match; medium precombines not patched");
    } else {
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
        c.put({0x44, 0x8B, 0xF0});                // mov r14d, eax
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
        PatchRegion(s_site[kPrecombine], 0x49, {0x8B, 0xC8}, EmitCave(c), {}, s_site[kPrecombine] + 0x49);   // mov ecx, eax
        Log("precombine lookup patched");
    }
    // BGSCombinedCellGeometryDB::CDX::GetRefrKeys replaces the load task's form ID with the cell's own: the top byte it had, and
    // the low 24 bits stored in the .cdx, which don't know the medium index. FD: keep the top 16 bits
    if (s_site[kRefrKeys]) {
        Code c;
        c.put({0x8B, 0xC1});                             // mov eax, ecx     ; eax is free here
        c.put({0xC1, 0xE8, 0x18});                       // shr eax, 24
        c.put({0x3D, 0xFD, 0x00, 0x00, 0x00});           // cmp eax, 0FDh
        AndAnyMedium(c);
        c.put({0x75, 0x07});                             // jne other
        c.put({0x81, 0xE1, 0x00, 0x00, 0xFF, 0xFF});     // and ecx, 0FFFF0000h
        c.put({0xC3});
        c.put({0x81, 0xE1, 0x00, 0x00, 0x00, 0xFF});     // other: and ecx, 0FF000000h ; original
        c.put({0xC3});
        PatchRegion(s_site[kRefrKeys], 6, {}, EmitCave(c), {}, 0);
        Log("precombine cell IDs from .cdx files patched");
    } else Log("ERROR: precombined meshes load for the first medium plugin only");
}

// Previs object map (BSPreCulledObjects::UpdateIDto3DMap). The engine keys its own precombined meshes there as
// FD000000 | (cellX & 31) << 19 | (cellY & 31) << 14 | index, so a medium reference or LAND registered under its FDmmyyyy form ID
// can overwrite or remove a precombine's entry. The 11 call sites that pass a real form ID skip FD IDs; the 2 precombine sites
// are untouched. What needs an entry to be drawn is registered as a dynamic object instead (LAND: Hook_LandUpdateMap;
// references in a medium cell's own previs: Hook_RegisterStaticRef).
static void PatchPrevisMap() {
    struct { int site; uint8_t op; } sites[] = {
        {kLandSetID1, 0xE8}, {kLandSetID2, 0xE8}, {kLandAttach, 0xE8}, {kLandDetach, 0xE8}, {kRefRegister, 0xE8}, {kRefSet3D1, 0xE8},
        {kRefSet3D2, 0xE8}, {kWaterAdd, 0xE8}, {kWaterRemove, 0xE9}, {kAutoWater, 0xE8}, {kDeleter, 0xE8}};
    uintptr_t target = s_site[kLandAttach] ? CallAt(s_site[kLandAttach]) : 0;
    bool ok = target != 0;
    for (const auto& s : sites) ok = ok && s_site[s.site] && CallAt(s_site[s.site], s.op) == target;
    if (!ok) {
        Log("ERROR: previs map fix not installed: medium references can collide with precombined meshes in previs culling");
        return;
    }
    g_game.updateMap = (UpdateIDto3DMap_t)target;
    // mov eax, ecx; shr eax, 24; cmp eax, 0FDh; <AndAnyMedium>; jne on; lock inc [count]; ret; on: jmp UpdateIDto3DMap
    Code c;
    c.put({0x89, 0xC8, 0xC1, 0xE8, 0x18, 0x3D, 0xFD, 0x00, 0x00, 0x00});
    AndAnyMedium(c);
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
    s_visSkipped = (volatile LONG*)(cave + cnt);
    // The hooks call the functions that Attach3D itself calls, just before, for LAND made at run time
    uintptr_t land = s_site[kLandAttach];
    g_game.childNode = (GetChildNode_t)CallAt(land - 0x7C);
    g_game.visibilityData = (void**)Rel32At(land - 0x74);
    g_game.registerDynamic = (RegisterDynamicObject_t)CallAt(land - 0x6A);
    g_game.callbackForObj = (AddCallbackForObj_t)CallAt(land - 0x49);
    g_game.callbackForID = (AddCallbackForID_t)CallAt(land + 0x1E);
    for (const auto& s : sites)
        Write5(s_site[s.site], s.op, s.site == kLandAttach ? AbsJumpStub((void*)&Hook_LandUpdateMap) : cave);
    Write5(land + 0x1E, 0xE8, AbsJumpStub((void*)&Hook_LandAddCallback));
    Log("previs map fix installed: medium form IDs are kept out of the previs object map (11 sites); medium terrain is drawn as a "
        "dynamic object");
}

// A medium cell's own previs references (see Hook_RegisterStaticRef)
static void PatchPrevisRefs() {
    uintptr_t site = s_site[kRefStatic];
    if (!site) {
        Log("ERROR: references in the previs of medium plugins may not be drawn");
        return;
    }
    s_usesStaticVisibility = (UsesStaticVisibility_t)CallAt(site);
    s_getExtraByType = (GetExtraByType_t)CallAt(site + 0x12);
    s_setDoorIDOpen = (SetDoorIDOpen_t)CallAt(site + 0x2A, 0xE9);
    Write5(site, 0xE8, AbsJumpStub((void*)&Hook_RegisterStaticRef));
    Log("previs reference fix installed: a medium cell's own previs references are drawn as dynamic objects");
}

// Scripts that work out form IDs (see Hook_ScriptGetForm)
static void PatchScriptIDs() {
    if (!Have({kScriptGetFormID, kScriptGetForm}) || CallAt(s_site[kScriptGetForm] + 3, 0xE9) != (uintptr_t)g_game.getFormByID) {
        Log("ERROR: scripts that work out form IDs may get another medium plugin's records");
        return;
    }
    Write5(s_site[kScriptGetFormID], 0xE9, AbsJumpStub((void*)&Hook_ScriptGetFormID));
    Write5(s_site[kScriptGetForm], 0xE9, AbsJumpStub((void*)&Hook_ScriptGetForm));
    Log("script form ID fix installed: IDs that scripts work out from a medium form's ID stay in its plugin");
}

static void PatchTerrain() {
    if (!Have({kLabelCheck, kLandSeek, kLandWorld})) {
        Log("ERROR: medium terrain fix not installed");
        return;
    }
    if ((g_tls = TlsAlloc()) == TLS_OUT_OF_INDEXES) {
        Log("ERROR: no TLS slot; medium terrain fix not installed");
        return;
    }
    s_prevFindForm = (FindForm_t)CallAt(s_site[kLandSeek]);
    s_prevFindLand = (FindLand_t)CallAt(s_site[kLandWorld]);
    Write5(s_site[kLandSeek], 0xE8, AbsJumpStub((void*)&Hook_FindFormForLand));
    Write5(s_site[kLandWorld], 0xE8, AbsJumpStub((void*)&Hook_FindLandDataForLand));
    Write5(s_site[kLabelCheck], 0xE9, AbsJumpStub((void*)&Hook_FormMatchesGroupLabel));
    Log("medium terrain fix installed");
}

static void PatchPrevis() {
    // The game's set of closed doors is keyed by FE000000 | (form ID & 0FFFFFFh), and asked with the ID stored in the .uvd, which
    // has no medium index: without this the closed doors of every medium plugin but the first count as open
    if (s_site[kDoorKey]) {
        PatchRegion(s_site[kDoorKey], 6, {}, LowIDStub({0x89, 0xD8}, {0x81, 0xE3}), {}, 0);   // ebx
        Log("medium previs door fix installed");
    }
    if (!Have({kPrevis1, kPrevis2, kPrevis3, kPrevis4, kCdxCalls, kCdxCall2, kCdxKey})) {
        Log("ERROR: medium previs/.cdx fix not installed");
        return;
    }
    // .uvd names
    uint8_t* name = LowIDStub({0x89, 0xC8}, {0x81, 0xE1});   // ecx
    for (int s : {kPrevis1, kPrevis2, kPrevis3, kPrevis4}) PatchRegion(s_site[s], 6, {}, name, {}, 0);
    // .cdx index: FD | medium index << 8, passed on in edx whole
    void* index = AbsJumpStub((void*)&Hook_CdxIndex);
    for (int s : {kCdxCalls, kCdxCall2}) {
        Write5(s_site[s], 0xE8, index);
        WriteBytes(s_site[s] + 5, {0x89, 0xC2, 0x90});       // movzx edx, al -> mov edx, eax; nop
    }
    // .cdx key: index FD -> (FD << 56) | (medium index << 48); anything else as before.
    // The patch replaces "shl r15, 56; mov [rsp+68h], rdx" (9 bytes)
    Code k;
    k.put({0x48, 0x89, 0x54, 0x24, 0x70});           // mov [rsp+70h], rdx  ; [rsp+68h] outside this call
    k.put({0x50});                                   // push rax
    k.put({0x44, 0x89, 0xF8});                       // mov eax, r15d
    k.put({0x3C, 0xFD});                             // cmp al, 0FDh
    k.put({0x58});                                   // pop rax  (flags kept)
    k.put({0x75, 0x00});                             // jne other (offset set below)
    size_t jneOther = k.b.size() - 1;
    k.put({0x51});                                   // push rcx
    k.put({0x4C, 0x89, 0xF9});                       // mov rcx, r15
    k.put({0x48, 0xC1, 0xE9, 0x08});                 // shr rcx, 8
    k.put({0x81, 0xE1, 0xFF, 0x00, 0x00, 0x00});     // and ecx, 0FFh       ; medium index
    k.put({0x48, 0xC1, 0xE1, 0x30});                 // shl rcx, 48
    k.put({0x49, 0xC1, 0xE7, 0x38});                 // shl r15, 56         ; original
    k.put({0x49, 0x09, 0xCF});                       // or r15, rcx
    k.put({0x59});                                   // pop rcx
    k.put({0xC3});
    k.b[jneOther] = (uint8_t)(k.b.size() - (jneOther + 1));
    k.put({0x49, 0xC1, 0xE7, 0x38});                 // other: shl r15, 56
    k.put({0xC3});
    PatchRegion(s_site[kCdxKey], 9, {}, EmitCave(k), {}, 0);
    Log("medium previs/.cdx fix installed");
}

// What only affects how the world looks. Done once every F4SE plugin has loaded, as in the OG version
static void ApplyDeferred() {
    if (!s_corePatched || s_deferredDone) return;
    s_deferredDone = true;
    DropChangedSites();
    s_writing = kOptional;
    uintptr_t cell = s_site[kExtCell1] ? CallAt(s_site[kExtCell1]) : 0;
    if (cell && s_site[kExtCell2] && CallAt(s_site[kExtCell2]) == cell) {
        g_game.extCell = (GetExtCell_t)cell;
        void* stub = AbsJumpStub((void*)&Hook_GetExtCellByEditorID);
        for (int s : {kExtCell1, kExtCell2}) Write5(s_site[s], 0xE8, stub);
    } else Log("ERROR: coc to exterior cells of medium plugins by name: not installed");
    PatchPrecombines();
    PatchPrevisMap();
    PatchPrevisRefs();
    if (GetSetting("bScriptIDs", 1) == 0) Log("script form ID fix off (bScriptIDs=0)");
    else PatchScriptIDs();
    if (GetSetting("bTerrain", 1) == 0) Log("medium terrain fix off (bTerrain=0)");
    else PatchTerrain();
    if (GetSetting("bPrecombinesPrevis", 1) == 0) Log("medium previs/.cdx fix off (bPrecombinesPrevis=0)");
    else PatchPrevis();
}

// F4SE 0.7.9's serialization interface: version, then 12 function pointers; ResolveFormId is the last.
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
    return module != GetModuleHandleA(NULL) && strstr(name, "f4se_1_11_") != nullptr;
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

__declspec(dllexport) F4SEPluginVersionData F4SEPlugin_Version = {
    1, kPluginVersion, "MediumMasters", "Jaymach", 0, 4, {kRuntime_1_11_240, 0}, 0, 0, 0, {0}};

#ifdef MM_TEST
static int s_testWarnings = 0;
__declspec(dllexport) int MM_TestWarnings() { return s_testWarnings; }
static void (*s_testBeforeDeferred)() = nullptr;   // stands in for a plugin that loads after this one
__declspec(dllexport) void MM_TestSetBeforeDeferred(void (*fn)()) { s_testBeforeDeferred = fn; }
// Test entry: patch an executable image mapped at `base` (the test harness maps Fallout4.exe itself)
__declspec(dllexport) bool MM_TestPatch(uintptr_t base, const char* logPath) {
    g_log = fopen(logPath, "w");
    g_base = base;
    s_showWarning = [](const char*) { s_testWarnings++; };
    s_corePatched = ApplyPatches();
    if (s_testBeforeDeferred) s_testBeforeDeferred();
    if (s_corePatched) ApplyDeferred();
    return s_corePatched;
}
__declspec(dllexport) bool MM_TestResolve(uint32_t id, uint32_t* out) { return Hook_F4SEResolveFormId(id, out); }
__declspec(dllexport) bool MM_TestResolveHandle(uint64_t h, uint64_t* out) { return Hook_F4SEResolveHandle(h, out); }
__declspec(dllexport) uint32_t MM_TestMediumCount() { return s_live.count; }
__declspec(dllexport) uint32_t* MM_TestHaveMediums() { return (uint32_t*)&s_haveMediums; }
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
    if (f4se->isEditor) return false;
    OpenLog();
    Log("MediumMasters %s for Fallout 4 Anniversary Edition; this is %u.%u.%u", kVersionText, f4se->runtimeVersion >> 24,
        (f4se->runtimeVersion >> 16) & 0xFF, (f4se->runtimeVersion >> 4) & 0xFFF);
    if (f4se->runtimeVersion != kRuntime_1_11_240) {
        Log("ERROR: made for 1.11.240 only; not loaded");
        return false;
    }
    g_handle = f4se->GetPluginHandle();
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
