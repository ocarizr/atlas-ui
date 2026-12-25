/** @file @brief Build-time fixture generator; filesystem access belongs to this test tool only. */
#include <atlas/mvvm_content/document.hpp>
#include <cstdio>
#include <fstream>
#include <string>

namespace
{
/// @brief Return a failing process status even when reporting the error fails.
int reject(const char* message) noexcept
{
    std::fprintf(stderr, "%s\n", message);
    return 1;
}
} // namespace

/// @brief Generate a real compiled test factory from the checked-in XML fixture.
int main(int argc, char** argv)
{
    if (argc != 3 && argc != 4)
    {
        return reject("expected XML input and generated C++ output");
    }

    std::ifstream input{argv[1], std::ios::binary};
    if (!input)
    {
        return reject("cannot read XML fixture");
    }

    // Read one additional byte to detect an oversized input without buffering the whole file.
    const atlas::mvvm_content::content_limits limits;
    std::string xml(limits.max_bytes + 1, '\0');
    input.read(xml.data(), static_cast<std::streamsize>(xml.size()));
    if (input.bad() || (input.fail() && !input.eof()))
    {
        return reject("cannot read XML fixture");
    }

    xml.resize(static_cast<std::size_t>(input.gcount()));
    const auto parsed = atlas::mvvm_content::try_parse_xml(xml, limits);
    if (const auto* error = parsed.error_if())
    {
        std::fprintf(stderr, "XML fixture at byte %zu: %s\n", error->offset, error->message);
        return 1;
    }

    const auto source = atlas::mvvm_content::try_generate_factory_cpp(
        *parsed.value_if(), argc == 4 ? argv[3] : "make_fixture", limits);
    if (const auto* error = source.error_if())
    {
        return reject(error->message);
    }

    std::ofstream output{argv[2], std::ios::binary};
    output << *source.value_if();
    output.close();
    if (!output)
    {
        return reject("cannot write generated fixture");
    }

    return 0;
}
