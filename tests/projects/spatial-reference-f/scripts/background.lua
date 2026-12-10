return {
    on_update = function(ctx)
        if Game.prop("modal-active") then
            -- During the modal wait this is rejected rather than queued.
            assert(not Game.set_prop("background-writes", 99))
        end
    end,
}
