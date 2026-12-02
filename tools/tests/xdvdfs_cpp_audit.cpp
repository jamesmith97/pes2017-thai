#include "disc.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {
constexpr uint32_t kSectorSize = 2048;
constexpr uint32_t kImageSectors = 64;
constexpr char kMagic[] = "MICROSOFT*XBOX*MEDIA";

std::string Lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

bool EndsWith(const std::string& value, const std::string& suffix) {
    return value.size() >= suffix.size() &&
           value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

void Put16(std::vector<uint8_t>& out, size_t offset, uint16_t value) {
    out.at(offset) = static_cast<uint8_t>(value);
    out.at(offset + 1) = static_cast<uint8_t>(value >> 8);
}

void Put32(std::vector<uint8_t>& out, size_t offset, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i)
        out.at(offset + i) = static_cast<uint8_t>(value >> (i * 8));
}

void PutEntry(std::vector<uint8_t>& table, size_t offset, uint16_t left, uint16_t right,
              uint32_t sector, uint32_t size, uint8_t attributes, const std::string& name) {
    Put16(table, offset, left);
    Put16(table, offset + 2, right);
    Put32(table, offset + 4, sector);
    Put32(table, offset + 8, size);
    table.at(offset + 12) = attributes;
    table.at(offset + 13) = static_cast<uint8_t>(name.size());
    std::copy(name.begin(), name.end(), table.begin() + static_cast<std::ptrdiff_t>(offset + 14));
}

bool MakeImage(const std::filesystem::path& path, uint32_t rootSector = 40,
               uint32_t rootSize = kSectorSize, uint16_t left = 16, uint16_t right = 32,
               uint8_t rootAttributes = 0x80, uint32_t rootFileSector = 48) {
    std::vector<uint8_t> image(static_cast<size_t>(kImageSectors) * kSectorSize, 0);
    const size_t descriptor = 32u * kSectorSize;
    std::copy(kMagic, kMagic + 20, image.begin() + static_cast<std::ptrdiff_t>(descriptor));
    std::copy(kMagic, kMagic + 20, image.begin() + static_cast<std::ptrdiff_t>(descriptor + 0x7EC));
    Put32(image, descriptor + 0x14, rootSector);
    Put32(image, descriptor + 0x18, rootSize);

    if (rootSize > 0) {
        std::vector<uint8_t> table(rootSize, 0xFF);
        PutEntry(table, 0, left, right, rootFileSector, 5, rootAttributes, "ROOT.BIN");
        PutEntry(table, 64, 0, 0xFFFF, 49, 6, 0x80, "CHILD.BIN");
        PutEntry(table, 128, 0xFFFF, 0, 50, kSectorSize, 0x10, "EMPTY");
        const size_t rootOffset = static_cast<size_t>(rootSector) * kSectorSize;
        if (rootOffset > image.size() || table.size() > image.size() - rootOffset) return false;
        std::copy(table.begin(), table.end(), image.begin() + static_cast<std::ptrdiff_t>(rootOffset));
    }

    const char rootData[] = "ROOT!";
    const char childData[] = "CHILD!";
    std::copy(rootData, rootData + 5, image.begin() + 48u * kSectorSize);
    std::copy(childData, childData + 6, image.begin() + 49u * kSectorSize);
    // Sector 50 is an allocated empty directory table (all 0xFF).
    std::fill(image.begin() + 50u * kSectorSize,
              image.begin() + 51u * kSectorSize, 0xFF);

    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(image.data()),
              static_cast<std::streamsize>(image.size()));
    return static_cast<bool>(out);
}

bool Check(bool condition, const std::string& message) {
    if (condition) return true;
    std::cerr << "FAIL: " << message << '\n';
    return false;
}

bool ExpectOpenError(const std::filesystem::path& path, const std::string& expected) {
    std::string error;
    auto source = install::Source::Open(path, error);
    return Check(!source && error.find(expected) != std::string::npos,
                 "expected error containing '" + expected + "', got '" + error + "'");
}

