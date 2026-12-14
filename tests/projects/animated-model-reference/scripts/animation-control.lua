return {
    on_key_down = function(ctx, key)
        local root = assert(ctx:root())
        if key == "c" then
            assert(root:commit_morph_weight("stretch", 0.25))
            return true
        elseif key == "f" or key == "g" then
            -- Restart the moving joint and replace the scalar writer.
            -- The second replacement interrupts the first one at a
            -- nonzero visual phase.
            assert(root:commit_model_clip({
                action = "play", clip = "Slide", layer = 0,
                clock = "gameplay", loop_mode = "once", replace = true,
                fade_ms = 1000,
            }))
            assert(root:commit_model_clip({
                action = "play", clip = key == "f" and "Step" or "Cubic",
                layer = 1, clock = "gameplay", loop_mode = "once",
                replace = true, fade_ms = 1000,
            }))
            return true
        end
    end,
}
