return {
    on_key_down = function(ctx, key)
        local root = assert(ctx:root())
        local door = assert(root:model_node("door-node"))
        if key == "d" then
            local matrix = assert(door:local_matrix())
            assert(door:set_position(matrix[13], matrix[14] + 1, matrix[15]))
            return true
        elseif key == "c" then
            local matrix = assert(door:local_matrix())
            assert(door:set_position(matrix[13], matrix[14] + 1, matrix[15]))
            assert(door:commit_transform())
            return true
        elseif key == "s" then
            local spawned, err = ctx:spawn_model({
                asset = "articulated-rigid", scene = "Main",
                roots = {"door-node"}, position = {x = 0, y = 3, z = 0},
            })
            -- The negative witness deliberately reaches the cap; rejection
            -- must not fault the Controller or remove an admitted occurrence.
            if not spawned then assert(err) end
            return true
        end
    end,
}
