return {
    on_key_down = function(ctx, key)
        if key ~= "o" and key ~= "a" then return false end
        assert(ctx:root():kick_spring({property = "position"}, {600, 0, 0}, key == "o" and 2 or nil))
        return true
    end,
}
