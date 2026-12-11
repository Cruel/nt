local function increment(id)
    local value, _, err = Game.prop(id)
    assert(not err, err)
    assert(Game.set_prop(id, value + 1))
end

return {
    stage = function(ctx, draft)
        assert(draft.set_node_visible(ctx.slot, 'resolve-marker', false))
    end,
    room = function()
        assert(noveltea.stage_presentation.set_node_visible('world', 'resolve-marker', true))
    end,
    kitchen_enter = function() increment('kitchen-entries') end,
    dining_enter = function() increment('dining-entries') end,
    leave = function() increment('mansion-leaves') end
}
