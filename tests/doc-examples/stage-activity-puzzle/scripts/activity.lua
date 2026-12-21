local score

return {
    on_mount = function(ctx, inputs)
        score = inputs.score
        -- Only the Scene may write the reward after settlement.
        assert(not Game.set_prop("score", 99))
        assert(ctx:spawn_mesh({primitive = "box", position = {x = 1.5, y = 0, z = 0},
            size = {x = 1, y = 1, z = 1}}))
    end,
    on_key_down = function(ctx, key)
        if key == "right" then
            assert(ctx:finish("won", score + 2))
            return true
        end
    end,
}
