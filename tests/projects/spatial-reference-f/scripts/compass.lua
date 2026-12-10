local needle
local angle = 0
return {
    on_mount = function(ctx)
        needle = assert(ctx:node("needle"))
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
        return true
    end,
}
