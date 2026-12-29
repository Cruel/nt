return {
    on_key_down = function(ctx, key)
        if key ~= "k" then return false end
        assert(ctx:root():kick_spring({property = "position"}, {600, 0, 0}))
        return true
    end,
}
