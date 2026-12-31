-- Only for a disposable new game started in the English Seyda Neen exterior.
local core = require('openmw.core')
local types = require('openmw.types')
local util = require('openmw.util')
local world = require('openmw.world')
local started, player, carrier, endpoint, initial, placed

local function fail(reason)
    started = nil
    print('[OMWSE_TEST] phase=error stage=setup reason=' .. reason)
    core.quit()
end

local function update()
    local now = core.getRealTime()
    if now - started > 20 then return fail('timeout') end
    if not player then
        local candidate = world.players[1]
        if not candidate or not candidate:isValid() or not candidate.cell then return end
        if not candidate.cell.isExterior or candidate.cell.name ~= 'Seyda Neen' then
            return fail('wrong_start')
        end
        player = candidate
        player:sendEvent('OmwseTestWatch', {deadline=started + 45})
    end
    local inventory = types.Actor.inventory(player)
    if not carrier then
        for _, npc in ipairs(world.activeActors) do
            if npc.recordId == 'darvame hleran' and npc.enabled and not types.Actor.isDead(npc) then
                if carrier then return fail('ambiguous_carrier') end
                carrier = npc
            end
        end
        if not carrier then return end
        local record = types.NPC.record(carrier)
        if not record.servicesOffered.Travel then return fail('missing_service') end
        for _, route in ipairs(record.travelDestinations) do
            local cell = world.getCellById(route.cellId)
            if cell and cell.isExterior and cell.name == 'Balmora' then
                if endpoint then return fail('ambiguous_route') end
                if cell.gridX ~= -3 or cell.gridY ~= -3 then return fail('wrong_grid') end
                endpoint = route.position
            end
        end
        if not endpoint then return fail('missing_route') end
        initial = inventory:countOf('gold_001')
        print(('[OMWSE_TEST] phase=route npc=darvame_hleran destination=Balmora grid=-3,-3'
            .. ' x=%.3f y=%.3f z=%.3f initial=%d'):format(endpoint.x, endpoint.y, endpoint.z, initial))
        world.createObject('gold_001', 1000):moveInto(inventory)
        player:teleport(carrier.cell, carrier.position + util.vector3(0, -96, 8), {onGround=true})
        placed = now
        return
    end
    if now-started < 4 or now-placed < 0.5 or core.isWorldPaused() then return end
    if not carrier:isValid() or carrier.cell ~= player.cell then return fail('lost_carrier') end
    if inventory:countOf('gold_001') ~= initial + 1000 then return fail('allowance') end
    player:sendEvent('OmwseTestReady', {actor=carrier, endpoint=endpoint, gold=initial + 1000})
    started = nil
end

return {engineHandlers={
    onNewGame=function()
        player, carrier, endpoint, initial, placed = nil, nil, nil, nil, nil
        started = core.getRealTime()
        print('[OMWSE_TEST] phase=start')
    end,
    onLoad=function() started = nil end,
    onUpdate=function()
        if started and not pcall(update) then fail('exception') end
    end,
}}
