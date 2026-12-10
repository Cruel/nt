return {
    on_mount = function(ctx)
        local node = assert(ctx:root())
        assert(node:set_visible(true))
        assert(ctx:spawn_input_region({
            id = "dynamic", bounds = {x = 700, y = 350, width = 100, height = 100}
        }))
    end,
}
