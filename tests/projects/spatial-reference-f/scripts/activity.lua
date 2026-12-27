local box, elapsed, score
return {
    on_mount = function(ctx, inputs)
        score = inputs.score
        elapsed = 0
        assert(not Game.set_prop("background-writes", 99))
        assert(ctx:play_sfx("activity-cue", {clock = "gameplay", gain = 0.5,
            spatial_binding = {node = ctx:root(), sampling = "track"}}))
        Debug.info("fixture Activity disposable SFX admitted")
        box = assert(ctx:spawn_mesh({primitive = "box", size = {x = 1, y = 1, z = 1}}))
        assert(ctx:spawn_mesh({primitive = "plane", position = {x = 1.5, y = 0, z = 0},
            size = {x = 1, y = 1, z = 1}}))
        assert(ctx:spawn_input_region({parent = box, id = "finish", shape = "box",
            minimum = {x = -0.52, y = -0.52, z = -0.52},
            maximum = {x = 0.52, y = 0.52, z = 0.52}}))
    end,
    on_fixed_update = function(ctx, dt)
        elapsed = elapsed + dt
        assert(box:set_rotation(0, 0, elapsed * 45))
    end,
    on_pointer_down = function(ctx, event)
        if event.region == "finish" then
            assert(ctx:finish("won", score + 2))
            return true
        end
    end,
    on_key_down = function(ctx, key)
        if key == "a" then
            assert(ctx:finish("won", score + 2))
            return true
        elseif key == "c" then
            assert(ctx:cancel())
            return true
        elseif key == "b" then
            assert(ctx:finish("won", 999))
            error("fixture primary fault after finish")
        end
    end,
}
