local M = {}

local DEGREES, STEP = 0.5, 45
local yaw, pitch, count
local drag

local function seal_visible()
  return math.cos(math.rad(yaw)) * math.cos(math.rad(pitch)) < -0.5
end

local function show(ctx)
  ctx:root():set_rotation(pitch, yaw, 0)
  assert(ctx:patch_hud({seal_visible = seal_visible(), count = count}))
end

local function reset()
  yaw, pitch = 20, 15
end

function M.on_mount(ctx, inputs)
  count = inputs.count
  assert(ctx:root():set_admits_input('turn', true))
  reset()
  show(ctx)
end

function M.on_pointer_down(ctx, event)
  drag = {x = event.x, y = event.y}
  return ctx:capture_pointer() == true
end

function M.on_pointer_move(ctx, event)
  if not drag then return end
  yaw = (yaw + (event.x - drag.x) * DEGREES) % 360
  pitch = math.max(-80, math.min(80, pitch + (event.y - drag.y) * DEGREES))
  drag = {x = event.x, y = event.y}
  show(ctx)
end

function M.on_pointer_up(ctx)
  drag = nil
  ctx:release_pointer()
  return true
end

function M.on_ui_event(ctx, name, payload)
  if name == 'rotate' then
    yaw = (yaw + payload.steps * STEP) % 360
  elseif name == 'reset' then
    reset()
  elseif name == 'examine' then
    if seal_visible() then
      assert(ctx:finish('examined', count + 1))
      return
    end
  elseif name == 'cancel' then
    assert(ctx:cancel())
    return
  end
  show(ctx)
end

return M
