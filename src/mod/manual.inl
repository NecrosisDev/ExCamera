// Manual injection: dynamically appends an "ExCamera (First Person)" reference page
// to Exanima's native MANUAL tab in the main menu without modifying base game archives.
// Part of first_person.cpp (one translation unit): included in order.

#pragma pack(push, 1)
struct ManualRPKEntry {
    char name[16];
    uint32_t offset;
    uint32_t size;
    uint32_t flags;
    uint32_t order;
};
#pragma pack(pop)

using LoadRPKFromStreamFn = void (*)(uintptr_t, uintptr_t);
static LoadRPKFromStreamFn originalLoadRPKFromStream = nullptr;
static bool manualPageHooked = false;

// Formatted rich text for the in-game manual document viewer.
// Exanima's document viewer parses tags: [algn=2] (center), [algn=0] (left),
// [tcol=FFE399] (gold highlight), and input tags [inpt13].
static const char excameraManualPageText[] =
    "\r\n[algn=2][tcol=FFE399]FIRST PERSON (EXCAMERA)[/tcol]\r\n"
    "[algn=0]\r\n"
    "ExCamera adds a first-person view and a close third-person view to Exanima. The game's own camera stays one key away.\r\n\r\n"
    "The view rides your character's head. Movement, balance, reach and collisions are still the game's own.\r\n\r\n\r\n"
    "[algn=2][tcol=FFE399]CAMERA & VIEW CONTROLS[/tcol]\r\n"
    "[algn=0]\r\n"
    "- [tcol=FFE399]F6[/tcol]: Step through first person, third person and the game's camera. After a stop it turns ExCamera back on. With [tcol=FFE399]F6 cycle[/tcol] set to 1st/3rd only, a tap flips first and third person and holding F6 for half a second shows the game's camera.\r\n"
    "- [tcol=FFE399]Hold F7[/tcol]: Hold for one second to stop ExCamera and give the camera back to the game.\r\n"
    "- [tcol=FFE399]F8[/tcol]: Open the Settings window and free the pointer, in first or third person, or at the title screen. ExCamera is on the [tcol=FFE399]Mod Settings[/tcol] tab: pick a category, then a section. Press F8 again to close without saving.\r\n"
    "- [tcol=FFE399]F9 / F10 / F11[/tcol]: Narrow, widen or reset the field of view. In third person they change its own FOV if you gave it one.\r\n"
    "- [tcol=FFE399]Mouse Wheel[/tcol]: In third person, moves the camera closer or farther.\r\n"
    "- [tcol=FFE399]Cursor Look[/tcol]: Press the game's [tcol=FFE399]Cursor Look[/tcol] key to free the pointer while exploring; press it again to look around. Inventory, containers, shops and arena menus free the pointer by themselves. After an arena fight you can still look around and loot; press [tcol=FFE399]Cursor Look[/tcol] to click [tcol=FFE399]Next Fight[/tcol]. With the pointer shown, push it against an edge of the screen to turn your view.\r\n"
    "- [tcol=FFE399]Middle Mouse[/tcol]: Turn the view to where you are aiming.\r\n"
    "- [tcol=FFE399]Crouch[/tcol]: Press the game's duck key ([tcol=FFE399]X[/tcol] by default) outside combat. The Crouch row chooses Hold or Toggle.\r\n\r\n\r\n"
    "[algn=2][tcol=FFE399]COMBAT & AIMING[/tcol]\r\n"
    "[algn=0]\r\n"
    "Fighting works as it does in the game's own view:\r\n\r\n"
    "- Small mouse movements move your aim inside the oval; pushing toward its edge turns your view and body.\r\n"
    "- Flick the mouse left or right before you click to pick the side a swing starts from. Thrust with [inpt13].\r\n"
    "- [tcol=FFE399]Block[/tcol] is Automatic by default: the game blocks for you. Set it to [tcol=FFE399]Hold RMB[/tcol] and you raise your guard yourself by holding [tcol=FFE399]Right Mouse[/tcol].\r\n"
    "- [tcol=FFE399]Threat markers[/tcol]: Soft arcs point toward attackers who are off screen or near its edge.\r\n"
    "- Under Combat you can also switch the wind-up [tcol=FFE399]Arc[/tcol], [tcol=FFE399]Slicing[/tcol] and [tcol=FFE399]Deep stabs[/tcol]. [tcol=FFE399]Kick[/tcol], [tcol=FFE399]Jump[/tcol], [tcol=FFE399]Swap shoulder[/tcol], [tcol=FFE399]Slow motion[/tcol] and [tcol=FFE399]Flip swing side[/tcol] have no key until you pick one in Mod Settings.\r\n\r\n\r\n"
    "[algn=2][tcol=FFE399]WORLD INTERACTION & ITEM HANDLING[/tcol]\r\n"
    "[algn=0]\r\n"
    "Objects, doors and containers are handled where you look:\r\n\r\n"
    "- Click and drag loose items, weapons, doors and lids within reach, or carry items between the world and an open inventory or container window.\r\n"
    "- Roll the [tcol=FFE399]Mouse Wheel[/tcol] while holding an object or door to bring it closer or push it away. To throw an object, roll the wheel away from you and let go at once.\r\n"
    "- Hold [tcol=FFE399]Turn item[/tcol] ([tcol=FFE399]Right Mouse[/tcol] by default) while holding an item to turn it freely. The view stays still.\r\n\r\n\r\n"
    "[algn=2][tcol=FFE399]SIGHT, SHADERS & IMMERSION[/tcol]\r\n"
    "[algn=0]\r\n"
    "All of these are rows under Graphics and 1st view in [tcol=FFE399]Mod Settings[/tcol] ([tcol=FFE399]F8[/tcol]):\r\n\r\n"
    "- On by default: [tcol=FFE399]Wounds[/tcol], [tcol=FFE399]Smooth light[/tcol], [tcol=FFE399]Far rooms[/tcol], [tcol=FFE399]Grip animation[/tcol], and surface detail on held items and armour.\r\n"
    "- Off until you turn them on: [tcol=FFE399]Contact shadows[/tcol], [tcol=FFE399]Focus blur[/tcol], [tcol=FFE399]Anti-aliasing[/tcol] and [tcol=FFE399]Hurt and off-balance[/tcol].\r\n";

