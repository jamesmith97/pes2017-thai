#pragma once
// Patches dropped in after the app is built: the phone's Files app (or a PC)
// copies them into one inbox folder, and the next start files them where the
// runtime reads them.
//
//   an Xbox 360 content package     (CON, LIVE or PIRS: an edit/option-file
//                                    save, or a data pack) is unpacked into
//                                    saves/<its name>/, with the .xcontent
//                                    record the game lists saves by
//   any other file                  goes into game/mods/, where it is read in
//                                    place of the disc file of the same name
//                                    (kernel/files.cpp; .cpk archives, mostly)
//   a folder                        is merged into game/mods/ as it is, for a
//                                    patch laid out like the disc
//
// What was taken is moved to <inbox>/done/, and <inbox>/imported.txt says what
// happened to each item. A save that is replaced is kept as <name>.bak.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace install
{
    struct PatchFolders
    {
        std::filesystem::path inbox;    // e.g. Documents/patches
        std::filesystem::path mods;     // e.g. Documents/game/mods
        std::filesystem::path saves;    // e.g. Documents/saves
    };

    // Files everything in the inbox. Returns how many items were imported;
    // `report` is what was written to imported.txt.
    int ImportPatches(const PatchFolders& folders, std::string& report);

    // Repairs an already-installed mod tree: any file that is actually an Xbox
    // content package (CON/LIVE/PIRS) copied in raw -- e.g. a patch whose .cpk
    // archives and DpFileList.bin ship inside CON containers -- is unpacked in
    // place and the raw container removed, so the game reads the files inside it.
    // Returns how many packages were unpacked. Safe to call every launch; it does
    // nothing once the tree holds no stray packages (unpacked files are real CPKs).
    //
    // Unpacking reads a whole container into memory, so this must run OFF the
    // launch/main thread (a few hundred MB per archive). `progress`, if set, is
    // called before each unpack with (doneSoFar, total, name) for a UI notice.
    using RepairProgress = std::function<void(int done, int total, const std::string& name)>;
    int RepairModPackages(const std::filesystem::path& mods,
                          const std::filesystem::path& saves, std::string& report,
                          const RepairProgress& progress = {});

    // An Xbox 360 content package of any kind (CON, LIVE, PIRS), read into its
    // files by path ("folder/file" for nested ones). Exposed for tests.
    struct ContentPackage
    {
        std::string magic;                  // "CON ", "LIVE" or "PIRS"
        uint32_t contentType = 0;           // 1 a saved game, 2 marketplace content, ...
        uint32_t titleId = 0;
        std::u16string displayName;
        std::map<std::string, std::vector<uint8_t>> files;
    };
    bool ReadContentPackage(const std::vector<uint8_t>& bytes, ContentPackage& out, std::string& error);
}
