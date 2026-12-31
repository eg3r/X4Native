#include "save_xml.h"
#include "logger.h"

#include <x4_manual_types.h>

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace x4n {

namespace {

/// The one character that separates an extension id from its local name. Every
/// registered name carries it and no game name does, so the lookups can send a
/// game name or a game number straight to the game without a table read.
constexpr char kSeparator = '.';

bool ascii_letter(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

bool ascii_digit(char c) { return c >= '0' && c <= '9'; }

/// An XML name as the game's parser accepts one: a letter or `_` first, then
/// letters, digits, `_`, `-` or `.`. The separator is checked apart, as a name
/// carrying it is stored under another extension's form.
bool valid_xml_name(const char* name) {
    if (!name || !*name) return false;
    if (!ascii_letter(*name) && *name != '_') return false;
    for (const char* p = name + 1; *p; ++p) {
        if (!ascii_letter(*p) && !ascii_digit(*p) && *p != '_' && *p != '-' && *p != '.') return false;
    }
    return true;
}

bool carries_separator(const char* name) { return std::strchr(name, kSeparator) != nullptr; }

}  // namespace

std::mutex                          SaveXml::s_register_mutex;
std::atomic<const SaveXml::Table*>  SaveXml::s_table{nullptr};
std::vector<std::unique_ptr<SaveXml::Table>> SaveXml::s_retired;
std::atomic<int32_t>                SaveXml::s_first_added{0};
std::atomic<bool>                   SaveXml::s_attached{false};
std::atomic<const void*>            SaveXml::s_namespace{nullptr};
std::once_flag                      SaveXml::s_separator_once;
bool                                SaveXml::s_separator_free = false;
std::atomic<SaveXml::FormatXMLNameFn> SaveXml::s_format_original{nullptr};
std::atomic<SaveXml::LookupNameFn>  SaveXml::s_lookup_original{nullptr};

std::mutex                          SaveXml::s_miss_mutex;
std::unordered_set<std::string, SaveXml::NameHash, SaveXml::NameEqual> SaveXml::s_missed;

std::mutex                          SaveXml::s_unserved_mutex;
std::vector<std::string>            SaveXml::s_unserved;

/// Handle over the game's SaveXML namespace object and its built-in name
/// table: one 24-byte entry per name the game knows, the name at +0x00 and its
/// number at +0x10, held inline in the namespace object and sorted by number.
class SaveXmlHandle {
    const uint8_t* ns_;

    template <typename T>
    const T& at(size_t offset) const { return *reinterpret_cast<const T*>(ns_ + offset); }

    size_t entry(size_t index) const { return X4_SAVEXML_OFFSET_ENTRIES + index * X4_SAVEXML_ENTRY_SIZE; }

public:
    explicit SaveXmlHandle(const void* ns) : ns_(static_cast<const uint8_t*>(ns)) {}

    size_t count() const { return at<size_t>(X4_SAVEXML_OFFSET_ENTRY_COUNT); }
    const char* name(size_t index) const { return at<const char*>(entry(index) + X4_SAVEXML_ENTRY_OFFSET_NAME); }
    int32_t number(size_t index) const { return at<int32_t>(entry(index) + X4_SAVEXML_ENTRY_OFFSET_ID); }
};

/// The highest number the game's table uses.
static int32_t highest_game_number(SaveXmlHandle table) {
    int32_t highest = 0;
    for (size_t i = 0; i < table.count(); ++i) {
        const int32_t number = table.number(i);
        if (number > highest) highest = number;
    }
    return highest;
}

void SaveXml::attach(FormatXMLNameFn format, LookupNameFn lookup, const void* ns) {
    s_namespace = ns;
    s_format_original = format;
    s_lookup_original = lookup;
    s_attached = true;
}

void SaveXml::detach(FormatXMLNameFn format, LookupNameFn lookup) {
    s_attached = false;
    s_format_original = format;
    s_lookup_original = lookup;

    std::lock_guard<std::mutex> miss_lock(s_miss_mutex);
    s_missed.clear();
}

bool SaveXml::attached() { return s_attached.load(std::memory_order_acquire); }

std::vector<std::string> SaveXml::unserved_extensions() {
    std::lock_guard<std::mutex> lock(s_unserved_mutex);
    return s_unserved;
}

int32_t SaveXml::register_name(const void* ns, const char* ext_id, const char* local_name,
                               const char** out_name) {
    if (out_name) *out_name = nullptr;
    if (!attached()) {
        if (ext_id && *ext_id) {
            std::lock_guard<std::mutex> lock(s_unserved_mutex);
            if (std::find(s_unserved.begin(), s_unserved.end(), ext_id) == s_unserved.end()) s_unserved.emplace_back(ext_id);
        }
        return 0;
    }

    if (!ext_id || !*ext_id) {
        Logger::warn("SaveXML: a registration arrived without a calling extension; refused");
        return 0;
    }
    if (!valid_xml_name(ext_id)) {
        Logger::warn("SaveXML: extension id '{}' refused: not a valid XML name, so its names cannot be written to a save",
                     ext_id);
        return 0;
    }
    if (carries_separator(ext_id)) {
        Logger::warn("SaveXML: extension id '{}' refused: it contains the separator '{}'", ext_id, kSeparator);
        return 0;
    }
    if (!local_name || !*local_name) {
        Logger::warn("SaveXML: {}: an empty local name refused", ext_id);
        return 0;
    }
    if (!valid_xml_name(local_name)) {
        Logger::warn("SaveXML: {}: local name '{}' refused: not a valid XML name", ext_id, local_name);
        return 0;
    }
    if (carries_separator(local_name)) {
        Logger::warn("SaveXML: {}: local name '{}' refused: it contains the separator '{}'", ext_id, local_name,
                     kSeparator);
        return 0;
    }
    if (!ns || !separator_free()) return 0;

    std::string full(ext_id);
    full.push_back(kSeparator);
    full += local_name;

    std::lock_guard<std::mutex> lock(s_register_mutex);

    const Table* old = s_table.load(std::memory_order_acquire);
    if (old) {
        const auto found = old->numbers.find(full);
        if (found != old->numbers.end()) {
            const auto index = static_cast<size_t>(found->second - s_first_added.load(std::memory_order_relaxed));
            if (out_name) *out_name = old->names[index].c_str();
            return found->second;
        }
    }

    int32_t first = s_first_added.load(std::memory_order_relaxed);
    if (first == 0) {
        first = highest_game_number(SaveXmlHandle(ns)) + 1;
        if (first <= 0) return 0;
    }

    auto next = std::make_unique<Table>();
    if (old) {
        next->numbers = old->numbers;
        next->names   = old->names;
    }

    const int32_t number = first + static_cast<int32_t>(next->names.size());
    next->numbers.emplace(full, number);
    next->names.push_back(full);

    // The table is published before its first number, so a detour that sees a
    // number at or above `first_added` also sees the table holding it. Both are
    // kept until the core shuts down: a detour on another thread may still be
    // reading a replaced table.
    const Table* published = next.get();
    s_retired.push_back(std::move(next));
    s_table.store(published, std::memory_order_release);
    s_first_added.store(first, std::memory_order_release);

    Logger::info("SaveXML: {} registered '{}' = {}", ext_id, full, number);
    if (out_name) *out_name = published->names.back().c_str();
    return number;
}

const char* SaveXml::game_name_with_separator(const void* ns) {
    if (!ns) return nullptr;
    const SaveXmlHandle table(ns);
    for (size_t i = 0; i < table.count(); ++i) {
        const char* name = table.name(i);
        if (name && carries_separator(name)) return name;
    }
    return nullptr;
}

bool SaveXml::separator_free() {
    std::call_once(s_separator_once, [] {
        const void* ns = s_namespace.load(std::memory_order_acquire);
        if (!ns) {
            Logger::warn("SaveXML: the game's names could not be read; no name is registered this session");
            return;
        }
        if (const char* dotted = game_name_with_separator(ns)) {
            Logger::warn("SaveXML: the game's name '{}' contains the separator '{}', so extension names could not be "
                         "told from the game's; no name is registered this session", dotted, kSeparator);
            return;
        }
        s_separator_free = true;
    });
    return s_separator_free;
}

int32_t SaveXml::game_number(const void* ns, const char* name) {
    if (!ns || !name || !*name) return 0;

    const SaveXmlHandle table(ns);
    for (size_t i = 0; i < table.count(); ++i) {
        const char* entry_name = table.name(i);
        if (entry_name && std::strcmp(entry_name, name) == 0) return table.number(i);
    }
    return 0;
}

void SaveXml::begin_load() {
    std::lock_guard<std::mutex> lock(s_miss_mutex);
    s_missed.clear();
}

const char* SaveXml::name_of(int32_t number) {
    if (number <= 0 || !attached()) return nullptr;
    const char* name = format_xml_name(&number);
    return name && *name ? name : nullptr;
}

const char* SaveXml::format_xml_name(const int32_t* id) {
    if (id) {
        const int32_t first = s_first_added.load(std::memory_order_acquire);
        if (first != 0 && *id >= first) {
            const Table* table = s_table.load(std::memory_order_acquire);
            if (table) {
                const size_t index = static_cast<size_t>(*id - first);
                if (index < table->names.size()) return table->names[index].c_str();
            }
        }
    }
    return s_format_original.load()(id);
}

int32_t SaveXml::lookup_name(const char* name, const std::string* context) {
    // No game name carries the separator, so a name that does is an extension's,
    // whether or not any extension registered a name this session.
    if (name && carries_separator(name)) {
        // The logging behind these can run out of memory, and no exception may
        // reach the game.
        try {
            if (separator_free()) return added_number(name);
        } catch (...) {
            return 0;
        }
    }
    return s_lookup_original.load()(name, context);
}

int32_t SaveXml::added_number(const char* name) {
    if (const Table* table = s_table.load(std::memory_order_acquire)) {
        const auto added = table->numbers.find(name);
        if (added != table->numbers.end()) return added->second;
    }

    {
        std::lock_guard<std::mutex> lock(s_miss_mutex);
        if (s_missed.find(std::string_view(name)) != s_missed.end()) return 0;
        s_missed.emplace(name);
    }

    const char* separator = std::strchr(name, kSeparator);
    const std::string missing(name, static_cast<size_t>(separator - name));
    Logger::info("SaveXML: save contains data from '{}' (not loaded): '{}' skipped, it is dropped on the next save",
                 missing, name);
    return 0;
}

} // namespace x4n
