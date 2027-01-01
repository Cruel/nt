local M = {}

local RADIUS, SPEED = 26, 330
local TOKENS = {
  {node = 'token-west', bit = 1},
  {node = 'token-east', bit = 2},
  {node = 'token-far', bit = 4},
}

local position, found
local live, inside = {}, {}

local function spawn(ctx, token)
  local anchor = ctx:root():node(token.node)
  live[token.bit] = assert(ctx:spawn_collider({
    id = 'pickup', shape = 'circle', radius = 30, role = 'trigger', tag = 'token',
    position = anchor:position(),
  }))
end

local function retire(token)
  if live[token.bit] then assert(live[token.bit]:destroy()) end
  live[token.bit] = nil
end

-- The committed bits decide which pickups exist. The trigger Colliders themselves are never saved.
local function rebuild(ctx)
  found = Game.prop('canvas-exploration-tokens')
  for _, token in ipairs(TOKENS) do
    local wanted = found & token.bit == 0
    local node = ctx:root():node(token.node)
    node:set_visible(wanted)
    node:set_admits_input('pick', wanted)
    if wanted and not live[token.bit] then spawn(ctx, token) end
    if not wanted then retire(token) end
  end
  ctx:root():node('door-lamp'):set_opacity(found == 7 and 1 or 0.25)
end

function M.on_mount(ctx)
  position = ctx:root():node('walker'):position()
  rebuild(ctx)
end

function M.on_update(ctx, dt)
  if Game.prop('canvas-exploration-tokens') ~= found then rebuild(ctx) end

  local input = ctx.input
  local stick = input:stick('left', 0.2) or {x = 0, y = 0}
  local x = input:axis('a', 'd') + input:axis('left', 'right') + stick.x
  local y = input:axis('w', 's') + input:axis('up', 'down') + stick.y
  local length = math.max(1, math.sqrt(x * x + y * y))
  local step = SPEED * math.min(dt, 0.1) / length
  local move = assert(ctx:move_and_slide(position, {x = x * step, y = y * step}, RADIUS))
  position = move.position
  ctx:root():node('walker'):set_position(position)

  local now, bits = {}, found
  for _, hit in ipairs(assert(ctx:overlap_sphere(position, RADIUS, {roles = 'trigger'}))) do
    now[hit.identity] = true
    if not inside[hit.identity] then
      for _, token in ipairs(TOKENS) do
        local pickup = live[token.bit]
        if pickup and pickup:collider_identity('pickup') == hit.identity then bits = bits | token.bit end
      end
    end
  end
  inside = now
  if bits ~= found then assert(Game.set_prop('canvas-exploration-tokens', bits)) end
end

return M
