local M = {}

local TRAVEL, SPEED = 1.5, 3
local open, slide

local function apply(ctx)
  assert(ctx:root():set_collider_enabled('panel', not open))
  ctx:root():node('leaf'):set_position(slide, 0, 0)
end

function M.on_mount(ctx)
  open = Game.prop('exploration-door-open')
  slide = open and TRAVEL or 0
  apply(ctx)
end

function M.on_update(ctx, dt)
  open = Game.prop('exploration-door-open')
  local goal = open and TRAVEL or 0
  local step = SPEED * dt
  slide = slide + math.max(-step, math.min(step, goal - slide))
  apply(ctx)
end

return M
