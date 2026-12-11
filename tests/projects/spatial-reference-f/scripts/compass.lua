local needle
local angle = 0
local presses = 0
local rejected = false
local last_speed
return {
    on_mount = function(ctx)
        needle = assert(ctx:node("needle"))
        -- Authored neutral regions require an explicit live admission.
        assert(assert(ctx:node("dial")):set_admits_input("dial", true))
    end,
    on_update = function(ctx, dt)
        local count = assert(Game.prop("compass-clicks"))
        local speed = assert(assert(noveltea.project.room("hall")):prop("compass-speed"))
        if last_speed ~= speed then
            last_speed = speed
            Debug.info("fixture compass Room speed " .. speed)
        end
        angle = (angle + dt * (speed + count * 10)) % 360
        assert(needle:set_rotation(0, 0, angle))
        if Game.prop("modal-active") then
            local ok = Game.set_prop("background-writes", 0)
            if not ok and not rejected then
                rejected = true
                assert(not Game.set_prop("background-writes", 99))
                Debug.info("fixture compass modal write rejected")
            end
        else
            rejected = false
        end
    end,
    on_pointer_down = function(ctx, event)
        if event.region ~= "dial" then return false end
        local count = assert(Game.prop("compass-clicks"))
        assert(Game.set_prop("compass-clicks", count + 1))
        -- A deterministic durable sample shares the Property transaction;
        -- elapsed-time needle animation itself remains disposable.
        assert(needle:set_position(0.1, 0, 0))
        assert(needle:set_rotation(0, 0, 0))
        assert(needle:commit_transform())
        presses = presses + 1
        Debug.info("fixture compass local presses " .. presses)
        return true
    end,
    on_key_down = function(ctx, key)
        if key == "m" then
            assert(noveltea.stages.mount("z-overlay", "compass", {
                owner = "session", order = 20, bounds = {x = 0, y = 0, width = 0.25, height = 0.25},
                during_modal_activity = "visible",
            }))
            assert(noveltea.stages.mount("a-overlay", "compass", {
                owner = "session", order = 20, bounds = {x = 0, y = 0, width = 0.25, height = 0.25},
                during_modal_activity = "visible",
            }))
            return true
        elseif key == "u" then
            assert(noveltea.stages.unmount("a-overlay", {owner = "session"}))
            return true
        elseif key == "r" then
            assert(Game.set_prop("compass-clicks", 999))
            assert(noveltea.navigation.via_exit("hall", "gallery"))
            Debug.info("fixture dispatch rejection queued")
            return true
        elseif key == "f" and presses == 0 then
            assert(Game.set_prop("compass-clicks", 999))
            error("fixture ambient fault after write")
        end
    end,
}
