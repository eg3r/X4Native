// ---------------------------------------------------------------------------
// X4Native Extension SDK
// ---------------------------------------------------------------------------
//
// Include this header in your native extension DLL to integrate with
// X4Native. See the project documentation for the full guide.
//
// Minimal extension:
//
//   #include "x4native_extension.h"
//
//   X4NATIVE_EXPORT int x4native_api_version(void) {
//       return X4NATIVE_API_VERSION;
//   }
//
//   X4NATIVE_EXPORT int x4native_init(X4NativeAPI* api) {
//       api->log(X4NATIVE_LOG_INFO, "Hello from my extension!");
//       return X4NATIVE_OK;
//   }
//
//   X4NATIVE_EXPORT void x4native_shutdown(void) {}
//
// ---------------------------------------------------------------------------
#ifndef X4NATIVE_EXTENSION_H
#define X4NATIVE_EXTENSION_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdint.h>

// ---- Version & constants -------------------------------------------------
#define X4NATIVE_API_VERSION  1

#define X4NATIVE_OK     0
#define X4NATIVE_ERROR  1

#define X4NATIVE_LOG_DEBUG  0
#define X4NATIVE_LOG_INFO   1
#define X4NATIVE_LOG_WARN   2
#define X4NATIVE_LOG_ERROR  3

// ---- Settings types (declared in x4native.json "settings" array) ---------
#define X4N_SETTING_TOGGLE   0
#define X4N_SETTING_DROPDOWN 1
#define X4N_SETTING_SLIDER   2

// Payload fired on the "on_setting_changed" event. Only the field matching
// `type` is meaningful. Strings live only for the duration of the callback.
typedef struct X4NativeSettingChanged {
    const char* extension_id;
    const char* key;
    int         type;     // X4N_SETTING_*
    int         b;
    double      d;
    const char* s;
} X4NativeSettingChanged;

// ---- Export macro ---------------------------------------------------------
#ifdef _MSC_VER
  #define X4NATIVE_EXPORT extern "C" __declspec(dllexport)
#elif defined(__GNUC__)
  #define X4NATIVE_EXPORT extern "C" __attribute__((visibility("default")))
#else
  #define X4NATIVE_EXPORT extern "C"
#endif

// ---- Event callback ------------------------------------------------------
//   event_name:  Name of the event being fired (e.g. "on_game_loaded")
//   data:        Event-specific payload (may be NULL)
//   userdata:    Opaque pointer passed during subscribe()
typedef void (*X4NativeEventCallback)(const char* event_name,
                                      void* data,
                                      void* userdata);

// ---- Hook types (internal — wrapped by x4n::hook in x4native.h) ---------

// Context passed to raw hook callbacks (internal dispatcher type).
// Extensions never construct this — the framework fills it in.
typedef struct X4HookContext {
    const char* function_name;
    void**      args;            // Array of pointers to each argument
    void*       result;          // Pointer to return value buffer (zero-initialized)
    int         skip_original;   // OR-gate: any setter causes skip
    void*       userdata;
} X4HookContext;

// Raw hook callback signature. Returns 0 on success.
typedef int (*X4HookCallback)(X4HookContext* ctx);

// ---- Lua-property accessor types -----------------------------------------
// Discriminator + tagged-union for `Get*Data(key, field)`-style host Lua
// C-funcs. Used by api->get_lua_property / get_lua_property_str.

typedef enum {
    X4N_KEY_STRING,   // ware ids, faction ids, …
    X4N_KEY_UINT64,   // UniverseID-keyed lookups
} X4nLuaKeyType;

typedef struct {
    X4nLuaKeyType type;
    union {
        const char* s;
        uint64_t    u;
    } v;
} X4nLuaKey;

typedef enum {
    X4N_VAL_INT64,    // out: int64_t*
    X4N_VAL_DOUBLE,   // out: double*
    X4N_VAL_BOOL,     // out: bool*
} X4nLuaValueType;

// ---- Forward declaration for game function table -------------------------
// Include x4_game_func_table.h for the full struct definition.
// The struct contains both exported and internal (RE'd) functions.
struct X4GameFunctions;