bool SelfTest() {
    const auto id = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto folder = std::filesystem::temp_directory_path() /
                        ("pes17-xdvdfs-cpp-" + std::to_string(id));
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (ec) return Check(false, "could not create temporary test directory");

    bool ok = true;
    const auto multi = folder / "multi.iso";
    ok &= Check(MakeImage(multi), "could not create multi-entry test image");
    if (ok) {
        std::string error;
        auto source = install::Source::Open(multi, error);
        ok &= Check(source != nullptr, "multi-entry image should open: " + error);
        if (source) {
            ok &= Check(source->Files().size() == 2,
                        "left/right B-tree children and empty subdirectory should yield 2 files");
            const auto* root = source->Find("root.bin");
            const auto* child = source->Find("CHILD.BIN");
            ok &= Check(root && child, "case-insensitive file lookup should find both test files");
            if (root) {
                std::array<char, 5> bytes{};
                ok &= Check(source->Read(*root, 0, bytes.data(), bytes.size()) &&
                            std::string(bytes.data(), bytes.size()) == "ROOT!",
                            "root file bytes should be readable");
            }
        }
    }

    const auto nulls = folder / "nulls.iso";
    ok &= Check(MakeImage(nulls, 40, kSectorSize, 0, 0xFFFF),
                "could not create null-pointer test image");
    if (ok) {
        std::string error;
        auto source = install::Source::Open(nulls, error);
        ok &= Check(source && source->Files().size() == 1,
                    "zero and 0xFFFF child pointers must both mean null: " + error);
    }

    const auto duplicate = folder / "duplicate.iso";
    ok &= Check(MakeImage(duplicate, 40, kSectorSize, 16, 16),
                "could not create duplicate-pointer test image");
    if (ok) ok &= ExpectOpenError(duplicate, "cyclic or duplicate B-tree entry");

    const auto outOfRange = folder / "out-of-range.iso";
    ok &= Check(MakeImage(outOfRange, 40, kSectorSize, 600, 0),
                "could not create out-of-range-pointer test image");
    if (ok) ok &= ExpectOpenError(outOfRange, "out-of-range B-tree pointer");

    const auto directoryCycle = folder / "directory-cycle.iso";
    ok &= Check(MakeImage(directoryCycle, 40, kSectorSize, 0, 0xFFFF, 0x10, 40),
                "could not create directory-cycle test image");
    if (ok) ok &= ExpectOpenError(directoryCycle, "directory cycle or duplicate directory sector");

    const auto empty = folder / "empty.iso";
    ok &= Check(MakeImage(empty, 0, 0), "could not create empty-root test image");
    if (ok) ok &= ExpectOpenError(empty, "the disc image has no files");

    const auto mismatched = folder / "mismatched-root.iso";
    ok &= Check(MakeImage(mismatched, 0, kSectorSize),
                "could not create mismatched-root test image");
    if (ok) ok &= ExpectOpenError(mismatched, "invalid root directory metadata");

    std::filesystem::remove_all(folder, ec);
    if (ok) std::cout << "XDVDFS_CPP_SELF_TESTS_OK\n";
    return ok;
}

bool AuditImage(const std::filesystem::path& path) {
    std::string error;
    auto source = install::Source::Open(path, error);
    if (!source) {
        std::cerr << "XDVDFS C++ audit failed: " << error << '\n';
        return false;
    }

    const auto* xex = source->Find("default.xex");
    if (!xex || xex->size < 1'000'000) {
        std::cerr << "XDVDFS C++ audit failed: default.xex is missing or unexpectedly small\n";
        return false;
    }
    std::array<char, 4> xexMagic{};
    if (!source->Read(*xex, 0, xexMagic.data(), xexMagic.size()) ||
        std::memcmp(xexMagic.data(), "XEX2", 4) != 0) {
        std::cerr << "XDVDFS C++ audit failed: default.xex does not contain an XEX2 signature\n";
        return false;
    }

    size_t cpkCount = 0;
    for (const auto& file : source->Files()) {
        const std::string name = Lower(file.name);
        if (!EndsWith(name, ".cpk")) continue;
        ++cpkCount;
        if (file.size < 4) {
            std::cerr << "XDVDFS C++ audit failed: " << file.name << " is shorter than a CPK signature\n";
            return false;
        }
        std::array<char, 4> signature{};
        if (!source->Read(file, 0, signature.data(), signature.size()) ||
            std::memcmp(signature.data(), "CPK ", 4) != 0) {
            std::cerr << "XDVDFS C++ audit failed: invalid CPK signature in " << file.name << '\n';
            return false;
        }
    }
    if (cpkCount != 31) {
        std::cerr << "XDVDFS C++ audit failed: expected 31 CPK archives; found "
                  << cpkCount << '\n';
        return false;
    }

    size_t nxeartCount = 0;
    for (const auto& file : source->Files()) {
        const std::string name = Lower(file.name);
        if (name == "nxeart" || EndsWith(name, "/nxeart")) {
            ++nxeartCount;
            if (file.size == 0) {
                std::cerr << "XDVDFS C++ audit failed: NXEART is empty\n";
                return false;
            }
        }
    }
    if (nxeartCount != 1) {
        std::cerr << "XDVDFS C++ audit failed: expected one non-empty NXEART; found "
                  << nxeartCount << '\n';
        return false;
    }

    std::cout << "XDVDFS_CPP_VALID\n"
              << "Entries: " << source->Files().size() << " files\n"
              << "default.xex: " << xex->size << " bytes, XEX2 signature OK\n"
              << "CPK: " << cpkCount << "/31 signatures OK\n"
              << "NXEART: " << nxeartCount << "/1 non-empty\n";
    return true;
}
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--self-test")
        return SelfTest() ? 0 : 2;
    if (argc == 2)
        return AuditImage(install::FromUtf8(argv[1])) ? 0 : 2;
    std::cerr << "usage: xdvdfs_cpp_audit <game.iso>|--self-test\n";
    return 2;
}
