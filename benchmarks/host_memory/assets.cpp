/** @file @brief Separate catalog metadata, package output and authenticated buffer ownership. */
#include "../data_behavior/sample.hpp"
#include <atlas/asset_bundles/writer.hpp>
#include <random>

namespace atlas::asset_bundles
{
/// @brief Hold a single caller-owned extent outside both operation windows.
bool round_trip(std::size_t bytes)
{
    const auto salt = asset_crypto::fresh_salt();
    if (!salt.value_if())
    {
        return false;
    }

    asset_crypto::secret key;
    buffer data(bytes, std::byte{42});
    behavior::sample setup, transform;
    {
        setup.start();
        auto cipher = asset_crypto::bundle_cipher::create(asset_crypto::suite::aes_256_gcm, key,
                                                          *salt.value_if(), 1);
        if (!setup.finish("cipher", bytes, {128}) || !cipher.value_if())
        {
            return false;
        }

        transform.start();
        const auto proof = (*cipher.value_if())->seal(1, {}, data);
        if (!proof.value_if() ||
            !(*cipher.value_if())->open(1, {}, data, *proof.value_if()).has_value())
        {
            return false;
        }

        if (!transform.finish("round_trip", bytes, {0}) || data != buffer(bytes, std::byte{42}))
        {
            return false;
        }
    }
    return setup.balanced() && transform.balanced();
}

/// @brief All descriptors borrow the same immutable, compressible fixture bytes.
struct batch
{
    std::vector<assets::asset_ref> roots; ///< Exact catalog closure.
    std::vector<payload> inputs;          ///< One generation per root.
};

/// @brief Track full physical output separately from allocation capacity.
bool pack(const assets::catalog& snapshot, const batch& source, compression codec,
          bool noisy = false)
{
    const auto count = source.roots.size();
    options profile;
    profile.codec = codec;
    behavior::sample build;
    {
        build.start();
        const auto result = write(snapshot, source.roots, source.inputs, profile);
        const bool compact = codec == compression::zstd && !noisy;
        const auto phase = codec == compression::none ? "plain" : "zstd";
        if (!build.finish(noisy ? "fallback" : phase, count,
                          {compact ? 2048 + 1152 * count : 8500 * count}) ||
            !result.value_if())
        {
            return false;
        }

        const auto& output = *result.value_if();
        auto bytes = output.manifest.size();
        for (const auto& member : output.members)
        {
            bytes += member.bytes.size();
        }

        std::cout << "output," << count << ',' << output.manifest.size() << ',' << bytes << '\n';
        if (output.members.empty() ||
            (bytes < count * source.inputs.front().bytes.size()) != compact ||
            !validate(output, snapshot, source.roots, source.inputs, profile).has_value())
        {
            return false;
        }
    }
    return build.balanced();
}

/// @brief Measure compilation, typed access and stale generation rejection.
bool catalog_case(std::size_t count)
{
    const auto space = assets::parse_namespace("018d0b95cf2673c6a0d7dd8ce5d29b23");
    buffer bytes(4096, std::byte{42});
    batch source;
    assets::catalog_document draft{space};
    for (std::size_t i = 0; i < count; ++i)
    {
        const assets::asset_ref ref{assets::allocate_id(draft), assets::asset_type::localization};
        draft.records.push_back(
            {ref, {"content", "translation_" + std::to_string(i) + ".txt"}, 1, bytes.size()});
        source.roots.push_back(ref);
        source.inputs.push_back({ref, 1, bytes});
    }

    behavior::sample compile, read, reject;
    {
        compile.start();
        const auto snapshot = assets::catalog::compile(draft);
        if (!compile.finish("catalog", count, {512 * count}) || !snapshot.valid())
        {
            return false;
        }

        // Initialize the static empty fallback outside the lookup and packing cohorts.
        if (snapshot.document().records.size() != count)
        {
            return false;
        }

        read.start();
        for (auto root : source.roots)
        {
            const auto info = snapshot.resolve(root);
            if (info.revision != 1 || info.byte_size != bytes.size())
            {
                return false;
            }
        }

        if (!read.finish("lookup", count, {0}))
        {
            return false;
        }

        if (!pack(snapshot, source, compression::none) ||
            !pack(snapshot, source, compression::zstd))
        {
            return false;
        }

        // Keep the same borrowed spans and logical sizes for the compression fallback.
        std::mt19937 generator{116};
        for (auto& byte : bytes)
        {
            byte = static_cast<std::byte>(generator() & 255U);
        }

        if (!pack(snapshot, source, compression::zstd, true))
        {
            return false;
        }

        ++source.inputs.back().revision;
        reject.start();
        const auto invalid = write(snapshot, source.roots, source.inputs);
        if (!reject.finish("stale", count, {160 * count}) || !invalid.error_if() ||
            invalid.error_if()->code != bundle_errc::selection)
        {
            return false;
        }
    }
    return compile.balanced() && read.balanced() && reject.balanced();
}
} // namespace atlas::asset_bundles

/// @brief Exercise two catalog sizes and two in-place buffer sizes.
int main()
{
    return atlas::asset_bundles::catalog_case(8) && atlas::asset_bundles::catalog_case(64) &&
                   atlas::asset_bundles::round_trip(4096) && atlas::asset_bundles::round_trip(65536)
               ? 0
               : 1;
}
