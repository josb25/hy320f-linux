-- Automatically match the HY320F LVDS panel refresh rate to video FPS.
local last_fps = nil
local pending_timer = nil

local function apply_fps(fps)
    if not fps or fps <= 1.0 or fps > 240.0 then
        return
    end
    if last_fps and math.abs(last_fps - fps) < 0.02 then
        return
    end
    last_fps = fps
    mp.command_native_async({
        name = "subprocess",
        playback_only = false,
        detach = true,
        args = { "/usr/local/bin/hy320f-refresh", "set", string.format("%.6f", fps) },
    }, function() end)
end

local function reset_refresh(sync)
    if not last_fps then
        return
    end
    last_fps = nil
    local cmd = {
        name = "subprocess",
        playback_only = false,
        args = { "/usr/local/bin/hy320f-refresh", "reset" },
    }
    if sync then
        mp.command_native(cmd)
    else
        cmd.detach = true
        mp.command_native_async(cmd, function() end)
    end
end

local function schedule_update()
    if pending_timer then
        pending_timer:kill()
        pending_timer = nil
    end
    pending_timer = mp.add_timeout(0.15, function()
        pending_timer = nil
        local fps = mp.get_property_number("container-fps")
        if not fps or fps <= 1.0 then
            fps = mp.get_property_number("estimated-vf-fps")
        end
        apply_fps(fps)
    end)
end

mp.register_event("file-loaded", schedule_update)
mp.observe_property("container-fps", "number", function(_, val)
    if val and val > 1.0 then
        schedule_update()
    end
end)
mp.observe_property("estimated-vf-fps", "number", function(_, val)
    if val and val > 1.0 and not mp.get_property_number("container-fps") then
        schedule_update()
    end
end)
mp.observe_property("idle-active", "bool", function(_, idle)
    if idle then
        if pending_timer then
            pending_timer:kill()
            pending_timer = nil
        end
        reset_refresh(false)
    end
end)
mp.register_event("shutdown", function()
    if pending_timer then
        pending_timer:kill()
        pending_timer = nil
    end
    reset_refresh(true)
end)
