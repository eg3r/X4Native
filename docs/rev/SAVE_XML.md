# X4 Save XML Names

> **Binary:** X4.exe v9.00 build 900-611726 | **Date:** 2026-11-03
>
> All addresses are absolute (imagebase `0x140000000`). Subtract imagebase to get RVA.
>
> Behind `sdk/x4n_savexml.h` and the core's SaveXML name hooks (`src/core/save_xml.*`).

---

## 1. Summary

A save's element and attribute names are numbers from one fixed table in the game. X4Native adds names to that table at runtime (`sdk/x4n_savexml.h`), so an extension can write its own elements into a save and read them back. The extension builds its nodes through the game's own calls, and a save written this way still loads without the extension.

---

## 2. The SaveXML name table

A save is an XML document, but in memory the game holds it as nodes that carry no names: every element and attribute is a number. The numbers come from one fixed table, the **SaveXML lookup namespace**, built at startup and reached through the pointer slot `0x146CF15D8` (`X4_RVA_SAVEXML_NAMESPACE`).

| Field | Offset | Content |
|-------|--------|---------|
| entries | `+0xFB10` | 24-byte entries inline, sorted by id (`X4_SAVEXML_OFFSET_ENTRIES`) |
| entry count | `+0x17880` | `size_t` (`X4_SAVEXML_OFFSET_ENTRY_COUNT`) |
| entry name | entry `+0x00` | `const char*` |
| entry id | entry `+0x10` | `int32` |
| empty name | `+0x17890` | the `std::string` a failed id lookup returns |

Build 900-611726 holds 1337 names. A game reader of the in-memory nodes compares these numbers against constants and skips any it does not know.

---

## 3. The two lookups

Both are the SaveXML instantiation of the game's `LookupKeyName` template. Every lookup namespace has its own copy of each, sharing the error strings (74 copies of `FormatXMLName` in build 900-611726). These two load the SaveXML namespace from its slot themselves and take no namespace argument, so every call they receive is a SaveXML lookup.

| Function | Address | Declaration | Used |
|----------|---------|-------------|------|
| `LookupKeyName_FormatXMLName` | `0x140122550` | `const char*(const int32_t* id)` | number to name, as a save is written |
| `LookupKeyName_LookupName` | `0x140123690` | `int32_t(const char* name, const std::string* context)` | name to number, as a save file is parsed; `context` is the source the error line names |

- **FormatXMLName** binary-searches the entries by id. An unknown id logs `LookupKeyName::FormatXMLName(): The lookup ID %lld does not exist in '%s'` and returns the empty name.
- **LookupName** returns 0 at once when the slot is null. Otherwise it calls the namespace's name lookup (`0x140123C20`), which logs nothing; on a 0 result it calls the error logger (`0x1400E6D00`), which logs `LookupKeyName::LookupName(): The key name "%s" is not recognized in lookup %s.%s%s`, and returns 0.

A node whose name has no number cannot be written under that name, and a name in a save file with no number is read as 0: the game logs the line above and skips the node.

---

## 4. Names added at runtime

`x4n::savexml::register_tag` gives an extension's local name a number both lookups answer, held by the `x4n::savexml::SaveXmlTag` it returns.

```cpp
if (const auto tag = x4n::savexml::register_tag("my_element")) { /* build nodes with tag->number() */ }
```

- **The core stores every name under the caller's extension id**, as `<extension id>.<local name>`. The caller is the `X4NativeAPI*` the extension was initialised with; its id is the `content.xml` id. An extension registers its local names and never writes or parses the separator.
- **Registering always adds a prefixed name.** No registration returns a game number: `blacklist` registered by `my_mod` is stored as `my_mod.blacklist` and gets a number of its own.
- **A game name is read, not registered.** `x4n::savexml::game_number("blacklist")` answers the game's own number and registers nothing. It reads the game's table only, and answers 0 for an unknown name or an empty name.
- **Never hard-code a game number.** A number such as `0x67` (`<blacklist>`) is a position in the game's table, and the table grows between builds: from 1334 to 1338 names within v9.00. Look the number up with `game_number` at load.
- **One table for every extension**, in the core. A name registered again by the same extension keeps its number; the same local name from two extensions gets two names and two numbers.
- **A new name gets the next number above the game's highest.** Numbers are given out first come first served for the life of the core; they never reach the file, which holds names, so they may differ between sessions.
- **The core hooks both lookups** with MinHook and answers an added name or number before the game's. Every name without the separator, and every number below the first added, goes to the game unchanged, without a lock or an allocation.
- **No game name may carry the separator.** The core checks every name in the game's table for it once: at the first registration, or when a save first holds a name with it. If one carries it, the core logs that name and registers nothing for the session, and both lookups go to the game alone, so no game data is taken for an extension's.
- **An id or local name that is not a valid XML name is refused**, and so is one carrying the separator; the call returns 0 and the log names the id and the reason.
- **Registration fails, returning no tag,** when the two hooks are not both installed: a missing RVA, or the build-mismatch safe mode. The core then logs it. Once the world is up, and only if an extension tried to register a name, it shows the player a notice naming those extensions and the cause: a game version X4Native does not support yet, or hooks that failed to install. The texts are on page 70001 of `t/0001-L044.xml`.
- **Treat missing data as a first run.** A save may carry none of an extension's data: it was made before the extension was installed, while the extension was removed, or in a session without the hooks, whose next save drops what the loaded save carried. An extension that finds nothing starts as it would in a new game.
- **Register at `x4native_init`.** A save's names are resolved while its file is parsed, before any list, station or other object is read from the nodes; a name registered later is not recognized in that save. Extensions are initialised again on every save load, before the world loads (`docs/ARCHITECTURE.md`, "Save-Load Lifecycle"), and the table lives for the life of the core, so a name registered once is known to every later save.
- **Each registration is logged with its owner**, and a load that holds data from an extension that is not loaded logs it once per name per load, also when no loaded extension registers a name:

