#pragma once
// The situation finder: a search of the game's memory for the bytes that say
// who has the ball and what kind of play it is (open play, a corner, a free
// kick...), so the touch controls can later change by themselves.
//
// The player marks the moment ("my ball", "their ball", "corner" ...) with the
// finder's buttons (Settings > Situation finder). The first mark of a group
// copies the 512 MB bank; the first mark with another label keeps every byte
// that differs between the two and is small (an enum or a flag), and each
// mark after that keeps only the bytes whose value has gone with the label
// every time: one value per label, different labels different values. What is
// left goes to the log and to Documents/finder.txt.
#if defined(PES17_ANDROID) && defined(PES17_IOS)
#include <string>

namespace ios::finder
{
    enum Group { kPossession = 0, kSituation = 1, kGroups = 2 };
    constexpr int kLabels = 6;

    // The labels' names, for the log: kPossession 0 mine, 1 theirs;
    // kSituation 0 open play, 1 corner, 2 free kick, 3 goal kick, 4 throw-in,
    // 5 penalty.
    const char* LabelName(Group group, int label);

    // Records the bank as `label` of `group`. Takes a fraction of a second.
    void Mark(Group group, int label);

    // Starts a group's search again.
    void Clear(Group group);

    // One short line per group, for the screen: how far each search has got.
    std::string Status();
}
#endif

#if defined(PES17_ANDROID) && defined(PES17_IOS)
// Who has the ball, from what the finder found in build 23: a list of the 22
// players' records 0x14 bytes apart, one byte each that is 1 while that
// player's team has the ball -- the first 11 the away team, the next 11 the
// home team. Found again by a scan of the bank if it is not where it was.
namespace ios::possession
{
    // 1: the player's team has the ball, 0: the other team, -1: not known
    // (not in a match, or not found yet). `home`: the player is the home team.
    // Cheap: reads 22 bytes; a scan, when one is due, runs on its own thread.
    int Mine(bool home);
}
#endif
