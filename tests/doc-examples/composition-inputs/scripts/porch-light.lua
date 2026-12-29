return {
    -- Chooses the starting state from a Property. Nothing here is saved.
    resolve = function(_, draft)
        if Game.prop('night') then
            assert(draft:set_inputs('lantern', {brightness = 2, glow = '#88aaff'}))
        end
    end
}
