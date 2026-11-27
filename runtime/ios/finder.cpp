// The situation finder (finder.h).
#if defined(PES17_ANDROID) && defined(PES17_IOS)
#include "finder.h"
#include "../android/android.h"
#include "../guest_memory.h"
#include "../log.h"

#include <sys/mman.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace
{
    constexpr uint32_t kBank = 512u << 20;
    // Only small values are kept: a whose-ball flag or a kind-of-play enum, not
    // a pointer or a float.
    constexpr uint8_t kSmall = 32;
    // At most this many candidates (12 bytes each).
    constexpr size_t kMostCandidates = 12u << 20;
    constexpr uint8_t kUnseen = 0xFF;

    struct Candidate
    {
        uint32_t offset;
        uint8_t value[ios::finder::kLabels];   // kUnseen: no mark of that label since it was found
    };

    struct Search
    {
        uint8_t* snapshot = nullptr;   // the bank at the first mark, until a second label arrives
        int snapshotLabel = -1;
        bool started = false;          // candidates are being narrowed
        std::vector<Candidate> candidates;
        int marks = 0;
        bool truncated = false;
    };

    std::mutex g_lock;
    Search g_search[ios::finder::kGroups];
    std::atomic<bool> g_busy{ false };

    const uint8_t* Bank() { return reinterpret_cast<const uint8_t*>(guest::Base()) + guest::kCachedBase; }

    void Report(ios::finder::Group group, const Search& s)
    {
        const char* name = group == ios::finder::kPossession ? "possession" : "situation";
        LOGI("finder: %s: %zu candidate byte(s) after %d mark(s)%s", name, s.candidates.size(), s.marks,
             s.truncated ? " (the first diff was cut short)" : "");
        if (!s.started || s.candidates.size() > 64) return;
        std::string text;
        for (const Candidate& c : s.candidates)
        {
            char line[160];
            int n = std::snprintf(line, sizeof line, "%s %08X:", name, guest::kCachedBase + c.offset);
            for (int l = 0; l < ios::finder::kLabels; l++)
                if (c.value[l] != kUnseen)
                    n += std::snprintf(line + n, sizeof line - n, " %s=%u", ios::finder::LabelName(group, l),
                                       unsigned(c.value[l]));
            LOGI("finder: %s", line);
            text += line;
            text += "\n";
        }
        if (FILE* f = std::fopen((android::GetPaths().external + "/finder.txt").c_str(), "a"))
        {
            std::fprintf(f, "--- %s, %d marks\n%s", name, s.marks, text.c_str());
            std::fclose(f);
        }
    }

    void Run(ios::finder::Group group, int label)
    {
        const uint8_t* bank = Bank();
        std::lock_guard<std::mutex> hold(g_lock);
        Search& s = g_search[group];
        s.marks++;
        if (!s.started && !s.snapshot)
        {
            void* copy = mmap(nullptr, kBank, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
            if (copy == MAP_FAILED)
            {
                LOGW("finder: no room for a copy of the bank; nothing marked");
                s.marks--;
                return;
            }
            s.snapshot = static_cast<uint8_t*>(copy);
            std::memcpy(s.snapshot, bank, kBank);
            s.snapshotLabel = label;
            LOGI("finder: %s: first mark (%s); now mark a different one", group == ios::finder::kPossession ? "possession" : "situation",
                 ios::finder::LabelName(group, label));
            return;
        }
        if (!s.started)
        {
            if (label == s.snapshotLabel)
            {
                // The same label again: take the newer copy.
                std::memcpy(s.snapshot, bank, kBank);
                return;
            }
            s.candidates.clear();
            for (uint32_t o = 0; o < kBank; o++)
            {
                const uint8_t was = s.snapshot[o], now = bank[o];
                if (was == now || was >= kSmall || now >= kSmall) continue;
                if (s.candidates.size() >= kMostCandidates) { s.truncated = true; break; }
                Candidate c;
                c.offset = o;
                std::memset(c.value, kUnseen, sizeof c.value);
                c.value[s.snapshotLabel] = was;
                c.value[label] = now;
                s.candidates.push_back(c);
            }
            munmap(s.snapshot, kBank);
            s.snapshot = nullptr;
            s.started = true;
            Report(group, s);
            return;
        }
        // Keep a byte only if it has one value for this label, and a value no
        // other label has.
        size_t kept = 0;
        for (const Candidate& c : s.candidates)
        {
            const uint8_t now = bank[c.offset];
            bool keep = true;
            if (c.value[label] != kUnseen) keep = c.value[label] == now;
            else
                for (int l = 0; l < ios::finder::kLabels && keep; l++)
                    if (l != label && c.value[l] == now) keep = false;
            if (!keep) continue;
            Candidate k = c;
            k.value[label] = now;
            s.candidates[kept++] = k;
        }
        s.candidates.resize(kept);
        Report(group, s);
    }
}

const char* ios::finder::LabelName(Group group, int label)
{
    static const char* const possession[] = { "mine", "theirs" };
    static const char* const situation[] = { "open", "corner", "freekick", "goalkick", "throwin", "penalty" };
    if (group == kPossession) return label >= 0 && label < 2 ? possession[label] : "?";
    return label >= 0 && label < 6 ? situation[label] : "?";
}

void ios::finder::Mark(Group group, int label)
{
    if (group < 0 || group >= kGroups || label < 0 || label >= kLabels) return;
    if (g_busy.exchange(true))
    {
        LOGW("finder: still working on the last mark; this one is skipped");
        return;
    }
    // Off the main thread: the copy and the comparison take a while.
    std::thread([group, label] {
        Run(group, label);
        g_busy.store(false);
    }).detach();
}

void ios::finder::Clear(Group group)
{
    std::lock_guard<std::mutex> hold(g_lock);
    Search& s = g_search[group];
    if (s.snapshot) munmap(s.snapshot, kBank);
    s = Search{};
    LOGI("finder: %s search started again", group == kPossession ? "possession" : "situation");
}

std::string ios::finder::Status()
{
    std::unique_lock<std::mutex> hold(g_lock, std::try_to_lock);
    if (!hold.owns_lock() || g_busy.load()) return "finder: working...";
    std::string out;
    for (int g = 0; g < kGroups; g++)
    {
        const Search& s = g_search[g];
        char line[96];
        if (s.started)
            std::snprintf(line, sizeof line, "%s: %zu left (%d marks)", g == kPossession ? "ball" : "play",
                          s.candidates.size(), s.marks);
        else if (s.snapshot)
            std::snprintf(line, sizeof line, "%s: mark another", g == kPossession ? "ball" : "play");
        else
            std::snprintf(line, sizeof line, "%s: not started", g == kPossession ? "ball" : "play");
        if (!out.empty()) out += "  ·  ";
        out += line;
    }
    return out;
}
#endif

#if defined(PES17_ANDROID) && defined(PES17_IOS)
// ---- possession (finder.h) -------------------------------------------------------
namespace
{
    constexpr uint32_t kStride = 0x14;
    constexpr int kPlayers = 22;
    // Where build 23's finder saw it (guest 8BE8858B), as a bank offset.
    constexpr uint32_t kSeen = 0x0BE8858Bu;
    // Build 24 watched the first 32 lookalikes and waited for one to change
    // hands; in a match where the list sat past them it waited for ever. Now
    // up to 4096 are watched, and a scan none of whose finds has changed
    // hands within 40 seconds is done again.
    constexpr size_t kMostWatched = 4096;
    constexpr double kGiveUp = 40.0;

    // Which half holds the ball at bank offset `o`: 0 the first 11 (away), 1
    // the next 11 (home), -1 neither (a loose ball), -2 not this list at all.
    int Half(const uint8_t* bank, uint32_t o)
    {
        if (o + kStride * (kPlayers - 1) >= kBank) return -2;
        const uint8_t a = bank[o], b = bank[o + kStride * 11];
        if (a > 1 || b > 1) return -2;
        for (int i = 1; i < 11; i++)
            if (bank[o + kStride * i] != a || bank[o + kStride * (11 + i)] != b) return -2;
        if (a == b) return a == 0 ? -1 : -2;
        return a ? 0 : 1;
    }

    std::mutex g_watchLock;
    std::vector<std::pair<uint32_t, int>> g_watched;   // candidates and the half they last showed
    std::atomic<int64_t> g_list{ -1 };                 // the adopted offset, -1 none
    std::atomic<bool> g_scanning{ false };
    std::atomic<int> g_last{ -1 };                     // last half with the ball
    double g_lastScan = -100;

    double Seconds()
    {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    void Scan()
    {
        const uint8_t* bank = Bank();
        std::vector<std::pair<uint32_t, int>> found;
        // Where it was first: a match there is adopted at once.
        if (Half(bank, kSeen) >= 0)
        {
            g_list.store(kSeen);
            LOGI("possession: the player list is where build 23 saw it (%08X)", guest::kCachedBase + kSeen);
            return;
        }
        for (uint32_t o = 0; o + kStride * kPlayers < kBank && found.size() < kMostWatched; o++)
        {
            // Quick: the two halves' first bytes, 0 and 1 one way or the other.
            if ((bank[o] ^ bank[o + kStride * 11]) != 1 || bank[o] > 1) continue;
            const int half = Half(bank, o);
            if (half >= 0) found.push_back({ o, half });
        }
        std::lock_guard<std::mutex> hold(g_watchLock);
        g_watched = found;
        LOGI("possession: %zu possible player list(s); the one that changes hands is taken", found.size());
    }
}

int ios::possession::Mine(bool home)
{
    if (!android::Started() || !guest::Base()) return -1;
    const uint8_t* bank = Bank();
    int64_t list = g_list.load();
    if (list >= 0)
    {
        const int half = Half(bank, uint32_t(list));
        if (half == -2)
        {
            // Gone (a new match, or the menus): look again.
            g_list.store(-1);
            g_last.store(-1);
            LOGI("possession: the player list moved or went away");
        }
        else if (half >= 0)
            g_last.store(half);
    }
    else
    {
        // A candidate that changes hands is the list.
        std::unique_lock<std::mutex> hold(g_watchLock, std::try_to_lock);
        if (hold.owns_lock())
        {
            for (size_t i = 0; i < g_watched.size();)
            {
                auto& [o, was] = g_watched[i];
                const int half = Half(bank, o);
                if (half == -2) { g_watched.erase(g_watched.begin() + i); continue; }
                if (half >= 0 && half != was)
                {
                    g_list.store(o);
                    g_last.store(half);
                    LOGI("possession: the player list is at %08X", guest::kCachedBase + o);
                    g_watched.clear();
                    break;
                }
                i++;
            }
            const bool stale = g_watched.empty() || Seconds() - g_lastScan > kGiveUp;
            hold.unlock();
            if (g_list.load() < 0 && stale && Seconds() - g_lastScan > 5 && !g_scanning.exchange(true))
            {
                g_lastScan = Seconds();
                std::thread([] { Scan(); g_scanning.store(false); }).detach();
            }
        }
    }
    const int last = g_last.load();
    if (last < 0) return -1;
    return (last == 1) == home ? 1 : 0;
}
#endif
