local notice_board = import('notice-board')
assert(notice_board == import('notice-board'))

hooks.register('room', 'before-enter', 'script.*', 'notice-board-hooks', 'prefix_before_enter')
hooks.register('room', 'before-enter', '*', 'notice-board', 'catchall_before_enter')

local function checked(ok, err)
  if not ok then
    error(err)
  end
end

-- Computed target deliberately exercises the declared Stage dependency.
local function show_session_overlay()
  local stage = 'session-overlay-' .. 'witness'
  checked(noveltea.stages.mount('session-overlay-witness', stage, {
    owner = 'session', order = 10,
    bounds = {x=0.75, y=0, width=0.25, height=0.25},
    admits_input = false,
  }))
end

local function hide_session_overlay()
  checked(noveltea.stages.mount('session-overlay-witness', 'session-overlay-witness', {
    owner = 'session', order = 10,
    bounds = {x=0.75, y=0, width=0.25, height=0.25},
    visible = false, admits_input = false,
  }))
end

local function compose_world_lab(_, presentation)
  local enabled, _, err = Game.prop('world-composition-enabled')
  if err then
    error(err)
  end
  checked(noveltea.stage_presentation.set_node_visible('default', 'guide-placement/actor-anchor', enabled))
  checked(noveltea.stage_presentation.set_node_visible('default', 'conditional-prop-placement', enabled))
  checked(noveltea.stage_presentation.set_node_visible('default', 'video-unscaled', enabled))
end

local function lifecycle_can_leave(context)
  return not (context.selected_exit and context.selected_exit.exit == 'reject-source')
end

local function lifecycle_before_leave()
  local marker, _, err = Game.prop('lifecycle-before-leave-marker')
  if err then error(err) end
  noveltea.notify('Hook before-leave observed program marker=' .. tostring(marker) .. '.')
end

local function lifecycle_after_leave()
  noveltea.notify('Hook after-leave ran after the declarative after-leave program.')
end

local function lifecycle_before_enter()
  local marker, _, err = Game.prop('lifecycle-before-enter-marker')
  if err then error(err) end
  noveltea.notify('Hook before-enter observed program marker=' .. tostring(marker) .. '.')
end

local function lifecycle_after_enter(context)
  local active = context.active_room_context or {}
  noveltea.notify('Hook after-enter context: cause=' .. tostring(active.entry_cause or context.entry_cause) .. ', sequence=' .. tostring(active.entry_sequence or '?'))
end

local function lifecycle_reject_leave()
  noveltea.notify('Source reject-leave hook ran after declarative rejection handling.')
end

local function lifecycle_reject_enter()
  noveltea.notify('Target reject-enter hook ran after declarative rejection handling.')
end

local function route_startup(transition)
  -- Walking back home must not launch the station again.
  if transition.origin then return end
  local context = Game.startup_context()
  if type(context) ~= 'table' then
    return
  end
  local lab = context.feature_lab
  if type(lab) ~= 'table' or lab.mode ~= 'scenario' then
    return
  end
  if type(lab.entry_id) ~= 'string' or type(lab.room_id) ~= 'string' then
    return
  end
  if lab.room_id ~= 'feature-lab-home' then
    noveltea.flow.replace_room(lab.room_id)
  end
end

return {
  show_session_overlay = show_session_overlay,
  hide_session_overlay = hide_session_overlay,
  route_startup = route_startup,
  compose_world_lab = compose_world_lab,
  lifecycle_can_leave = lifecycle_can_leave,
  lifecycle_before_leave = lifecycle_before_leave,
  lifecycle_after_leave = lifecycle_after_leave,
  lifecycle_before_enter = lifecycle_before_enter,
  lifecycle_after_enter = lifecycle_after_enter,
  lifecycle_reject_leave = lifecycle_reject_leave,
  lifecycle_reject_enter = lifecycle_reject_enter,
}
