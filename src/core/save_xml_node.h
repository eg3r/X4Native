#pragma once
// ---------------------------------------------------------------------------
// Save XML nodes for extensions
// ---------------------------------------------------------------------------
// An extension builds and reads the nodes of a save through these calls; the
// node layout stays here (save_xml_layout.h). Nodes are built as the game's own
// writers build them: allocated with GameAlloc, so the game frees them with the
// rest of the save once appended to one of its nodes. A node that is never
// appended is the extension's to free, with destroy.
//
// Free of MinHook and of the logger so the logic can be tested on its own;
// core.cpp hands it the game's functions and the log sink.
// ---------------------------------------------------------------------------

#include <x4_game_func_table.h>

#include <cstddef>
#include <cstdint>

namespace x4n {

class SaveXmlNode {
public:
    /// Receives the core's log lines. Null leaves them unsaid.
    using LogFn = void (*)(const char* line);

    /// The game's functions the nodes are built with; null until the core
    /// resolves them.
    static void attach(const X4GameFunctions* game, LogFn log);

    /// A new element node, or null when the game's functions are not resolved.
    static void* create(int32_t element);

    /// The longest value an extension may store. libxml2 refuses a value over
    /// XML_MAX_TEXT_LENGTH, 10,000,000 bytes, as the game's reader is created
    /// without the huge-document option; this leaves a margin under it.
    static constexpr size_t kMaxValueBytes = 8000000;

    /// Sets or replaces an attribute. False for a null node or value. A value
    /// over kMaxValueBytes, or one that is not XML text (see xml_text), is
    /// refused and logged with `ext_id`.
    static bool set_attribute(void* node, int32_t attribute, const char* value, const char* ext_id);

    /// Whether `size` bytes at `value` are UTF-8 whose every character XML 1.0
    /// allows: tab, line feed, carriage return, U+0020 to U+D7FF, U+E000 to
    /// U+FFFD and U+10000 to U+10FFFF. libxml2 refuses a save holding any other.
    static bool xml_text(const char* value, size_t size);

    /// Appends `child` to `parent`'s children. False when either is null.
    static bool append_child(void* parent, void* child);

    /// Frees a node that was never appended, with everything under it, as the
    /// game frees a child: XmlNode_Destroy, then GameFree. Does nothing for a
    /// null node, or while either function is unresolved.
    static void destroy(void* node);

    /// The attribute's value, owned by the node, or null.
    static const char* get_attribute(const void* node, int32_t attribute);

    /// The node's element number; 0 for a text node or null.
    static int32_t element(const void* node);

    /// Writes up to `capacity` child pointers to `out` and returns the number
    /// of children; with `out` null, only the number.
    static size_t children(const void* node, void** out, size_t capacity);

private:
    static const X4GameFunctions* s_game;
    static LogFn                  s_log;
};

} // namespace x4n
