/** @file @brief Build-time fixture generator; filesystem access belongs to this test tool only. */
#include <atlas/mvvm_content/document.hpp>
#include <cstdio>
#include <fstream>
#include <iterator>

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

    try
    {
        std::ifstream input{argv[1], std::ios::binary};
        if (!input)
        {
            return reject("cannot read XML fixture");
        }

        const std::string xml{std::istreambuf_iterator<char>{input},
                              std::istreambuf_iterator<char>{}};
        const auto source = atlas::mvvm_content::generate_factory_cpp(
            atlas::mvvm_content::parse_xml(xml), argc == 4 ? argv[3] : "make_fixture");
        std::ofstream output{argv[2], std::ios::binary};
        output << source;
        output.close();
        if (!output)
        {
            return reject("cannot write generated fixture");
        }

        return 0;
    }
    catch (const std::exception& error)
    {
        return reject(error.what());
    }
    catch (...)
    {
        return reject("cannot generate XML fixture");
    }
}
