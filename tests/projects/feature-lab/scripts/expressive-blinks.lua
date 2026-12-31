local handled

return {
    on_mount = function()
        handled = assert(Game.prop("expressive-blink-requests"))
    end,
    on_update = function(ctx)
        local requested = assert(Game.prop("expressive-blink-requests"))
        if requested == handled then
            return
        end
        handled = requested
        -- Pink and Constraint Twist close their eyes; Seed-san's blinkPolicy: block keeps the eyes open.
        for _, name in ipairs({"pink", "twist", "seed"}) do
            assert(assert(ctx:node(name)):trigger_blink())
        end
    end,
}
