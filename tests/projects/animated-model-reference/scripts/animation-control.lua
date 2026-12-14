return {
    on_key_down = function(ctx, key)
        local root = assert(ctx:root())
        if key == "c" then
            assert(root:commit_morph_weight("stretch", 0.25))
            return true
        end
    end,
}
