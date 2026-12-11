fixture_ui_probe = {}
function fixture_ui_probe.activate()
    assert(Game.set_prop("ui-clicks", Game.prop("ui-clicks") + 1))
    assert(Game.mount_context():dismiss())
end
