/** @file @brief Measure generated message storage without replacing DLL allocation operators. */
#include <chrono>
#include <iostream>
#include <session.pb.h>
#include <vector>

namespace atlas::preview
{
/// @brief Wire buffers belong to the caller. Measure generated storage via its own API.
bool handshake(std::size_t length)
{
    SessionInfo source;
    source.set_protocol_version(1);
    source.set_session_id(std::string(length, 's'));
    std::vector<char> bytes(source.ByteSizeLong());
    const auto size = static_cast<int>(bytes.size());
    if (!source.SerializeToArray(bytes.data(), size))
    {
        return false;
    }

    SessionInfo target;
    if (!target.ParseFromArray(bytes.data(), size))
    {
        return false;
    }

    const auto live = target.SpaceUsedLong();
    target.Clear();
    const auto cleared = target.SpaceUsedLong();
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < 64; ++i)
    {
        if (!target.ParseFromArray(bytes.data(), size) || target.protocol_version() != 1 ||
            target.session_id() != source.session_id())
        {
            return false;
        }
    }

    if (target.SpaceUsedLong() != live)
    {
        return false;
    }

    const auto elapsed =
        std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
    std::cout << "message," << length << ',' << bytes.size() << ',' << live << ',' << cleared << ','
              << elapsed << '\n';
    return live >= length && live <= length + 256 && !target.ParseFromArray(bytes.data(), size - 1);
}

} // namespace atlas::preview

/// @brief Check two non-inline session identities.
int main()
{
    return atlas::preview::handshake(64) && atlas::preview::handshake(4096) ? 0 : 1;
}
