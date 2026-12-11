return {
    on_mount = function(ctx)
        assert(not ctx:finish("won", 999))
        assert(not ctx:cancel())
        assert(not Game.set_prop("background-writes", 99))
    end,
}
