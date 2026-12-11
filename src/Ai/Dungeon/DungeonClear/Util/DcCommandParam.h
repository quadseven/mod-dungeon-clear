/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCCOMMANDPARAM_H
#define _PLAYERBOT_DCCOMMANDPARAM_H

#include <cstdint>
#include <optional>
#include <string>

// Reading a number out of a chat command's parameter without throwing.
//
// `.dc go <boss name or entry>` is open to every player, and the addon channel's
// `go` carries the same text. Both run the action on the world thread inside
// the chat packet handler, and nothing on that path catches a C++ exception.
// The parameter used to be read with std::stoul whenever it was all digits, and
// std::stoul throws std::out_of_range past the range of unsigned long, so one
// long number typed by a player ended the whole worldserver process. A number
// that fitted unsigned long but not 32 bits was cut down silently instead and
// could match an unrelated entry (mod-dungeon-clear#193).
//
// Header-only and engine-free, so it is unit-testable without a world.
namespace DcCommandParam
{
    // The largest value an entry or a latch key can hold.
    inline constexpr std::uint64_t kMaxEntry = 0xFFFFFFFFull;

    // The parameter as a creature entry or a conditional event's latch key:
    // every character a decimal digit, and the value within 32 bits. Anything
    // else (empty, a sign, a space, a letter, a number too big) is not an entry,
    // and the caller reads the parameter as a name instead.
    inline std::optional<std::uint32_t> ParseEntry(std::string const& s)
    {
        if (s.empty())
            return std::nullopt;
        std::uint64_t value = 0;
        for (char const c : s)
        {
            if (c < '0' || c > '9')
                return std::nullopt;
            value = value * 10u + static_cast<std::uint64_t>(c - '0');
            if (value > kMaxEntry)
                return std::nullopt;
        }
        return static_cast<std::uint32_t>(value);
    }
}

#endif  // _PLAYERBOT_DCCOMMANDPARAM_H
