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
// Free of MinHook so the logic can be tested on its own; core.cpp hands it the
// game's functions.
// ---------------------------------------------------------------------------

#include <x4_game_func_table.h>

#include <cstddef>
#include <cstdint>

namespace x4n {

class SaveXmlNode {
public:
    /// The game's functions the nodes are built with; null until the core
    /// resolves them.
    static void attach(const X4GameFunctions* game);

    /// A new element node. Null while the names are detached or the game's
    /// functions are not resolved, and for a number without a name (see
    /// SaveXml::name_of), which is logged.
    static void* create(int32_t element);

    /// The most an element with its attributes may take in the save file, not
    /// counting its children. The game's reader is created without the
    /// huge-document option, so libxml2 stops at a start tag over 10,000,000
    /// bytes as written, and the whole save fails to load. This leaves a margin
    /// under it.
    static constexpr size_t kMaxElementBytes = 8000000;

    /// Sets or replaces an attribute. False for a null node or value, and while
    /// the names are detached. A number without a name (see SaveXml::name_of), a
    /// value that would take the element over kMaxElementBytes, and one that is
    /// not XML text (see xml_text) are refused; the attribute keeps the value it
    /// had. Each refusal is logged with `ext_id`, once per session.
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

    /// The attribute's value, or null. It stays valid until an attribute of the
    /// node is set or the node is freed.
    static const char* get_attribute(const void* node, int32_t attribute);

    /// The node's element number; 0 for a text node or null.
    static int32_t element(const void* node);

    /// Writes up to `capacity` child pointers to `out` and returns the number
    /// of children; with `out` null, only the number.
    static size_t children(const void* node, void** out, size_t capacity);

private:
    /// Counted for each name with its quotes and spacing.
    static constexpr size_t kNameBytes = 64;

    /// The bytes `node`'s start tag takes in the save file once `attribute`
    /// holds `value`; while that is within kMaxElementBytes, an upper bound.
    static size_t element_bytes_with(const void* node, int32_t attribute, const char* value);

    static const X4GameFunctions* s_game;
};

} // namespace x4n
