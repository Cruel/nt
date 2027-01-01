local exploration = import('world-exploration')

local M = {}

local RADIUS = 0.3
local HEIGHT = {y_min = 0.1, y_max = 1.6}
local WALK_SPEED, TURN_SPEED = 2.6, 100
local MOUSE_DEGREES, DRAG_DEGREES, REACH = 0.12, 0.2, 2.6
local DEADZONE = 0.2
local ROOM_NAMES = {hall = 'Hall', gallery = 'Gallery', study = 'Study'}
local AIMED = {examine = 'evidence', handle = 'door'}
local PROMPTS = {
  door = {at = {x = -4, y = 1.5, z = 2}},
  lantern = {at = {x = 5.2, y = 1.5, z = -5.2}, text = 'Rest here'},
  evidence = {at = {x = -5, y = 1.5, z = -1}, text = 'Examine the sealed box'},
}

local room, position, yaw, pitch
local inside, near = {}, {}
local drag, drag_only = nil, false

local function reload()
  room = Game.prop('exploration-room')
  position = {x = Game.prop('exploration-x'), y = 0, z = Game.prop('exploration-z')}
  yaw, pitch = Game.prop('exploration-yaw'), 0
end

local function turn(right, down)
  yaw = (yaw - right) % 360
  pitch = math.max(-60, math.min(60, pitch - down))
end

local function checkpoint()
  assert(exploration.commit(room, position.x, position.z, yaw))
end

local function pose(ctx)
  local rig = ctx:root()
  rig:set_position(position)
  rig:set_rotation(0, yaw, 0)
  rig:node('eye'):set_rotation(pitch, 0, 0)
end

local function walk(ctx, dt)
  local input = ctx.input
  local stick = input:stick('left', DEADZONE) or {x = 0, y = 0}
  local side = math.max(-1, math.min(1, input:axis('a', 'd') + stick.x))
  local ahead = math.max(-1, math.min(1, input:axis('s', 'w') + input:axis('down', 'up') - stick.y))
  local length = math.sqrt(side * side + ahead * ahead)
  if length > 1 then side, ahead = side / length, ahead / length end

  local angle, step = math.rad(yaw), WALK_SPEED * dt
  local move = assert(ctx:move_and_slide(position, {
    x = (side * math.cos(angle) - ahead * math.sin(angle)) * step,
    y = 0,
    z = (-side * math.sin(angle) - ahead * math.cos(angle)) * step,
  }, RADIUS, HEIGHT))
  position = move.position
  if move.invalid_start then
    -- The door closed around the player.
    position = ctx:nearest_valid_position(position, RADIUS, 1.5, HEIGHT) or position
  end
end

local function triggers(ctx)
  local now, entered = {}, nil
  near = {}
  local body = {x = position.x, y = 1, z = position.z}
  for _, hit in ipairs(assert(ctx:overlap_point(body, {roles = 'trigger'}))) do
    now[hit.identity] = true
    if PROMPTS[hit.tag] then
      near[hit.tag] = true
    elseif not inside[hit.identity] then
      entered = hit.tag
    end
  end
  inside = now
  return entered
end

-- The view Region fills the picture in front of everything, so it may not answer picks.
local function admit_view(ctx, admitted)
  assert(ctx:root():node('eye/view'):set_admits_input('look', admitted))
end

local function locked(ctx)
  return ctx:pointer_lock_state() == 'acquired'
end

-- Finds a usable object at a screen position. Solid Colliders in front of it win.
local function aimed(ctx, at)
  admit_view(ctx, false)
  local pick = ctx:pick_at(at)
  admit_view(ctx, not locked(ctx))
  local kind = pick and AIMED[pick.region]
  if not kind or pick.ray_distance > REACH then return nil end
  local ray = assert(ctx:screen_to_ray(at))
  local wall = ctx:raycast(ray.origin, ray.direction, {max_distance = pick.ray_distance})
  return not wall and kind or nil
end

local function target(ctx)
  return locked(ctx) and aimed(ctx, {u = 0.5, v = 0.5})
    or near.door and 'door'
    or near.lantern and 'lantern'
    or not locked(ctx) and near.evidence and 'evidence'
    or nil
end

