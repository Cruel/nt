return {
    on_key_down = function(ctx, key)
        if key == "c" then
            assert(ctx:root():commit_model_clip({
                action = "set-expression", expression = "happy", expression_weight = 0.35,
            }))
            return true
        elseif key == "w" then
            assert(ctx:root():set_wind({2, 0, 0}))
            return true
        elseif key == "t" then
            assert(ctx:root():set_position(-3, 3, 0))
            return true
        end
    end,
}
