#include "disc.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <unordered_set>

namespace fs = std::filesystem;
using install::Utf8;
using install::FromUtf8;

namespace
{
    constexpr uint64_t kSector = 2048;
    constexpr char kMagic[] = "MICROSOFT*XBOX*MEDIA";

    // XDVDFS. The volume descriptor is in sector 32 of the game partition,
    // which starts at one of a few offsets depending on how the disc was dumped
    // (a full dump carries the video partition first).
    class FileAccess final : public install::RandomAccess
    {
    public:
        bool Open(const fs::path& path, std::string& error)
        {
            file_.open(path, std::ios::binary);
            if (!file_) { error = "cannot open " + Utf8(path); return false; }
            file_.seekg(0, std::ios::end);
            const auto endPos = file_.tellg();
            if (endPos <= 0) { error = "empty disc image"; return false; }
            size_ = uint64_t(endPos);
            file_.seekg(0, std::ios::beg);
            return true;
        }
        uint64_t Size() const override { return size_; }
        bool ReadAt(uint64_t at, void* out, size_t size) override
        {
            if (at > size_ || size > size_ - at) return false;
            file_.clear();
            file_.seekg(std::streamoff(at));
            file_.read(static_cast<char*>(out), std::streamsize(size));
            return size_t(file_.gcount()) == size;
        }

    private:
        std::ifstream file_;
        uint64_t size_ = 0;
    };

    install::RemoteOpener g_remoteOpener = nullptr;

    class Image final : public install::Source
    {
    public:
        bool Open(std::unique_ptr<install::RandomAccess> bytes, std::string& error)
        {
            bytes_ = std::move(bytes);
            imageSize_ = bytes_->Size();
            if (imageSize_ == 0) { error = "empty disc image"; return false; }

            bool foundVolume = false;
            for (uint64_t base : { 0x0ull, 0xFD90000ull, 0x2080000ull, 0x18300000ull, 0x18310000ull })
            {
                char magic[20];
                if (ReadAt(base + 32 * kSector, magic, 20) && std::memcmp(magic, kMagic, 20) == 0)
                {
                    base_ = base;
                    foundVolume = true;
                    break;
                }
            }
            if (!foundVolume) { error = "not an Xbox 360 disc image"; return false; }

            uint8_t volume[kSector];
            if (!ReadAt(base_ + 32 * kSector, volume, kSector)) { error = "the disc image is cut short"; return false; }
            // Match the complete descriptor validation used by tools/xdvdfs.py:
            // the XDVDFS magic is mirrored in the final 20 bytes of the sector.
            if (std::memcmp(volume + 0x7EC, kMagic, 20) != 0)
            {
                error = "the Xbox 360 volume descriptor is incomplete or corrupt";
                return false;
            }
            std::copy(volume, volume + kSector, volume_.begin());
            const uint32_t rootSector = Le32(volume + 0x14), rootSize = Le32(volume + 0x18);
            const uint64_t rootOffset = base_ + uint64_t(rootSector) * kSector;
            const bool emptyRoot = rootSector == 0 && rootSize == 0;
            // XDVDFS specifies (sector,size) = (0,0) for an empty root table.
            // Reject only mismatched zero metadata; a valid empty volume then
            // reaches the normal "no files" result instead of a corrupt-header error.
            if ((rootSector == 0) != (rootSize == 0) || rootSize > 32 * 1024 * 1024 ||
                (!emptyRoot && (rootOffset > imageSize_ || rootSize > imageSize_ - rootOffset)))
            {
                error = "the disc image has invalid root directory metadata";
                return false;
            }

            Walk();
            if (!walkError_.empty()) { error = walkError_; return false; }
            if (files_.empty()) { error = "the disc image has no files"; return false; }
            return true;
        }

        const std::vector<File>& Files() const override { return files_; }
        bool Remote() const override { return bytes_ && bytes_->Remote(); }

        bool Read(const File& file, uint64_t offset, void* out, size_t size) override
        {
            if (offset > file.size || size > file.size - offset) return false;
            if (file.offset > imageSize_ || file.size > imageSize_ - file.offset) return false;
            return ReadAt(file.offset + offset, out, size);
        }

    private:
        static uint32_t Le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
        static uint16_t Le16(const uint8_t* p) { return uint16_t(p[0] | uint16_t(p[1]) << 8); }

