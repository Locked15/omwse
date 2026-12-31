-- Activate once. The native dialogue and every subsequent choice are external.
local core = require('openmw.core')
local I = require('openmw.interfaces')
local self = require('openmw.self')
local types = require('openmw.types')
local phase, deadline, carrier, endpoint, opening, origin
local pending, frames, arrived

local function finish(errorCode)
    if errorCode then
        print('[OMWSE_TEST] phase=error stage=' .. phase .. ' reason=' .. errorCode)
    else
        print('[OMWSE_TEST] phase=done')
    end
    phase = nil
    core.quit()
end

local function gold()
    return types.Actor.inventory(self.object):countOf('gold_001')
end

local function sample(label, extra)
    local p, cell = self.position, self.cell
    local name = cell.name == 'Seyda Neen' and 'Seyda_Neen' or 'Balmora'
    print(('[OMWSE_TEST] phase=%s cell=%s grid=%d,%d x=%.3f y=%.3f z=%.3f gold=%d %s')
        :format(label, name, cell.gridX, cell.gridY, p.x, p.y, p.z, gold(), extra))
end

local function atOrigin()
    local cell = self.cell
    return cell and cell.isExterior and cell.name == 'Seyda Neen'
        and cell.gridX == -2 and cell.gridY == -9 and carrier:isValid()
        and carrier.recordId == 'darvame hleran' and carrier.enabled
        and not types.Actor.isDead(carrier) and carrier.cell == cell and gold() == opening
end

local function modeName(name)
    if not name then return 'none' end
    if name == 'Dialogue' or name == 'Travel' then return name end
    return 'other'
end

local function onMode(data)
    if not phase or phase == 'setup' or phase == 'ready' then return end
    local old, new = data.oldMode, data.newMode
    local who = not data.arg and 'none' or data.arg == carrier and 'same' or 'other'
    print(('[OMWSE_TEST] phase=mode old=%s new=%s arg=%s'):format(modeName(old), modeName(new), who))
    -- Payment can generate several pop events before the destination is loaded.
    if phase == 'arrival' then return end
    if old == new and not data.arg then return end
    if who == 'other' then return finish('different_actor') end
    if phase == 'dialogue' and new == 'Dialogue' and who == 'same' then
        pending = new
    elseif (phase == 'travel1' or phase == 'travel2') and old == 'Dialogue'
        and new == 'Travel' and who == 'same' then
        pending = new
    elseif phase == 'cancel' and old == 'Travel' and new == 'Dialogue' then
        -- A pop has no target argument. The bridge must recover the same instance.
        pending = new
    elseif old == 'Dialogue' or old == 'Travel' or new == 'Dialogue' or new == 'Travel' then
        return finish('unexpected_transition')
    end
end

local function frame()
    if not phase then return end
    local now = core.getRealTime()
    if now >= deadline then return finish('timeout') end
    local mode = I.UI.getMode()
    if phase == 'ready' then
        if mode or core.isWorldPaused() then return end
        if not atOrigin() then return finish('wrong_start') end
        local distance = (self.position - carrier.position):length()
        if distance > 180 then return finish('range') end
        sample('activate', ('range=%.3f'):format(distance))
        phase = 'dialogue'
        carrier:activateBy(self)
    elseif phase == 'arrival' then
        local cell = self.cell
        if mode or core.isWorldPaused() or not cell or not cell.isExterior
            or cell.name ~= 'Balmora' or cell.gridX ~= -3 or cell.gridY ~= -3 then
            arrived = nil
            return
        end
        local delta = self.position - endpoint
        local xy, z = math.sqrt(delta.x*delta.x + delta.y*delta.y), math.abs(delta.z)
        if xy > 128 or z > 192 then arrived = nil return end
        arrived = arrived or now
        if now-arrived < 0.5 then return end
        local paid = opening - gold()
        if paid <= 0 or paid > opening then return finish('invalid_payment') end
        -- Only a comparison with the separately observed native fare proves the amount.
        sample('arrival', ('paid=%d xy=%.3f dz=%.3f'):format(paid, xy, z))
        finish()
    elseif pending and mode == pending then
        if not atOrigin() then return finish('changed_origin_or_gold') end
        local active = I.OMWSE.dialogue()
        if mode == 'Dialogue' and active ~= carrier then
            frames = frames + 1
            if active or frames > 2 then return finish('dialogue_identity') end
            return
        end
        if mode == 'Travel' and active then return finish('dialogue_still_active') end
        origin = origin or self.position
        local moved = (self.position - origin):length()
        if moved > 1 then return finish('moved_before_purchase') end
        sample(phase, ('same=1 bridge=%d moved=%.3f'):format(active and 1 or 0, moved))
        phase = ({dialogue='travel1', travel1='cancel', cancel='travel2', travel2='arrival'})[phase]
        pending, frames = nil, 0
    end
end

return {
    engineHandlers={
        onLoad=function() phase = nil end,
        onFrame=function()
            if phase and not pcall(frame) then finish('frame_exception') end
        end,
    },
    eventHandlers={
        OmwseTestWatch=function(data)
            phase, deadline = 'setup', data.deadline
            pending, origin, frames, arrived = nil, nil, 0, nil
        end,
        OmwseTestReady=function(data)
            if phase ~= 'setup' then return end
            phase, carrier, endpoint, opening = 'ready', data.actor, data.endpoint, data.gold
        end,
        UiModeChanged=function(data)
            if phase and not pcall(onMode, data) then finish('mode_exception') end
        end,
    },
}
