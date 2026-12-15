// SPDX-License-Identifier: AGPL-3.0-or-later
#include "plugin/StateContainer.h"

#include <cstring>

namespace fxfit::container
{
namespace
{
void putU32 (char* at, std::uint32_t v) noexcept
{
    for (int i = 0; i < 4; ++i)
        at[i] = static_cast<char> ((v >> (8 * i)) & 0xff);
}
void putU64 (char* at, std::uint64_t v) noexcept
{
    for (int i = 0; i < 8; ++i)
        at[i] = static_cast<char> ((v >> (8 * i)) & 0xff);
}
std::uint64_t getU (const char* at, int bytes) noexcept
{
    std::uint64_t v = 0;
    for (int i = 0; i < bytes; ++i)
        v |= static_cast<std::uint64_t> (static_cast<unsigned char> (at[i])) << (8 * i);
    return v;
}
Parsed fail (const char* message) { Parsed p; p.error = message; return p; }
} // namespace

void write (char* out, std::span<const char> kitState, std::span<const char> sample) noexcept
{
    std::memcpy (out, magic, 4);
    putU32 (out + 4, version);
    putU64 (out + 8, kitState.size());
    std::memcpy (out + headerBytes, kitState.data(), kitState.size());
    char* after = out + headerBytes + kitState.size();
    putU64 (after, sample.size());
    if (! sample.empty())
        std::memcpy (after + sampleLengthBytes, sample.data(), sample.size());
}

Parsed parse (std::span<const char> data) noexcept
{
    const std::uint64_t size = data.size();
    if (size < headerBytes + sampleLengthBytes || std::memcmp (data.data(), magic, 4) != 0)
        return fail ("This is not an FXfit state.");
    if (size > maxTotalBytes)
        return fail ("The saved state is too large.");
    const auto v = getU (data.data() + 4, 4);
    if (v != version)
        return fail (v > version ? "The state was saved by a newer version of FXfit." : "The state format is not supported.");

    const auto kit = getU (data.data() + 8, 8);
    if (kit == 0 || kit > maxKitStateBytes || kit > size - headerBytes - sampleLengthBytes)
        return fail ("The saved state is damaged (bad parameter section).");
    const auto sampleAt = headerBytes + kit;
    const auto sample = getU (data.data() + sampleAt, 8);
    if (sample > maxSampleBytes)
        return fail ("The saved sample is too large.");
    if (sample != size - sampleAt - sampleLengthBytes)
        return fail ("The saved state is damaged (its length does not match).");

    Parsed p;
    p.ok = true;
    p.kitState = data.subspan (headerBytes, kit);
    p.sample = data.subspan (sampleAt + sampleLengthBytes, sample);
    return p;
}
} // namespace fxfit::container
