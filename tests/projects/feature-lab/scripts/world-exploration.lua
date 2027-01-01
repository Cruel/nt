-- Shared by the gameplay VM and the Controller VMs, so it only holds data and committed writes.
local M = {}

M.spawns = {
  hall = {x = 0, z = 4.6, yaw = 0},
  gallery = {x = 4, z = 1.2, yaw = 0},
  study = {x = -4, z = -4, yaw = 90},
}

-- The Properties are the only durable progress. The Controller rebuilds everything else from them.
function M.commit(room, x, z, yaw)
  return Game.set_prop('exploration-room', room)
    and Game.set_prop('exploration-x', x)
    and Game.set_prop('exploration-z', z)
    and Game.set_prop('exploration-yaw', yaw)
end

-- Walking commits the Room before its Exit runs. Any other way in starts at the Room's own place.
local function enter(room)
  if Game.prop('exploration-room') ~= room then
    local spawn = M.spawns[room]
    assert(M.commit(room, spawn.x, spawn.z, spawn.yaw))
  end
  if not noveltea.layouts.mounted('exploration-hud', {owner = 'session'}) then
    assert(noveltea.layouts.mount('exploration-hud', 'world-exploration-hud', {
      owner = 'session',
      during_modal_activity = 'visible',
      hud = {mount = {owner = 'continuous', stage_id = 'world-exploration'}, node = 'player'},
    }))
  end
end

function M.enter_hall() enter('hall') end
function M.enter_gallery() enter('gallery') end
function M.enter_study() enter('study') end

-- The HUD belongs to the session so that it survives the Room aliases. Remove it with the Stage.
function M.after_leave(context)
  if not context.target:find('^world%-exploration%-') then
    assert(noveltea.layouts.unmount('exploration-hud', {owner = 'session'}))
  end
end

function M.toggle_door()
  assert(Game.set_prop('exploration-door-open', not Game.prop('exploration-door-open')))
end

return M
