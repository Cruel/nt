return {
    can_leave_hall = function()
        -- The Controller's candidate write is visible to the dispatch-time
        -- navigation guard, but must be discarded if the guard rejects.
        return Game.prop("compass-clicks") ~= 999
    end,
    entered_gallery = function()
        assert(assert(noveltea.project.room("hall")):set_prop("compass-speed", 90))
    end,
}
