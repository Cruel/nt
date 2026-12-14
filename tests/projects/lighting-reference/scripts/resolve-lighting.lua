return {
    stage = function(ctx, draft)
        assert(draft:set_light("fill", {intensity = 0.7}))
    end,
    day = function(ctx, draft)
        assert(draft:set_light("witness", "fill", {intensity = 1}))
    end,
    night = function(ctx, draft)
        assert(draft:set_light("witness", "fill", {intensity = 0.05}))
    end,
}