        bool ReadAt(uint64_t at, void* out, size_t size)
        {
            if (at > imageSize_ || size > imageSize_ - at) return false;
            return bytes_->ReadAt(at, out, size);
        }

        // XDVDFS directory entries form independent B-trees. Walk nested
        // directories while bounding recursion, visited sectors and all ranges.
        void WalkDirectory(uint32_t sector, uint32_t size, const std::string& prefix, unsigned depth)
        {
            constexpr unsigned kMaximumDirectoryDepth = 32;
            constexpr size_t kMaximumPathLength = 4096;
            constexpr uint32_t kMaximumDirectorySize = 32 * 1024 * 1024;
            if (size == 0) return; // Empty directories have no entries to walk.
            if (depth > kMaximumDirectoryDepth || size > kMaximumDirectorySize)
            {
                walkError_ = "the disc image contains invalid nested directory metadata";
                return;
            }
            if (!visitedDirectories_.insert(sector).second)
            {
                walkError_ = "the disc image contains a directory cycle or duplicate directory sector";
                return;
            }

            const uint64_t directoryOffset = base_ + uint64_t(sector) * kSector;
            if (directoryOffset > imageSize_ || size > imageSize_ - directoryOffset)
            {
                walkError_ = "a disc directory extends beyond the image";
                return;
            }
            std::vector<uint8_t> dir(size);
            if (!ReadAt(directoryOffset, dir.data(), dir.size()))
            {
                walkError_ = "a disc directory could not be read completely";
                return;
            }

            // XDVDFS represents an allocated-but-empty directory table with
            // an all-0xFF first entry. Do not parse the filler bytes as a
            // filename (0xFF length) or mistake its 0xFFFF child links for
            // real B-tree nodes.
            if (dir.size() >= 14 &&
                std::all_of(dir.begin(), dir.begin() + 14, [](uint8_t value) { return value == 0xFF; }))
                return;

            std::vector<uint32_t> pending{ 0 };
            std::unordered_set<uint32_t> seen;
            while (!pending.empty())
            {
                const uint32_t entryIndex = pending.back();
                pending.pop_back();
                // Child pointers are offsets in four-byte units. Validate before
                // multiplying so corrupt metadata cannot wrap and alias entry 0.
                if (entryIndex > (dir.size() >= 14 ? (dir.size() - 14) / 4 : 0))
                {
                    walkError_ = "a disc directory contains an out-of-range B-tree pointer";
                    return;
                }
                const size_t entryOffset = size_t(entryIndex) * 4;
                if (dir.size() - entryOffset < 14)
                {
                    walkError_ = "a disc directory contains a truncated entry header";
                    return;
                }
                if (!seen.insert(entryIndex).second)
                {
                    walkError_ = "a disc directory contains a cyclic or duplicate B-tree entry (directory sector=" +
                                std::to_string(sector) + ", entry index=" + std::to_string(entryIndex) +
                                ", byte offset=" + std::to_string(entryOffset) + ", directory=\'" + prefix + "\')";
                    return;
                }

                const uint8_t* e = dir.data() + entryOffset;
                const uint8_t attributes = e[12], length = e[13];
                if (size_t(length) > dir.size() - entryOffset - 14)
                {
                    walkError_ = "a disc directory entry name extends beyond its directory";
                    return;
                }
                const uint16_t left = Le16(e), right = Le16(e + 2);
                // XDVDFS uses both 0x0000 and 0xFFFF as null child
                // pointers. Entry index 0 is the root only; treating a null
                // child as index 0 revisits the root and falsely reports a cycle.
                if (left != 0 && left != 0xFFFF) pending.push_back(left);
                if (right != 0 && right != 0xFFFF) pending.push_back(right);

                std::string name(reinterpret_cast<const char*>(e + 14), length);
                if (name.empty() || name == "." || name == ".." ||
                    name.find('/') != std::string::npos || name.find('\\') != std::string::npos ||
                    name.find('\0') != std::string::npos)
                {
                    walkError_ = "a disc directory contains an invalid file name";
                    return;
                }

                const std::string fullName = prefix.empty() ? name : prefix + "/" + name;
                if (fullName.size() > kMaximumPathLength)
                {
                    walkError_ = "a disc path exceeds the supported maximum length";
                    return;
                }
                const uint32_t startSector = Le32(e + 4);
                const uint32_t entrySize = Le32(e + 8);
                if (attributes & 0x10)
                {
                    WalkDirectory(startSector, entrySize, fullName, depth + 1);
                    if (!walkError_.empty()) return;
                    continue;
                }
                const uint64_t fileOffset = base_ + uint64_t(startSector) * kSector;
                if (fileOffset > imageSize_ || entrySize > imageSize_ - fileOffset)
                {
                    walkError_ = "a disc file extends beyond the image";
                    return;
                }
                files_.push_back({ fullName, entrySize, fileOffset });
            }
        }

