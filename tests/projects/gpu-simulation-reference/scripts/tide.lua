return {
    on_key_down = function(ctx, key)
        if key ~= "i" then return false end
        assert(ctx:root():inject_impulse({u = 0.5, v = 0.5, radius = 0.3, strength = 0.8}))
        return true
    end,
}
