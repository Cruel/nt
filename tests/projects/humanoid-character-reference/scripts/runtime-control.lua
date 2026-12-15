return {
    on_key_down = function(ctx, key)
        if key == "c" then
            assert(ctx:root():commit_model_clip({
                action = "set-expression", expression = "happy", expression_weight = 0.35,
            }))
            return true
        end
    end,
}
