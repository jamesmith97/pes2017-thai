#include "disc.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <iostream>
#include <string>

namespace {
std::string Lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

bool EndsWith(const std::string& value, const std::string& suffix) {
    return value.size() >= suffix.size() &&
           value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool Fail(const std::string& message) {
    std::cerr << "XDVDFS C++ audit failed: " << message << '\n';
    return false;
}
}

int main(int argc, char** argv) {
    if (argc != 2) return Fail("usage: xdvdfs_cpp_audit <game.iso>") ? 0 : 2;

    std::string error;
    auto source = install::Source::Open(install::FromUtf8(argv[1]), error);
    if (!source) return Fail(error) ? 0 : 2;

    const auto* xex = source->Find("default.xex");
    if (!xex) return Fail("default.xex is missing") ? 0 : 2;
    if (xex->size < 1'000'000) return Fail("default.xex is unexpectedly small") ? 0 : 2;
    std::array<char, 4> xexMagic{};
    if (!source->Read(*xex, 0, xexMagic.data(), xexMagic.size()) ||
        std::memcmp(xexMagic.data(), "XEX2", 4) != 0)
        return Fail("default.xex does not contain an XEX2 signature") ? 0 : 2;

    size_t cpkCount = 0;
    for (const auto& file : source->Files()) {
        const std::string name = Lower(file.name);
        if (!EndsWith(name, ".cpk")) continue;
        ++cpkCount;
        if (file.size < 4) return Fail(file.name + " is shorter than a CPK signature") ? 0 : 2;
        std::array<char, 4> signature{};
        if (!source->Read(file, 0, signature.data(), signature.size()) ||
            std::memcmp(signature.data(), "CPK ", 4) != 0)
            return Fail(file.name + " does not start with a CPK signature") ? 0 : 2;
    }
    if (cpkCount != 31) return Fail("expected 31 CPK archives; found " + std::to_string(cpkCount)) ? 0 : 2;

    size_t nxeartCount = 0;
    for (const auto& file : source->Files()) {
        if (Lower(file.name) == "nxeart" || EndsWith(Lower(file.name), "/nxeart")) {
            ++nxeartCount;
            if (file.size == 0) return Fail("NXEART is empty") ? 0 : 2;
        }
    }
    if (nxeartCount != 1)
        return Fail("expected exactly one NXEART; found " + std::to_string(nxeartCount)) ? 0 : 2;

    std::cout << "XDVDFS_CPP_VALID\n"
              << "Entries: " << source->Files().size() << " files\n"
              << "default.xex: " << xex->size << " bytes, XEX2 signature OK\n"
              << "CPK: " << cpkCount << "/31 signatures OK\n"
              << "NXEART: " << nxeartCount << "/1 non-empty\n";
    return 0;
}
