local needle
local angle = 0
local presses = 0
return {
    on_mount = function(ctx)
        needle = assert(ctx:node("needle"))
        -- Authored neutral regions require an explicit live admission.
        assert(assert(ctx:node("dial")):set_admits_input("dial", true))
    end,
    on_update = function(ctx, dt)
        local count = assert(Game.prop("compass-clicks"))
        angle = (angle + dt * (60 + count * 10)) % 360
        assert(needle:set_rotation(0, 0, angle))
    end,
    on_pointer_down = function(ctx, event)
        if event.region ~= "dial" then return false end
        local count = assert(Game.prop("compass-clicks"))
        assert(Game.set_prop("compass-clicks", count + 1))
        presses = presses + 1
        Debug.info("fixture compass local presses " .. presses)
        return true
    end,
}
