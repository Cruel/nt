local M = {}
local ambience = {kind = 'bus', purpose = 'ambience'}

-- The wall keeps the low rumble of the rain and swallows the splashes and the buzz of the sign.
function M.indoors()
  assert(audio.set_filter(ambience, {kind = 'low-pass', cutoff_hz = 420, order = 4},
    {owner = 'session', fade_ms = 700}))
end

function M.outdoors()
  assert(audio.clear_filter(ambience, 'low-pass', {owner = 'session', fade_ms = 700}))
end

return M
