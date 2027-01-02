#pragma once

namespace noveltea::sandbox {

// Draws leased Stage images inside an RmlUi document and checks the pixels. The same checks run
// natively and in the browser, which reads the "[stage-image-witness]" result line.
// Returns 0 when everything passed. In the browser it returns at once and reports later.
int run_stage_image_witness();

} // namespace noveltea::sandbox
