#include "save_xml_node.h"
#include "save_xml_layout.h"
#include "save_xml.h"
#include "logger.h"

#include <cstring>
#include <mutex>
#include <set>
#include <string>
#include <tuple>

namespace x4n {

namespace {

template <typename T>
T& at(void* node, size_t offset) {
    return *reinterpret_cast<T*>(static_cast<uint8_t*>(node) + offset);
}

template <typename T>
const T& at(const void* node, size_t offset) {
    return *reinterpret_cast<const T*>(static_cast<const uint8_t*>(node) + offset);
}

// A small vector inside a node: its entries inline at its start while its
// capacity is the inline capacity, otherwise a pointer to them there.
const uint8_t* entries(const void* node, size_t data, size_t capacity) {
    return at<size_t>(node, capacity) == X4_XML_NODE_INLINE_CAPACITY
        ? static_cast<const uint8_t*>(node) + data
        : at<const uint8_t*>(node, data);
}

// The text of a game std::string, read by its fields (save_xml_layout.h).
const char* game_string(const uint8_t* string) {
    return at<size_t>(string, X4_STRING_OFFSET_CAPACITY) > X4_STRING_INLINE_CAPACITY
        ? at<const char*>(string, 0)
        : reinterpret_cast<const char*>(string);
}

// The bytes a value takes in the save file. The game writes a tab, line feed or
// carriage return as "[\011]", "[\012]" or "[\015]" and lengthens a literal
// "[\0"; the XML writer then escapes the markup characters.
constexpr size_t kMostBytesPerChar = 6;
size_t written_bytes(const char* value) {
    size_t bytes = 0;
    for (; *value; ++value) {
        switch (*value) {
            case '"': case '\t': case '\n': case '\r': bytes += 6; break;
            case '&': bytes += 5; break;
            case '<': case '>': bytes += 4; break;
            case '[': bytes += 2; break;
            default: bytes += 1; break;
        }
    }
    return bytes;
}

enum class Refusal { NoName, Size, Text };

// Whether to log a refusal: once per session for each extension, number and
// reason. It comes back with every save, and a warning waits for the disk.
bool first_refusal(const char* ext_id, int32_t number, Refusal reason) {
    static std::mutex mutex;
    static std::set<std::tuple<std::string, int32_t, Refusal>> logged;
    std::lock_guard<std::mutex> lock(mutex);
    return logged.emplace(ext_id, number, reason).second;
}

} // namespace

const X4GameFunctions* SaveXmlNode::s_game = nullptr;

void SaveXmlNode::attach(const X4GameFunctions* game) { s_game = game; }

void* SaveXmlNode::create(int32_t element) {
    if (!s_game || !s_game->GameAlloc || !SaveXml::attached()) return nullptr;
    if (!SaveXml::name_of(element)) {
        if (first_refusal("", element, Refusal::NoName)) {
            Logger::warn("SaveXML: an element with the number {} refused: it has no name, and the game could not save it",
                         element);
        }
        return nullptr;
    }
    void* node = s_game->GameAlloc(X4_XML_NODE_SIZE, 0, 0, 0, X4_XML_NODE_ALIGNMENT);
    if (!node) return nullptr;

    // As the game's writers construct a node; the 8-byte store at the prefix
    // also clears the element, so the element is written after it.
    at<uint16_t>(node, X4_XML_NODE_OFFSET_SOURCE_LINE) = X4_XML_NODE_NO_SOURCE_LINE;
    at<int32_t>(node, X4_XML_NODE_OFFSET_SOURCE_COLUMN) = X4_XML_NODE_NO_SOURCE_COLUMN;
    at<uint64_t>(node, X4_XML_NODE_OFFSET_PREFIX) = 0;
    at<uint64_t>(node, X4_XML_NODE_OFFSET_TEXT) = 0;
    at<size_t>(node, X4_XML_NODE_OFFSET_ATTRIBUTE_CAPACITY) = X4_XML_NODE_INLINE_CAPACITY;
    at<size_t>(node, X4_XML_NODE_OFFSET_ATTRIBUTE_COUNT) = 0;
    at<size_t>(node, X4_XML_NODE_OFFSET_CHILD_CAPACITY) = X4_XML_NODE_INLINE_CAPACITY;
    at<size_t>(node, X4_XML_NODE_OFFSET_CHILD_COUNT) = 0;
    at<uint8_t>(node, X4_XML_NODE_OFFSET_FLAGS) = X4_XML_NODE_FLAG_ELEMENT;
    at<int32_t>(node, X4_XML_NODE_OFFSET_ELEMENT) = element;
    return node;
}

bool SaveXmlNode::set_attribute(void* node, int32_t attribute, const char* value, const char* ext_id) {
    if (!node || !value || !s_game || !s_game->XmlNode_SetAttribute || !SaveXml::attached()) return false;
    if (!ext_id) ext_id = "an extension";
    const char* name = SaveXml::name_of(attribute);
    if (!name) {
        if (first_refusal(ext_id, attribute, Refusal::NoName)) {
            Logger::warn("SaveXML: {}: an attribute with the number {} refused: it has no name, and the game could not save it",
                         ext_id, attribute);
        }
        return false;
    }
    if (const size_t bytes = element_bytes_with(node, attribute, value); bytes > kMaxElementBytes) {
        if (first_refusal(ext_id, attribute, Refusal::Size)) {
            Logger::warn("SaveXML: {}: '{}' refused: its element would take {} bytes in the save, over the limit of {}; "
                         "put large data in child elements", ext_id, name, bytes, kMaxElementBytes);
        }
        return false;
    }
    if (!xml_text(value, std::strlen(value))) {
        if (first_refusal(ext_id, attribute, Refusal::Text)) {
            Logger::warn("SaveXML: {}: '{}' refused a value that is not XML text (invalid UTF-8, or a character XML does not allow)",
                         ext_id, name);
        }
        return false;
    }
    s_game->XmlNode_SetAttribute(node, attribute, value);
    return true;
}

size_t SaveXmlNode::element_bytes_with(const void* node, int32_t attribute, const char* value) {
    const size_t count = at<size_t>(node, X4_XML_NODE_OFFSET_ATTRIBUTE_COUNT);
    const uint8_t* data =
        entries(node, X4_XML_NODE_OFFSET_ATTRIBUTES, X4_XML_NODE_OFFSET_ATTRIBUTE_CAPACITY);

    // An upper bound from the stored lengths alone. It settles every element but
    // a very large one without reading its values again.
    size_t most = kNameBytes + kNameBytes + kMostBytesPerChar * std::strlen(value);
    for (size_t i = 0; i < count; ++i) {
        const uint8_t* text = data + i * X4_XML_ATTRIBUTE_SIZE + X4_XML_ATTRIBUTE_OFFSET_VALUE;
        most += kNameBytes + kMostBytesPerChar * at<size_t>(text, X4_STRING_OFFSET_SIZE);
    }
    if (most <= kMaxElementBytes) return most;

    size_t bytes = kNameBytes + kNameBytes + written_bytes(value);  // the element's name, then the attribute
    for (size_t i = 0; i < count; ++i) {
        const uint8_t* entry = data + i * X4_XML_ATTRIBUTE_SIZE;
        if (at<int32_t>(entry, X4_XML_ATTRIBUTE_OFFSET_ID) == attribute) continue;  // replaced by `value`
        bytes += kNameBytes + written_bytes(game_string(entry + X4_XML_ATTRIBUTE_OFFSET_VALUE));
    }
    return bytes;
}

bool SaveXmlNode::xml_text(const char* value, size_t size) {
    const auto* byte = reinterpret_cast<const uint8_t*>(value);
    const auto* end = byte + size;
    while (byte < end) {
        const uint8_t lead = *byte;
        uint32_t code = 0;
        size_t length = 0;
        if (lead < 0x80) {
            code = lead;
            length = 1;
        } else if (lead >= 0xC2 && lead <= 0xDF) {
            code = lead & 0x1Fu;
            length = 2;
        } else if (lead >= 0xE0 && lead <= 0xEF) {
            code = lead & 0x0Fu;
            length = 3;
        } else if (lead >= 0xF0 && lead <= 0xF4) {
            code = lead & 0x07u;
            length = 4;
        } else {
            return false;
        }
        if (static_cast<size_t>(end - byte) < length) return false;
        for (size_t i = 1; i < length; ++i) {
            if ((byte[i] & 0xC0u) != 0x80u) return false;
            code = (code << 6) | (byte[i] & 0x3Fu);
        }
        // Overlong forms: the shortest encoding of each length starts here.
        if ((length == 3 && code < 0x800) || (length == 4 && code < 0x10000)) return false;
        const bool allowed = code == 0x09 || code == 0x0A || code == 0x0D ||
                             (code >= 0x20 && code <= 0xD7FF) || (code >= 0xE000 && code <= 0xFFFD) ||
                             (code >= 0x10000 && code <= 0x10FFFF);
        if (!allowed) return false;
        byte += length;
    }
    return true;
}

bool SaveXmlNode::append_child(void* parent, void* child) {
    if (!parent || !child || !s_game || !s_game->XmlNodeVector_PushBack) return false;
    void* const item = child;
    s_game->XmlNodeVector_PushBack(static_cast<uint8_t*>(parent) + X4_XML_NODE_OFFSET_CHILDREN, &item);
    return true;
}

void SaveXmlNode::destroy(void* node) {
    if (!node || !s_game || !s_game->XmlNode_Destroy || !s_game->GameFree) return;
    s_game->XmlNode_Destroy(node);
    s_game->GameFree(node);
}

const char* SaveXmlNode::get_attribute(const void* node, int32_t attribute) {
    if (!node) return nullptr;
    const size_t count = at<size_t>(node, X4_XML_NODE_OFFSET_ATTRIBUTE_COUNT);
    const uint8_t* data =
        entries(node, X4_XML_NODE_OFFSET_ATTRIBUTES, X4_XML_NODE_OFFSET_ATTRIBUTE_CAPACITY);
    for (size_t i = 0; i < count; ++i) {
        const uint8_t* entry = data + i * X4_XML_ATTRIBUTE_SIZE;
        if (at<int32_t>(entry, X4_XML_ATTRIBUTE_OFFSET_ID) == attribute) {
            return game_string(entry + X4_XML_ATTRIBUTE_OFFSET_VALUE);
        }
    }
    return nullptr;
}

int32_t SaveXmlNode::element(const void* node) {
    if (!node || (at<uint8_t>(node, X4_XML_NODE_OFFSET_FLAGS) & X4_XML_NODE_FLAG_TEXT)) return 0;
    return at<int32_t>(node, X4_XML_NODE_OFFSET_ELEMENT);
}

size_t SaveXmlNode::children(const void* node, void** out, size_t capacity) {
    if (!node) return 0;
    const size_t count = at<size_t>(node, X4_XML_NODE_OFFSET_CHILD_COUNT);
    if (out) {
        const uint8_t* data = entries(node, X4_XML_NODE_OFFSET_CHILDREN, X4_XML_NODE_OFFSET_CHILD_CAPACITY);
        for (size_t i = 0; i < count && i < capacity; ++i) out[i] = at<void*>(data, i * sizeof(void*));
    }
    return count;
}

} // namespace x4n