static bool tryAugmentManualRPK(uintptr_t rpk, uintptr_t stream) {
    if (!stream || !readable(stream, 16)) return false;
    const uint8_t* origData = *reinterpret_cast<const uint8_t**>(stream);
    const uint32_t origSize = *reinterpret_cast<const uint32_t*>(stream + 8);
    if (!origData || origSize < 392 || !readable(reinterpret_cast<uintptr_t>(origData), origSize)) return false;

    const uint32_t magic = *reinterpret_cast<const uint32_t*>(origData);
    const uint32_t tableSize = *reinterpret_cast<const uint32_t*>(origData + 4);
    // Exanima's manual RPK has magic 0xAFBF0C01, 12 entries (table size 384),
    // and entry 0 is "armour".
    if (magic != 0xAFBF0C01 || tableSize != 384 ||
        std::memcmp(origData + 8, "armour\0", 7) != 0) {
        return false;
    }

    const uint32_t newNumEntries = 13;
    const uint32_t newTableSize = newNumEntries * sizeof(ManualRPKEntry);
    const uint32_t origPayloadOffset = 8 + tableSize; // 392
    const uint32_t origPayloadSize = origSize - origPayloadOffset;
    const uint32_t textLen = static_cast<uint32_t>(sizeof(excameraManualPageText) - 1);

    const uint32_t newTotalSize = 8 + newTableSize + origPayloadSize + textLen;
    std::vector<uint8_t> augBuffer(newTotalSize);

    // Header
    *reinterpret_cast<uint32_t*>(&augBuffer[0]) = magic;
    *reinterpret_cast<uint32_t*>(&augBuffer[4]) = newTableSize;

    // Copy original 12 entries
    std::memcpy(&augBuffer[8], origData + 8, tableSize);

    // Entry 12: ExCamera manual page
    ManualRPKEntry entry12{};
    // "first person" is automatically converted to title-case "First Person"
    // by the game's menu item title constructor.
    strncpy_s(entry12.name, sizeof(entry12.name), "first person", _TRUNCATE);
    entry12.offset = origPayloadSize;
    entry12.size = textLen;
    entry12.flags = 0;
    entry12.order = 12; // Append after saving (which has order 11)
    std::memcpy(&augBuffer[8 + tableSize], &entry12, sizeof(entry12));

    // Copy original payload
    std::memcpy(&augBuffer[8 + newTableSize], origData + origPayloadOffset, origPayloadSize);

    // Append ExCamera manual page text
    std::memcpy(&augBuffer[8 + newTableSize + origPayloadSize], excameraManualPageText, textLen);

    // Synthesize stream descriptor for the game loader
    uintptr_t fakeStream[3] = {};
    fakeStream[0] = reinterpret_cast<uintptr_t>(augBuffer.data());
    fakeStream[1] = static_cast<uintptr_t>(augBuffer.size());
    fakeStream[2] = *reinterpret_cast<const uintptr_t*>(stream + 16);

    originalLoadRPKFromStream(rpk, reinterpret_cast<uintptr_t>(fakeStream));
    return true;
}

static void loadRPKFromStreamHook(uintptr_t rpk, uintptr_t stream) {
    bool handled = false;
    __try {
        handled = tryAugmentManualRPK(rpk, stream);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        handled = false;
    }
    if (!handled) {
        originalLoadRPKFromStream(rpk, stream);
    }
}

static void createManualPageHook() {
    if (!layout.optionalGroupAvailable("manual")) return;
    const uintptr_t target = optionalGameAt(fp::sig::loadRpkStream);
    // Verify standard prologue: push rbp; mov rbp, rsp; lea rsp, [rsp - 0x50]
    static const uint8_t sig[] = { 0x55, 0x48, 0x89, 0xE5, 0x48, 0x8D, 0x64, 0x24, 0xB0 };
    if (!target || !readable(target, sizeof(sig)) ||
        std::memcmp(reinterpret_cast<const void*>(target), sig, sizeof(sig)) != 0) {
        return;
    }
    manualPageHooked = MH_CreateHook(reinterpret_cast<void*>(target),
                                     reinterpret_cast<void*>(loadRPKFromStreamHook),
                                     reinterpret_cast<void**>(&originalLoadRPKFromStream)) == MH_OK;
}
