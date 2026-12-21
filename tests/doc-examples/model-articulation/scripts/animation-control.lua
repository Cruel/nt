return {
    on_key_down = function(ctx, key)
        if key == "c" then
            local figure = assert(ctx:root())
            assert(figure:commit_morph_weight("stretch", 0.75))
            assert(figure:commit_model_clip({
                action = "play", clip = "Slide", layer = 0,
                clock = "gameplay", loop_mode = "once",
            }))
            local observer = assert(ctx:node("observer"))
            assert(observer:commit_model_clip({
                action = "set-gaze", gaze = {kind = "activeCamera"},
            }))
            return true
        end
    end,
}
