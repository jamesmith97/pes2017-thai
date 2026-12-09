#pragma once
// Where the installer reads the game from: an Xbox 360 disc image (XDVDFS, as
// tools/xdvdfs.py reads it) or a folder a disc was already extracted to.
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace install
{
    // Paths as UTF-8, which SDL and the log take, whatever the system's code page.
    inline std::string Utf8(const std::filesystem::path& path)
    {
        const auto text = path.u8string();
        return std::string(text.begin(), text.end());
    }
    inline std::filesystem::path FromUtf8(const std::string& text)
    {
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    }

    // Bytes the image reader can read anywhere in: a file, or (on iOS) a disc
    // image on a web server read in ranges, so a download installs as it goes
    // without the 8.7 GB image ever being stored.
    class RandomAccess
    {
    public:
        virtual ~RandomAccess() = default;
        virtual uint64_t Size() const = 0;
        virtual bool ReadAt(uint64_t at, void* out, size_t size) = 0;
        // Reading costs a download: the installer then trusts a finished file
        // of the right size instead of reading the source again to compare.
        virtual bool Remote() const { return false; }
    };

    // Opens a name that starts with "remote:" (see Source::Open). Set by the
    // platform that has a network reader; unset, such names do not open.
    using RemoteOpener = std::unique_ptr<RandomAccess> (*)(const std::string& name, std::string& error);
    void SetRemoteOpener(RemoteOpener opener);

    class Source
    {
    public:
        struct File
        {
            std::string name;       // UTF-8 path relative to the disc root, using "/" separators
            uint64_t size = 0;
            uint64_t offset = 0;    // in the image; unused for a folder
        };

        virtual ~Source() = default;
        // All regular files in the disc, recursively, with paths relative to its root.
        virtual const std::vector<File>& Files() const = 0;
        // Reads `size` bytes of `file` from `offset` into `out`.
        virtual bool Read(const File& file, uint64_t offset, void* out, size_t size) = 0;

        // True when reading means downloading (RandomAccess::Remote).
        virtual bool Remote() const { return false; }

        const File* Find(const std::string& name) const;
        bool ReadAll(const File& file, std::vector<uint8_t>& out);

        // An image file or a folder, or "remote:..." through the remote opener;
        // null with `error` set if it is none of these.
        static std::unique_ptr<Source> Open(const std::filesystem::path& path, std::string& error);
    };
}