        void Walk()
        {
            visitedDirectories_.clear();
            walkError_.clear();
            WalkDirectory(Le32(volume_.data() + 0x14),
                          Le32(volume_.data() + 0x18), "", 0);
        }

        std::unique_ptr<install::RandomAccess> bytes_;
        uint64_t base_ = 0;
        uint64_t imageSize_ = 0;
        std::vector<File> files_;
        std::array<uint8_t, kSector> volume_{};
        std::unordered_set<uint32_t> visitedDirectories_;
        std::string walkError_;
    };

    // An extracted disc: recursively index regular files without following
    // symlinks, retaining each path relative to the selected disc root.
    class Folder final : public install::Source
    {
    public:
        bool Open(const fs::path& path, std::string& error)
        {
            root_ = path;
            std::error_code ec;
            fs::recursive_directory_iterator it(path, fs::directory_options::skip_permission_denied, ec), end;
            for (; !ec && it != end; it.increment(ec))
            {
                const auto status = it->symlink_status(ec);
                if (ec) break;
                if (fs::is_symlink(status))
                {
                    it.disable_recursion_pending();
                    continue;
                }
                if (!fs::is_regular_file(status)) continue;
                const auto relative = fs::relative(it->path(), root_, ec);
                if (ec) break;
                const auto utf8 = relative.generic_u8string();
                std::string name(utf8.begin(), utf8.end());
                const uint64_t size = it->file_size(ec);
                if (ec) break;
                files_.push_back({ std::move(name), size, 0 });
            }
            if (ec || files_.empty()) { error = "cannot read the folder " + Utf8(path); return false; }
            return true;
        }

        const std::vector<File>& Files() const override { return files_; }

        bool Read(const File& file, uint64_t offset, void* out, size_t size) override
        {
            if (offset > file.size || size > file.size - offset) return false;
            if (open_ != file.name)
            {
                stream_ = std::ifstream(root_ / install::FromUtf8(file.name), std::ios::binary);
                open_ = file.name;
            }
            if (!stream_) return false;
            stream_.clear();
            stream_.seekg(std::streamoff(offset));
            stream_.read(static_cast<char*>(out), std::streamsize(size));
            return size_t(stream_.gcount()) == size;
        }

    private:
        fs::path root_;
        std::vector<File> files_;
        std::ifstream stream_;
        std::string open_;
    };

    bool SameName(const std::string& a, const std::string& b)
    {
        return a.size() == b.size() &&
               std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
                   return std::tolower(x) == std::tolower(y);
               });
    }
}

const install::Source::File* install::Source::Find(const std::string& name) const
{
    for (const File& file : Files())
        if (SameName(file.name, name)) return &file;
    return nullptr;
}

bool install::Source::ReadAll(const File& file, std::vector<uint8_t>& out)
{
    out.resize(file.size);
    return Read(file, 0, out.data(), out.size());
}

void install::SetRemoteOpener(RemoteOpener opener) { g_remoteOpener = opener; }

std::unique_ptr<install::Source> install::Source::Open(const fs::path& path, std::string& error)
{
    const std::string name = Utf8(path);
    if (name.compare(0, 7, "remote:") == 0)
    {
        if (!g_remoteOpener) { error = "this build cannot install from the network"; return nullptr; }
        auto bytes = g_remoteOpener(name, error);
        if (!bytes) return nullptr;
        auto image = std::make_unique<Image>();
        if (!image->Open(std::move(bytes), error)) return nullptr;
        return image;
    }
    std::error_code ec;
    if (fs::is_directory(path, ec))
    {
        auto folder = std::make_unique<Folder>();
        if (!folder->Open(path, error)) return nullptr;
        return folder;
    }
    if (!fs::is_regular_file(path, ec)) { error = Utf8(path) + " is neither a disc image nor a folder"; return nullptr; }
    auto file = std::make_unique<FileAccess>();
    if (!file->Open(path, error)) return nullptr;
    auto image = std::make_unique<Image>();
    if (!image->Open(std::move(file), error)) return nullptr;
    return image;
}
