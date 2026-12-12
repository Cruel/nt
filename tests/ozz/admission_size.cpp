#include <noveltea/core/model_ozz_evaluator.hpp>
#include <noveltea/core/prepared_model_codec.hpp>
#include <cstdio>

// Same executable entry point and framing checks in both builds. Feed one
// Prepared Model clip section on stdin and pass the expected node count.
int main(int argc, char** argv)
{
    if (argc != 2)
        return 2;
    unsigned nodes = 0;
    if (std::sscanf(argv[1], "%u", &nodes) != 1)
        return 2;
    std::vector<std::byte> bytes;
    int c;
    while ((c = std::getchar()) != EOF) {
        if (bytes.size() >= noveltea::core::model_limits::source_bytes)
            return 2;
        bytes.push_back(static_cast<std::byte>(c));
    }
    if (!noveltea::core::inspect_model_clip(bytes, nodes))
        return 1;
#if NOVELTEA_PROBE_OZZ
    if (!noveltea::core::sample_model_clip(bytes, nodes, 0.f))
        return 1;
#endif
    return 0;
}
