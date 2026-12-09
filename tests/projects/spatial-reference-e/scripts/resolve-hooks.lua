return {
    stage = function(ctx, draft)
        assert(draft.set_node_visible(ctx.slot, 'resolve-marker', false))
    end,
    room = function()
        assert(noveltea.stage_presentation.set_node_visible('world', 'resolve-marker', true))
    end
}
