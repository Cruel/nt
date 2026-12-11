return {
    on_mount = function(ctx)
        local sprite = assert(ctx:spawn_sprite({asset = "mask",
            bounds = {x = 600, y = 400, width = 300, height = 200}}))
        assert(ctx:spawn_input_region({parent = sprite, id = "live-only",
            bounds = {x = 600, y = 400, width = 300, height = 200}}))
    end,
    on_pointer_down = function(ctx, event)
        if event.region ~= "live-only" then return false end
        assert(Game.set_prop("spawned-clicks", Game.prop("spawned-clicks") + 1))
        return true
    end,
}
