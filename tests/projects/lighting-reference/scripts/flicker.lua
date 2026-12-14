local elapsed = 0
local lamp
return {
    on_mount = function(ctx)
        lamp = assert(ctx:root())
    end,
    on_fixed_update = function(ctx, dt)
        elapsed = elapsed + dt
        assert(lamp:set_light({intensity = 1 + 0.5 * math.sin(elapsed * 4 * math.pi)}))
    end,
    on_key_down = function(ctx, key)
        if key ~= "c" then return false end
        assert(lamp:commit_light({intensity = 3, color = "#66aaff"}))
        return true
    end,
}
