local saw_rejection = false
return {
    on_update = function(ctx)
        if Game.prop("modal-active") then
            -- The flag is set at the resumable pre-entry cursor, before the
            -- Activity barrier exists. A harmless write can still be admitted
            -- at that cursor; once the barrier is active even it is rejected.
            local ok = Game.set_prop("background-writes", 0)
            if not ok and not saw_rejection then
                assert(not Game.set_prop("background-writes", 99))
                saw_rejection = true
                Debug.info("fixture background write rejected")
            end
        else
            saw_rejection = false
        end
    end,
}
