return {
    on_key_down = function(ctx, key)
        if key ~= "b" then return false end
        assert(ctx:root():emit_burst(3))
        return true
    end,
}