local function use(ctx, kind)
  if not kind then return false end
  if kind == 'door' then
    exploration.toggle_door()
  elseif kind == 'lantern' then
    checkpoint()
    assert(Game.set_prop('exploration-rests', Game.prop('exploration-rests') + 1))
    noveltea.notify('You rest. Your place is kept.')
  else
    checkpoint()
    -- A second press is refused while the first one is still opening the Scene.
    noveltea.flow.start_transient_scene('world-exploration-evidence')
  end
  return true
end

local function publish(ctx)
  local kind = target(ctx)
  local shown
  for _, name in ipairs({'evidence', 'door', 'lantern'}) do
    if near[name] then shown = shown or name end
  end
  shown = kind or shown
  local values = {
    room = ROOM_NAMES[room],
    map_left = (position.x + 6) * 15,
    map_top = (position.z + 6) * 15,
    heading = -yaw,
    door_open = Game.prop('exploration-door-open'),
    look = ctx:pointer_lock_state(),
    can_use = kind ~= nil,
    prompt = '',
  }
  if shown then
    local point = assert(ctx:world_to_screen(PROMPTS[shown].at))
    if point.in_front then
      values.prompt = PROMPTS[shown].text
        or (values.door_open and 'Close the door' or 'Open the door')
      values.prompt_left, values.prompt_top = point.u * 100, point.v * 100
    end
  end
  assert(ctx:patch_hud(values))
end

local function resume_look(ctx)
  ctx:request_pointer_lock()
end

-- A Scene or Activity refuses this. Then the trigger is forgotten, so the crossing runs after it.
local function cross(to)
  local from = room
  if not exploration.commit(to, position.x, position.z, yaw) then
    inside = {}
  elseif noveltea.navigation.via_exit('world-exploration-' .. from, to) then
    room = to
  else
    checkpoint()
    inside = {}
  end
end

function M.on_mount(ctx)
  reload()
  pose(ctx)
  triggers(ctx)
  admit_view(ctx, true)
  publish(ctx)
end

function M.on_update(ctx, dt)
  -- Another way into a Room, such as an Exit button, moves the player.
  if Game.prop('exploration-room') ~= room then
    reload()
    pose(ctx)
    triggers(ctx)
  end
  dt = math.min(dt, 0.1)
  local look = ctx.input:stick('right', DEADZONE) or {x = 0, y = 0}
  turn((ctx.input:axis('left', 'right') + look.x) * TURN_SPEED * dt, look.y * TURN_SPEED * dt)
  walk(ctx, dt)
  pose(ctx)
  local entered = triggers(ctx)
  publish(ctx)
  if entered and entered ~= room then cross(entered) end
end

function M.on_action(ctx, action, pressed)
  if action == 'exploration-use' and pressed then return use(ctx, target(ctx)) end
end

function M.on_key_down(ctx, key)
  if key ~= 'q' then return false end
  if locked(ctx) then
    ctx:release_pointer_lock()
  else
    resume_look(ctx)
  end
  return true
end

function M.on_pointer_down(ctx, event)
  if not event.primary then return false end
  if event.locked then return use(ctx, target(ctx)) end
  if use(ctx, aimed(ctx, {x = event.x, y = event.y})) then return true end
  if event.touch or drag_only then
    drag = {x = event.x, y = event.y}
    return ctx:capture_pointer() == true
  end
  resume_look(ctx)
  return true
end

function M.on_pointer_move(ctx, event)
  if event.locked then
    turn(event.dx * MOUSE_DEGREES, event.dy * MOUSE_DEGREES)
  elseif drag then
    turn((drag.x - event.x) * DRAG_DEGREES, (drag.y - event.y) * DRAG_DEGREES)
    drag = {x = event.x, y = event.y}
  end
end

function M.on_pointer_up(ctx, event)
  if drag then ctx:release_pointer() end
  drag = nil
  return not event.locked
end

function M.on_pointer_lock_changed(ctx, state)
  admit_view(ctx, not locked(ctx))
  -- Android has no lock, and a browser refuses one for a moment after Escape. Dragging the view
  -- works everywhere, and the button and Q ask again.
  if state == 'denied' then drag_only = true elseif state == 'acquired' then drag_only = false end
end

function M.on_ui_event(ctx, name)
  if name == 'look' then
    resume_look(ctx)
  elseif name == 'use' then
    use(ctx, target(ctx))
  elseif name == 'return_to_entrance' then
    local spawn = exploration.spawns[room]
    position, yaw, pitch = {x = spawn.x, y = 0, z = spawn.z}, spawn.yaw, 0
    checkpoint()
  end
end

return M
