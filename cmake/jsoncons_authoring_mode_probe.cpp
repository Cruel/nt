#include "contracts.hpp"

#include <jsoncons/json.hpp>

#if !defined(jsoncons) || defined(JSONCONS_NO_EXCEPTIONS)
#error "Authoring probe must use the private exception-enabled namespace"
#endif

bool noveltea_jsoncons_runtime_mode_probe();

int main()
{
    if (!noveltea_jsoncons_runtime_mode_probe())
        return 1;

    bool conversion_rejected = false;
    try {
        (void)jsoncons::json(42).as_string_view();
    } catch (const jsoncons::conv_error&) {
        conversion_rejected = true;
    }
    if (!conversion_rejected)
        return 2;

    // Exercise the real authoring contract API's malformed-input recovery,
    // rather than just an isolated parser instantiation.
    const auto invalid = noveltea::authoring::validate_record("WorkspaceManifest", "{");
    if (invalid.accepted || invalid.diagnostics.empty())
        return 3;

    // Ensure subsequent runtime admission is unaffected by host recovery.
    return noveltea_jsoncons_runtime_mode_probe() ? 0 : 4;
}
