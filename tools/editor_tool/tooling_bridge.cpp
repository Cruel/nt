#include "tooling_bridge_paths.hpp"
#include "tooling_native_c.h"
#include <noveltea/core/json_access.hpp>

#include <jsoncons/json.hpp>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace json_access = noveltea::core::json_access;

int main(int argc, char** argv)
{
    if (argc != 4) {
        std::fprintf(stderr,
                     "usage: noveltea-tooling-bridge <operation> <request.json> <response.json>\n");
        return 64;
    }

    std::ifstream input(argv[2], std::ios::binary);
    if (!input) {
        std::fprintf(stderr, "failed to open native-tool request: %s\n", argv[2]);
        return 66;
    }
    std::vector<std::uint8_t> request(std::istreambuf_iterator<char>(input), {});
    if (!input.eof() && input.fail()) {
        std::fprintf(stderr, "failed to read native-tool request: %s\n", argv[2]);
        return 74;
    }

    // Only this development executable supplies a build-tree root; the shipped library stays
    // relocatable.
    if (std::strcmp(argv[1], "font-coverage") == 0) {
        auto parsed = json_access::parse(
            std::string_view(reinterpret_cast<const char*>(request.data()), request.size()));
        if (parsed && parsed->is_object() &&
            (!parsed->contains("systemRoot") || parsed->at("systemRoot") == "")) {
            (*parsed)["systemRoot"] = noveltea::tooling_paths::system_asset_root();
            const auto text = json_access::dump(*parsed);
            request.assign(text.begin(), text.end());
        }
    }

    const auto* operation = reinterpret_cast<const std::uint8_t*>(argv[1]);
    const auto* response_path = reinterpret_cast<const std::uint8_t*>(argv[3]);
    noveltea_tooling_invoke_to_file(operation, std::strlen(argv[1]), request.data(), request.size(),
                                    response_path, std::strlen(argv[3]));
    return 0;
}