```text
SaveXML: my_mod registered 'my_mod.state' = 1338
SaveXML: save contains data from 'my_mod' (not loaded): 'my_mod.state' skipped, it is dropped on the next save
```

The calls are `X4NativeAPI::savexml_register` and `X4NativeAPI::savexml_lookup`, taken from `_reserved` without an API version change.

---

## 5. Building and reading a node

An extension builds and reads nodes through `x4n::savexml`, and the core builds them the way the game's own writers do. A node from `create_node` is the extension's until it is appended to one of the game's nodes, and the game's from then on: the game frees it with the rest of the save. A node that is never appended, for example after an error on the way, is freed with `destroy_node`, the way the game frees a child: `XmlNode_Destroy` (`0x1400CB450`), which destroys its text, its attributes and its children, then `GameFree` (`0x1414B7100`). An appended node is never passed to `destroy_node`. The node layout is MSVC's layout of a small vector and a `std::string`, so it stays inside the core (`src/core/save_xml_layout.h`) and is not part of the SDK.

| Call | Does |
|------|------|
| `create_node(element)` | a new element node; null for a number without a name |
| `set_attribute(node, attribute, value)` | sets or replaces an attribute; refuses a number without a name and a value the save could not load back |
| `append_child(parent, child)` | appends a child, which the game owns from then on |
| `destroy_node(node)` | frees a node that was never appended, with everything under it |
| `get_attribute(node, attribute)` | the attribute's value, or null; valid until an attribute of the node is set or the node is freed |
| `element(node)` | the element number; 0 for a text node |
| `children(node)` | the children, in order |

**Every element and attribute needs a number with a name.** The game's writer refuses an empty name, and the whole save then fails with `Saving failed for '...'`, on every save. The usual cause is the 0 that `game_number` answers for a name the game no longer has. `create_node` and `set_attribute` refuse such a number and log it.

**An element with all its attributes takes at most 8,000,000 bytes in the save file.** The game's save reader is created without libxml2's huge-document option, so a start tag over 10,000,000 bytes stops the whole save from loading; the cap leaves a margin under it. What counts is the size as written, for all attributes of the element together, not counting its children:

| Character | In the file | Bytes |
|-----------|-------------|-------|
| tab, line feed, carriage return | `[\011]`, `[\012]`, `[\015]`, the game's own escape, undone on load | 6 |
| `"` | `&quot;` | 6 |
| `&` | `&amp;` | 5 |
| `<`, `>` | `&lt;`, `&gt;` | 4 |
| `[` | itself; a literal `[\0` gains one character, so each is counted as two | 2 |
| any other | itself, in UTF-8 | 1 per byte |

Each name is counted as 64 bytes.

**A value is XML text.** libxml2 refuses invalid UTF-8 and every character XML 1.0 does not allow, which leaves tab, line feed, carriage return, U+0020 to U+D7FF, U+E000 to U+FFFD and U+10000 to U+10FFFF. `set_attribute` refuses a value that breaks either rule; the attribute keeps the value it had, so nothing it stores can stop a save from loading. Each refusal is logged once per session for an extension and attribute. The extension splits larger data across child elements, never across attributes of one element, and encodes binary data first.

```cpp
void* rules = x4n::savexml::create_node(rules_tag->number());
x4n::savexml::set_attribute(rules, enabled_tag->number(), "1");
x4n::savexml::append_child(list_node, rules);
```