// ---- API context ---------------------------------------------------------
// Passed to x4native_init(). Pointers remain valid until x4native_shutdown().
typedef struct X4NativeAPI {
    int api_version;

    // --- Event system ---
    int  (*subscribe)(const char* event_name,
                      X4NativeEventCallback callback,
                      void* userdata,
                      void* _api_ptr);
    void (*unsubscribe)(int subscription_id);
    void (*raise_event)(const char* event_name, void* data);

    // --- Lua bridge (outbound: C++ → Lua) ---
    // Dispatches to all Lua scripts that called RegisterEvent(name, fn).
    // Equivalent to MD's <raise_lua_event> but callable from C++.
    // param is a string argument passed to listeners (or NULL).
    // Must be called from UI thread (i.e. from within an event callback).
    // Returns 0 on success, non-zero on error.
    int  (*raise_lua_event)(const char* event_name, const char* param);

    // --- Lua bridge (inbound: Lua → C++) ---
    // Register a dynamic Lua→C++ event bridge. When lua_event fires in Lua,
    // the framework calls RegisterEvent and forwards it as cpp_event to the
    // C++ event bus. Returns 0 on success.
    int  (*register_lua_bridge)(const char* lua_event, const char* cpp_event);

    // --- Logging ---
    void (*log)(int level, const char* message);

    // --- Info ---
    const char* (*get_game_version)(void);
    const char* (*get_x4native_version)(void);
    const char* extension_path;                // Abs path to calling ext's folder

    // --- Game API (resolved at startup) ---
    // Type-safe table of 2000+ game function pointers.
    // Include x4_game_func_table.h and/or cache this pointer during init:
    //   X4GameFunctions* game = api->game;
    //   if (game->GetPlayerID) player = game->GetPlayerID();
    struct X4GameFunctions* game;

    // Named lookup for any exported function (typed or untyped).
    // Returns NULL if the function name is not found in X4.exe.
    void* (*get_game_function)(const char* name);

    // Number of function pointer slots in the game-> struct.
    // Extensions compiled against a newer SDK should check this before
    // accessing high-index fields that may not exist at runtime.
    int game_func_count;

    // X4.exe image base address. Use for resolving global RVAs:
    //   void* ptr = *(void**)(api->exe_base + MY_RVA);
    // Populated once at framework startup. Always non-zero after init.
    uintptr_t exe_base;

    // Game build number the types/functions were extracted from (e.g. 900).
    int game_types_build;

    // --- Hook system (internal — wrapped by x4n::hook in x4native.h) ---
    // Install a before-hook on a game function. Returns hook ID (>0) or -1.
    // _api_ptr: pointer to this X4NativeAPI (passed by SDK wrapper for context).
    int  (*hook_before)(const char* function_name,
                        X4HookCallback callback, void* userdata,
                        void* _api_ptr);
    // Install an after-hook on a game function. Returns hook ID (>0) or -1.
    int  (*hook_after)(const char* function_name,
                       X4HookCallback callback, void* userdata,
                       void* _api_ptr);
    // Remove a hook by ID.
    void (*unhook)(int hook_id);

    // Internal: typed-dispatch plumbing (called by x4native.h templates).
    // Do not call directly — use x4n::hook::before<>() / after<>() instead.
    void* (*_ensure_detour)(const char* function_name, void* detour_fn);
    void  (*_run_before_hooks)(X4HookContext* ctx);
    void  (*_run_after_hooks)(X4HookContext* ctx);

    // --- Internal (non-exported) function resolution ---
    // Resolve a non-exported game function by name via the RVA database
    // (native/version_db/internal_functions.json). Returns NULL if not found
    // for the current game version. Use this for reverse-engineered functions
    // that aren't in X4.exe's export table.
    void* (*resolve_internal)(const char* name);

    // --- MD event subscription (O(1) dispatch by type_id) ---
    // Subscribe to MD events before/after dispatch. Type IDs from x4_md_events.h.
    // Returns subscription ID (>0), or -1 on error. Unsubscribe via unsubscribe().
    int  (*md_subscribe_before)(uint32_t type_id,
                                X4NativeEventCallback callback, void* userdata,
                                void* _api_ptr);
    int  (*md_subscribe_after)(uint32_t type_id,
                               X4NativeEventCallback callback, void* userdata,
                               void* _api_ptr);

    // --- Stash (in-memory key-value, survives /reloadui and hot-reload) ---
    // Data lives in the proxy DLL (pinned in memory for the process lifetime).
    // Lost on game exit. Namespace isolates keys; by convention use your
    // extension name. The C++ SDK (x4n::stash) auto-namespaces for you.
    //
    // stash_set: copy data into the stash. Returns 1 on success, 0 on error.
    int         (*stash_set)(const char* ns, const char* key,
                             const void* data, uint32_t size);
    // stash_get: returns pointer to internal buffer (valid until next set/remove
    //            on the same key). Returns NULL if not found.
    const void* (*stash_get)(const char* ns, const char* key,
                             uint32_t* out_size);
    // stash_remove: remove a single key. Returns 1 if found, 0 otherwise.
    int         (*stash_remove)(const char* ns, const char* key);
    // stash_clear: remove all keys in a namespace.
    void        (*stash_clear)(const char* ns);

    // --- Per-extension context (set by framework during init) ---
    // Canonical unique identifier — content.xml root <content id="..."> attribute.
    // X4 enforces uniqueness of this id across enabled extensions. All framework
    // routing (stash namespacing, scoped events, log files, user settings) is
    // keyed on this.
    const char* _ext_id;
    // Human-facing name — content.xml <content name="..."> attribute. Used for
    // log line prefixes and UI, never for identity matching.
    const char* _ext_display_name;
    intptr_t    _ext_priority;          // Load priority
    void*       _ext_subscription_ids;  // vector<int>* — event subscription IDs for auto-cleanup
    void*       _ext_log_handle;        // HANDLE — per-extension log file
    void*       _ext_log_fn;            // fn(int,cstr,ptr) — write to extension's own log
    void*       _ext_init_log_fn;       // fn(cstr,ptr) — reinitialize log with a new filename
    void*       _ext_log_named_fn;      // fn(int,cstr,cstr,ptr) — one-shot write to named file
    void*       _ext_info;              // ExtensionInfo* — internal framework pointer

    // --- Runtime-resolved game offsets (populated by framework at startup) ---
    // Pre-computed struct of all version-dependent values.
    // Extensions read from this via x4n::offsets() — never need recompilation.
    const void* offsets;            // X4GameOffsets* — internal, used by SDK inline functions

    // --- Per-extension settings (declared in x4native.json "settings" array) ---
    // Typed getters/setters scoped to the calling extension. Unknown keys or
    // type mismatches return the `fallback` and are logged. set_* writes the
    // value to <profile>\x4native\<ext_id>.user.json and fires
    // `on_setting_changed` (payload: X4NativeSettingChanged).
    int         (*get_setting_bool)  (const char* key, int fallback,
                                      void* _api_ptr);
    double      (*get_setting_number)(const char* key, double fallback,
                                      void* _api_ptr);
    const char* (*get_setting_string)(const char* key, const char* fallback,
                                      void* _api_ptr);

    void        (*set_setting_bool)  (const char* key, int value,
                                      void* _api_ptr);
    void        (*set_setting_number)(const char* key, double value,
                                      void* _api_ptr);
    void        (*set_setting_string)(const char* key, const char* value,
                                      void* _api_ptr);

    // --- Lua-property accessors (UI thread only). SDK wrappers in
    //     x4n_ware.h / x4n_entity.h / x4n_<domain>.h. Out untouched on
    //     failure. Strict type check — value-type mismatch returns false. ---

    // Numeric / bool by-value primitive. `out` typed by `vt`:
    //   X4N_VAL_INT64  → int64_t*    X4N_VAL_DOUBLE → double*
    //   X4N_VAL_BOOL   → bool*
    bool (*get_lua_property)(const char* getter_fn,
                             X4nLuaKey   key,
                             const char* field,
                             X4nLuaValueType vt,
                             void* out);

    // String primitive — copies into `out_buf`, nul-terminates on success.
    // Returns false if the field is missing, non-string, or too long for
    // the buffer (truncation is treated as failure so callers detect it).
    bool (*get_lua_property_str)(const char* getter_fn,
                                 X4nLuaKey   key,
                                 const char* field,
                                 char*       out_buf,
                                 size_t      buf_size);

    // Reserved, always NULL. An SDK build outside this repository (tag
    // v9.0.0-611726-cvazer.1) has `savexml_register` in this slot; an extension
    // built against it then sees that call as unavailable instead of reaching
    // another function.
    void*       _reserved_savexml_register;

    // --- Save data (per extension, stored in the savegame). SDK wrapper in
    //     x4n_save.h. Values are scoped to the calling extension and belong to
    //     the game that is loaded; they can be read and written from the
    //     `on_save_data_ready` event on. ---

    // Stores a copy of `data` under `key`. Returns 1, or 0 while no game's
    // values are loaded, for an empty or too long key, for a too large value,
    // or when the store is full.
    int         (*save_set)(const char* key, const void* data, uint32_t size,
                            void* _api_ptr);
    // Returns the stored bytes, or NULL. The bytes are followed by a NUL and
    // stay valid until this extension changes the key or another game loads.
    const void* (*save_get)(const char* key, uint32_t* out_size,
                            void* _api_ptr);
    // Removes one key. Returns 1 if it existed.
    int         (*save_remove)(const char* key, void* _api_ptr);
    // Removes every key of the calling extension.
    void        (*save_clear)(void* _api_ptr);
    // Returns 1 once the values of the current game can be read and written.
    int         (*save_ready)(void);

    // --- SaveXML names. SDK wrappers in x4n_savexml.h. ---

    // Registers `local_name` under the calling extension's id and returns the
    // number both SaveXML lookups answer for the stored `<id>.<local_name>`.
    // `_api_ptr` is the caller's X4NativeAPI, as for the settings calls; the id
    // is the extension's content.xml id. `out_name`, when not null, receives
    // the stored name, owned by the core for its life. Returns 0, and null in
    // `out_name`, when the name cannot be registered.
    int32_t (*savexml_register)(const char* local_name, void* _api_ptr, const char** out_name);

    // The game's own number for `game_name`, or 0. Registers nothing.
    int32_t (*savexml_lookup)(const char* game_name);

    // Save XML nodes. The core keeps the node layout; extensions build and read
    // nodes through these calls only. A created node is the extension's until
    // it is appended to one of the game's nodes, and the game's from then on:
    // destroy_node frees one that is never appended, and only such a one.
    void*       (*savexml_create_node)(int32_t element);
    int         (*savexml_set_attribute)(void* node, int32_t attribute, const char* value, void* _api_ptr);
    int         (*savexml_append_child)(void* parent, void* child);
    void        (*savexml_destroy_node)(void* node);
    const char* (*savexml_get_attribute)(const void* node, int32_t attribute);
    int32_t     (*savexml_node_element)(const void* node);
    size_t      (*savexml_node_children)(const void* node, void** out, size_t capacity);

    // Trailing ABI pad. New function pointers are added by decrementing this
    // count — extensions compiled against an older header still see a valid
    // struct layout for every field they know about. Grow this array (never
    // shrink it) when the runway gets low; shrinking would silently break
    // already-compiled extensions.
    void* _reserved[8];
} X4NativeAPI;

// ---- Required exports from extension DLLs --------------------------------

// Return X4NATIVE_API_VERSION so the loader can check compatibility.
X4NATIVE_EXPORT int x4native_api_version(void);

// Called once when the extension is loaded. Register event subscriptions here.
// Return X4NATIVE_OK (0) on success.
X4NATIVE_EXPORT int x4native_init(X4NativeAPI* api);

// Called when the extension should release all resources.
X4NATIVE_EXPORT void x4native_shutdown(void);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // X4NATIVE_EXTENSION_H