A game writer that receives a node, such as the list writer `BlacklistData_Export` (`0x1403725E0`) with each `<blacklist>`, is where an extension hooks to add its own child; the list writer writes a flag attribute such as `whitelist` as `"1"`, and only when it is on, and a faction set as the faction ids joined by a space.

### The layout the core builds

| Field | Offset | Content |
|-------|--------|---------|
| flags | `+0x00` | `uint8`, `3` for an element; `8` marks a text node |
| element | `+0x0C` | `int32`, the element's number |
| attributes | `+0x18` | small vector of 0x28-byte entries `{int32 id; std::string value at +8}`: 4 inline, capacity `+0xB8`, count `+0xC0` |
| children | `+0xC8` | small vector of node pointers: 4 inline, capacity `+0xE8`, count `+0xF0` |

- **Allocated** as 0xF8 bytes through `GameAlloc` with alignment 0x10.
- **Constructed** as the list writer's inlined constructor does: `+0x02` (`uint16`) and `+0x04` (`int32`) set to -1, `+0x08` and `+0x10` zeroed, both vectors' capacity 4 and count 0, flags 3, then the element number at `+0x0C`. The constructor zeroes `+0x08` with one 8-byte store that also clears `+0x0C`, so the element number is written after it.
- **Attributes** are set with `XmlNode_SetAttribute(node, id, value)` (`0x140123700`), **children** appended with `XmlNodeVector_PushBack(parent + 0xC8, &child)` (`0x1400CB8C0`).

---

## 6. Why the core owns the name table

An extension that writes into a save is native code with full process access, as every X4Native extension is (`docs/SDK_CONTRACT.md`, "Malicious extensions"). Any extension that hooks or injects can already crash the game or corrupt a save, and what it builds is its own responsibility, as each detour it installs is. The SDK does not guard an extension's nodes for the same reason it does not guard its hooks: an extension that wants save data writes it either way, and a capability the SDK withholds is reimplemented by every extension that needs it.

What no extension can do safely alone is number its names, because the numbers are shared by every extension in the process:

- **Without the core,** each extension hooks both lookups itself, and the detours chain. Each picks numbers above the game's highest on its own, so two extensions take the same number for different names. Both extensions' nodes are then written under one name and read back as one number, and each extension reads the other's data as its own. The game skips nothing, because every node carries a valid number: the corruption crosses extensions and nothing reports it.
- **With the core,** there is one table and one pair of hooks. A name is stored under the caller's id, so the same local name from two extensions is two names with two numbers. A name the game adds in a later build cannot collide with an added one either, because every added name carries the separator and no game name does. The hooks are installed both or neither, and the originals are attached before either hook is enabled.

The core takes the shared, collision-prone part and does it once; each extension keeps what is its own, the nodes it builds. The detours cost the game one atomic load per number and one `strchr` per name: a game name, or a game number below the first added, is answered by the game without a table read, a lock or an allocation. Measured for 51 million names, about as many as a large late-game save holds, that is at most about 0.1 s per save and 0.3 s per load.

| Owner | Guarantees |
|-------|------------|
| Core (`x4n::savexml`) | A registered name is stored under its extension's id, both lookups answer it, and every game name and game number reaches the game unchanged |
| Extension | The nodes it builds are well-formed, are written beside the game's, and can be skipped on load |

---

## 7. Why an addition does not break a save

`docs/SDK_CONTRACT.md` allows native code to add save data only through `x4n::savexml`, beside the game's own, never changing or removing what the game wrote; the Lua/MD bridge and the stash stay for the other cases. `docs/EXTENSION_GUIDE.md` describes `save="1"` for an extension that adds persistent data. What the rule protects is a save the game can always load, and an addition made through `x4n::savexml` keeps to it:

- **It is additive.** An extension adds its own elements or attributes beside the game's; it changes and removes nothing the game wrote.
- **Nothing in the game reads the added nodes, so they block nothing.** The game's readers match the ids they know and skip every other node, whatever its contents.
- **The game rebuilds what it saves.** Every writer writes from the game's own objects on each save, so a save made without the extension drops what the extension added and nothing else. Shown in game for build 900-611726: an element the game does not know, added under `<universe>` and at the top level of a save, is gone from the next save, and a save written with an extension's element loads cleanly without the extension and drops it on the next save.
- **The numbers never reach the file.** The file holds names; numbers are assigned again in each session.

**The worst case: a player removes the extension.** Neither the game nor the save breaks. A save made with the extension holds a little extra data. The next load logs one line per added name, naming the missing extension, and skips its elements, and the next save no longer carries them.
